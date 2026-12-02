#include "EnvironmentPass.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <span>

#include "core/Buffer.h"
#include "core/Pipeline.h"
#include "core/Sampler.h"
#include "core/Texture.h"

namespace whzengine {
namespace {
using whzcore::Pipeline;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto readOnly = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
// Face widths of the residual cube and of the prefiltered specular probe.
constexpr uint32_t cubeSize = 256, probeSize = 128;
// Background cube faces are capped at this width (about 270 MB in half float
// with mips) instead of a quarter of very large images.
constexpr uint32_t maxBackgroundSize = 2048;

struct Constants {
  uint32_t size;
  float roughness, sourceSize;
  uint32_t pad;
};
static_assert(sizeof(Constants) == 16);

void Barrier(const whzcore::Context& c, VkCommandBuffer cmd, whzcore::Texture& t,
             VkImageLayout from, VkImageLayout to, uint32_t baseMip, uint32_t mips) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = t.vkImage();
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, baseMip, mips, 0, t.numLayers()};
  b.srcAccessMask =
      from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
  b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  c.vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                              1, &b);
  t.setImageLayout(to);
}

void Dispatch(const whzcore::Context& c, VkCommandBuffer cmd, Pipeline& pipeline,
              VkDescriptorSet set, const Constants& constants, uint32_t size) {
  pipeline.bind(cmd);
  pipeline.bindDescriptorSets(cmd, std::span(&set, 1));
  pipeline.updatePushConstants(cmd, compute, sizeof(constants), &constants);
  const uint32_t groups = (size + 7) / 8;
  c.vk().vkCmdDispatch(cmd, groups, groups, 6);
}

std::shared_ptr<Pipeline> MakePipeline(whzcore::Context& context, const std::string& path,
                                       const char* entry,
                                       std::vector<VkDescriptorSetLayoutBinding> bindings) {
  return context.createComputePipeline({
      .sets = {{0, std::move(bindings)}},
      .computeShader = context.createShaderModule(path, compute, entry),
      .pushConstants = {{compute, 0, sizeof(Constants)}},
      .descriptorSetMode = Pipeline::DescriptorSetMode::Recyclable,
  });
}

// Reduce an oversized latlong image by whole factors with a box filter.
template <class T>
std::vector<T> Shrink(std::span<const T> pixels, int& width, int& height, uint32_t limit) {
  int factor = 1;
  while (uint32_t(width / factor) > limit || uint32_t(height / factor) > limit) factor *= 2;
  if (factor == 1) return {pixels.begin(), pixels.end()};
  const int w = std::max(1, width / factor), h = std::max(1, height / factor);
  std::vector<T> result(size_t(w) * h * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
      for (int c = 0; c < 4; ++c) {
        float sum = 0;
        for (int j = 0; j < factor; ++j)
          for (int i = 0; i < factor; ++i)
            sum += float(pixels[(size_t(y * factor + j) * width + x * factor + i) * 4 + c]);
        result[(size_t(y) * w + x) * 4 + c] = T(sum / float(factor * factor));
      }
  width = w;
  height = h;
  return result;
}

float SrgbToLinear(unsigned char value) {
  const float c = value / 255.f;
  return c <= .04045f ? c / 12.92f : std::pow((c + .055f) / 1.055f, 2.4f);
}

// Inverse of latLongUv in dome.slang: +Y is the top row, the image center faces +Z.
glm::vec3 LatLongDirection(float u, float v) {
  const float theta = v * glm::pi<float>(), phi = u * glm::two_pi<float>() - glm::half_pi<float>();
  return {std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
}

// Matches shBasis in dome.slang.
std::array<float, 9> ShBasis(glm::vec3 d) {
  return {.282095f,
          .488603f * d.y,
          .488603f * d.z,
          .488603f * d.x,
          1.092548f * d.x * d.y,
          1.092548f * d.y * d.z,
          .315392f * (3 * d.z * d.z - 1),
          1.092548f * d.x * d.z,
          .546274f * (d.x * d.x - d.y * d.y)};
}
}  // namespace

EnvironmentPass::Lighting EnvironmentPass::Extract(const std::vector<float>& rgba, int width,
                                                   int height) {
  Lighting result;
  const size_t count = size_t(std::max(width, 0)) * std::max(height, 0);
  if (!count || rgba.size() < count * 4) return result;
  result.width = width;
  result.height = height;
  result.residual.assign(rgba.begin(), rgba.begin() + count * 4);
  const auto pixel = [&](size_t i) {
    return glm::max(glm::vec3(rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2]), glm::vec3(0));
  };
  const auto direction = [&](size_t i) {
    return LatLongDirection((float(i % width) + .5f) / width, (float(i / width) + .5f) / height);
  };
  // Exact solid angle of each row's texels.
  std::vector<float> solidAngle(height);
  for (int y = 0; y < height; ++y)
    solidAngle[y] = glm::two_pi<float>() / width *
                    (std::cos(glm::pi<float>() * y / height) -
                     std::cos(glm::pi<float>() * (y + 1) / height));
  std::vector<float> luminance(count);
  float meanLuminance = 0;
  for (size_t i = 0; i < count; ++i) {
    luminance[i] = glm::dot(pixel(i), glm::vec3(.2126f, .7152f, .0722f));
    meanLuminance += luminance[i] * solidAngle[i / width];
  }
  meanLuminance /= 4 * glm::pi<float>();
  const float threshold = result.threshold = std::max(sunThreshold * meanLuminance, 1e-6f);
  const float cone = std::cos(sunRadius);

  // Group bright texels into spots: from each unclaimed peak, in descending
  // luminance, the connected bright texels within sunRadius of it.
  std::vector<size_t> peaks;
  for (size_t i = 0; i < count; ++i)
    if (luminance[i] > threshold) peaks.push_back(i);
  std::sort(peaks.begin(), peaks.end(),
            [&](size_t a, size_t b) { return luminance[a] > luminance[b]; });
  struct Spot {
    std::vector<size_t> texels;
    Sun sun;
  };
  std::vector<Spot> spots;
  std::vector<bool> claimed(count, false);
  std::vector<size_t> stack;
  for (const size_t peak : peaks) {
    if (claimed[peak]) continue;
    auto& spot = spots.emplace_back();
    const glm::vec3 axis = direction(peak);
    glm::vec3 weighted(0);
    claimed[peak] = true;
    stack.assign(1, peak);
    while (!stack.empty()) {
      const size_t i = stack.back();
      stack.pop_back();
      spot.texels.push_back(i);
      // The sun takes the radiance above the threshold.
      spot.sun.irradiance += pixel(i) * (1 - threshold / luminance[i]) * solidAngle[i / width];
      weighted += direction(i) * (luminance[i] - threshold) * solidAngle[i / width];
      const int x = int(i % width), y = int(i / width);
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          const int ny = y + dy;
          if (ny < 0 || ny >= height) continue;
          const size_t n = size_t(ny) * width + (x + dx + width) % width;
          if (claimed[n] || luminance[n] <= threshold || glm::dot(direction(n), axis) < cone)
            continue;
          claimed[n] = true;
          stack.push_back(n);
        }
    }
    const float length = glm::length(weighted);
    spot.sun.direction = length > 0 ? weighted / length : axis;
  }

  // Keep the strongest spots that light noticeably compared with the strongest
  // sun and with a uniform world of the image's mean luminance. Their texels
  // keep the threshold in the residual; other spots stay entirely in the world.
  const auto power = [](const Spot& spot) {
    return glm::dot(spot.sun.irradiance, glm::vec3(.2126f, .7152f, .0722f));
  };
  std::sort(spots.begin(), spots.end(),
            [&](const Spot& a, const Spot& b) { return power(a) > power(b); });
  const float minimum =
      std::max(minSunFraction * (spots.empty() ? 0.f : power(spots.front())),
               minSunFraction * glm::pi<float>() * meanLuminance);
  for (const auto& spot : spots) {
    if (result.suns.size() == maxSuns || power(spot) < minimum) break;
    for (const size_t i : spot.texels) {
      const float keep = threshold / luminance[i];
      for (int c = 0; c < 3; ++c) result.residual[i * 4 + c] = pixel(i)[c] * keep;
    }
    result.suns.push_back(spot.sun);
  }

  // Project the residual radiance, then convolve with the clamped cosine lobe.
  // Small images are looked up on a finer grid so band two integrates exactly.
  const int gridW = std::max(width, 128), gridH = std::max(height, 64);
  std::array<glm::vec3, 9> radiance{};
  for (int gy = 0; gy < gridH; ++gy) {
    const float cellSolidAngle = glm::two_pi<float>() / gridW *
                                 (std::cos(glm::pi<float>() * gy / gridH) -
                                  std::cos(glm::pi<float>() * (gy + 1) / gridH));
    const size_t row = size_t(gy) * height / gridH * width;
    for (int gx = 0; gx < gridW; ++gx) {
      const size_t i = row + size_t(gx) * width / gridW;
      const glm::vec3 color =
          glm::max(glm::vec3(result.residual[i * 4], result.residual[i * 4 + 1],
                             result.residual[i * 4 + 2]),
                   glm::vec3(0)) *
          cellSolidAngle;
      const auto basis =
          ShBasis(LatLongDirection((gx + .5f) / gridW, (gy + .5f) / gridH));
      for (int k = 0; k < 9; ++k) radiance[k] += color * basis[k];
    }
  }
  for (int k = 0; k < 9; ++k) {
    const float band = k == 0 ? glm::pi<float>() : k < 4 ? glm::two_pi<float>() / 3 : glm::pi<float>() / 4;
    result.irradiance[k] = radiance[k] * band;
  }
  return result;
}

glm::vec3 EnvironmentPass::Irradiance(const Lighting& lighting, glm::vec3 direction) {
  const auto basis = ShBasis(glm::normalize(direction));
  glm::vec3 result(0);
  for (int k = 0; k < 9; ++k) result += lighting.irradiance[k] * basis[k];
  return glm::max(result, glm::vec3(0));
}

EnvironmentPass::Environment::~Environment() {
  if (!context) return;
  for (const auto& [pipeline, set] : sets) pipeline->freeDescriptorSet(set);
  for (auto view : views) context->vk().vkDestroyImageView(context->device(), view, nullptr);
}

void EnvironmentPass::init(const std::shared_ptr<whzcore::Context>& context,
                           const std::string& directory) {
  _context = context;
  auto& c = *context;
  const auto path = directory + "/environment.slang";
  constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  _cube = MakePipeline(c, path, "equirectToCube",
                       {{0, sampled, 1, compute}, {2, storage, 1, compute}});
  _prefilter = MakePipeline(c, path, "prefilterGGX",
                            {{1, sampled, 1, compute}, {2, storage, 1, compute}});
  constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  _latLong = c.createSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR,
                             VK_SAMPLER_ADDRESS_MODE_REPEAT, clamp, clamp, 0, "Dome latlong");
  _cubeSampler = c.createSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR, clamp, clamp, clamp, 16,
                                 "Dome cube");
}

std::shared_ptr<EnvironmentPass::Environment> EnvironmentPass::create(
    const DecodedImage& pixels) const {
  auto e = std::make_shared<Environment>();
  e->context = _context;
  e->shared = {_cube, _prefilter, _latLong, _cubeSampler};
  auto& c = *_context;
  int width = pixels.width, height = pixels.height;
  const size_t count = size_t(std::max(width, 0)) * std::max(height, 0) * 4;
  const auto limit = c.physicalDevice().properties().properties.limits.maxImageDimension2D;
  std::vector<float> floats, linear;
  std::vector<unsigned char> bytes;
  VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT;
  if (pixels.floatingPoint && count && pixels.floats.size() >= count) {
    floats = Shrink(std::span(pixels.floats), width, height, limit);
    linear = floats;
  } else if (!pixels.floatingPoint && count && pixels.BytePixels().size() >= count) {
    // Eight-bit panoramas are display-referred; decode them as sRGB.
    format = VK_FORMAT_R8G8B8A8_SRGB;
    bytes = Shrink(pixels.BytePixels(), width, height, limit);
    linear.resize(bytes.size());
    std::transform(bytes.begin(), bytes.end(), linear.begin(), SrgbToLinear);
  } else {
    width = height = 1;
    floats.assign(4, 1.f);
    linear = floats;
  }
  int analysisW = width, analysisH = height;
  linear = Shrink(std::span<const float>(linear), analysisW, analysisH, analysisWidth);
  e->lighting = Extract(linear, analysisW, analysisH);

  auto upload = [&](std::span<const std::byte> data, VkFormat format, uint32_t w, uint32_t h,
                    const char* name) {
    auto staging = c.createStagingBuffer(data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, name);
    staging->copyDataToBuffer(data.data(), data.size());
    staging->upload();
    e->staging.push_back(staging);
    return c.createTexture(VK_IMAGE_TYPE_2D, format, 0,
                           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                           {w, h, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
                           VK_SAMPLE_COUNT_1_BIT, name);
  };
  e->source = upload(floats.empty() ? std::as_bytes(std::span(bytes))
                                    : std::as_bytes(std::span(floats)),
                     format, width, height, "dome image");
  e->residual = upload(std::as_bytes(std::span(e->lighting.residual)),
                       VK_FORMAT_R32G32B32A32_SFLOAT, analysisW, analysisH,
                       "dome residual image");
  e->lighting.residual = {};
  auto mipCount = [](uint32_t size) { return uint32_t(std::log2(size)) + 1; };
  const uint32_t backgroundSize =
      std::clamp(uint32_t(width) / 4, 1u, maxBackgroundSize);
  e->background = c.createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
          VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      {backgroundSize, backgroundSize, 1}, mipCount(backgroundSize), 6,
      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT,
      "dome background cube");
  e->cube = c.createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
          VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      {cubeSize, cubeSize, 1}, mipCount(cubeSize), 6, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
      false, VK_SAMPLE_COUNT_1_BIT, "dome residual cube");
  e->probe = c.createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, {probeSize, probeSize, 1},
      probeMips, 6, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT,
      "dome world probe");
  return e;
}

VkImageView EnvironmentPass::StorageView(Environment& e, whzcore::Texture& texture,
                                         uint32_t mip) const {
  VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  info.image = texture.vkImage();
  info.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  info.format = texture.vkFormat();
  info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, 0, 6};
  VkImageView view = VK_NULL_HANDLE;
  VK_CHECK(_context->vk().vkCreateImageView(_context->device(), &info, nullptr, &view));
  e.views.push_back(view);
  return view;
}

VkDescriptorSet EnvironmentPass::Set(Environment& e,
                                     const std::shared_ptr<Pipeline>& pipeline) const {
  auto set = pipeline->allocateDescriptorSet();
  e.sets.emplace_back(pipeline, set);
  return set;
}

void EnvironmentPass::record(VkCommandBuffer cmd, Environment& e,
                             std::vector<std::shared_ptr<whzcore::Buffer>>& transient) const {
  if (e.ready) return;
  auto& c = *_context;
  const auto& vk = c.vk();
  constexpr auto general = VK_IMAGE_LAYOUT_GENERAL;
  constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;

  // Image uploads.
  for (size_t i = 0; i < e.staging.size(); ++i) {
    auto& texture = i == 0 ? *e.source : *e.residual;
    Barrier(c, cmd, texture, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            0, 1);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = texture.vkExtents();
    vk.vkCmdCopyBufferToImage(cmd, e.staging[i]->vkBuffer(), texture.vkImage(),
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    Barrier(c, cmd, texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, readOnly, 0, 1);
  }
  transient.insert(transient.end(), e.staging.begin(), e.staging.end());
  e.staging.clear();

  // Background: the full image, mipmapped so distant detail filters instead of aliasing.
  CubeFromLatLong(cmd, e, *e.source, *e.background);
  // Residual cube with a box-filtered mip chain for filtered importance sampling.
  CubeFromLatLong(cmd, e, *e.residual, *e.cube);
  const VkDescriptorImageInfo cube{_cubeSampler->vkSampler(), e.cube->vkImageView(), readOnly};

  // GGX prefiltering, one roughness per mip.
  Barrier(c, cmd, *e.probe, VK_IMAGE_LAYOUT_UNDEFINED, general, 0, probeMips);
  for (uint32_t mip = 0; mip < probeMips; ++mip) {
    auto set = Set(e, _prefilter);
    const VkDescriptorImageInfo output{VK_NULL_HANDLE, StorageView(e, *e.probe, mip), general};
    std::array mipWrites{Pipeline::imageDescriptorWrite(set, 1, sampled, std::span(&cube, 1)),
                         Pipeline::imageDescriptorWrite(set, 2, storage, std::span(&output, 1))};
    _prefilter->updateDescriptorSets(mipWrites);
    const uint32_t size = probeSize >> mip;
    Dispatch(c, cmd, *_prefilter, set,
             {size, float(mip) / float(probeMips - 1), float(cubeSize), 0}, size);
  }
  Barrier(c, cmd, *e.probe, general, readOnly, 0, probeMips);
  e.ready = true;
}

void EnvironmentPass::CubeFromLatLong(VkCommandBuffer cmd, Environment& e,
                                      whzcore::Texture& latLong,
                                      whzcore::Texture& cube) const {
  auto& c = *_context;
  const auto& vk = c.vk();
  constexpr auto general = VK_IMAGE_LAYOUT_GENERAL;
  const uint32_t size = cube.vkExtents().width, mips = cube.numMipLevels();
  Barrier(c, cmd, cube, VK_IMAGE_LAYOUT_UNDEFINED, general, 0, mips);
  auto set = Set(e, _cube);
  std::array<VkDescriptorImageInfo, 2> images{{
      {_latLong->vkSampler(), latLong.vkImageView(), readOnly},
      {VK_NULL_HANDLE, StorageView(e, cube, 0), general},
  }};
  std::array writes{Pipeline::imageDescriptorWrite(set, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                   std::span(&images[0], 1)),
                    Pipeline::imageDescriptorWrite(set, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                                   std::span(&images[1], 1))};
  _cube->updateDescriptorSets(writes);
  Dispatch(c, cmd, *_cube, set, {size, 0, float(size), 0}, size);

  Barrier(c, cmd, cube, general, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, 1);
  for (uint32_t mip = 1; mip < mips; ++mip) {
    Barrier(c, cmd, cube, general, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip, 1);
    const int32_t from = int32_t(std::max(size >> (mip - 1), 1u));
    const int32_t to = int32_t(std::max(size >> mip, 1u));
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, 0, 6};
    blit.srcOffsets[1] = {from, from, 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 6};
    blit.dstOffsets[1] = {to, to, 1};
    vk.vkCmdBlitImage(cmd, cube.vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cube.vkImage(),
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    Barrier(c, cmd, cube, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, mip, 1);
  }
  Barrier(c, cmd, cube, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readOnly, 0, mips);
}
}  // namespace whzengine
