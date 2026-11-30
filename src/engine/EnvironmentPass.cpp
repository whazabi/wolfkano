#include "EnvironmentPass.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <span>

#include "core/Buffer.h"
#include "core/Sampler.h"
#include "core/Texture.h"

namespace whzengine {
namespace {
void Barrier(const whzcore::Context& c, VkCommandBuffer cmd, whzcore::Texture& t,
             VkImageLayout from, VkImageLayout to) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = t.vkImage();
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  b.srcAccessMask = from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_TRANSFER_WRITE_BIT;
  b.dstAccessMask = to == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? VK_ACCESS_TRANSFER_WRITE_BIT
                                                               : VK_ACCESS_SHADER_READ_BIT;
  c.vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                              1, &b);
  t.setImageLayout(to);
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

// Inverse of the UsdLux latlong mapping in lighting.slang: +Y is the top row,
// the image center faces +Z.
glm::vec3 LatLongDirection(float u, float v) {
  const float theta = v * glm::pi<float>(), phi = u * glm::two_pi<float>() - glm::half_pi<float>();
  return {std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
}
}  // namespace

EnvironmentPass::Lighting EnvironmentPass::Extract(const std::vector<float>& rgba, int width,
                                                   int height) {
  Lighting result;
  const size_t count = size_t(std::max(width, 0)) * std::max(height, 0);
  if (!count || rgba.size() < count * 4) return result;
  const auto pixel = [&](size_t i) { return glm::vec3(rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2]); };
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
  glm::vec3 total(0);
  float meanLuminance = 0;
  for (size_t i = 0; i < count; ++i) {
    const auto color = glm::max(pixel(i), glm::vec3(0));
    luminance[i] = glm::dot(color, glm::vec3(.2126f, .7152f, .0722f));
    total += color * solidAngle[i / width];
    meanLuminance += luminance[i] * solidAngle[i / width];
  }
  meanLuminance /= 4 * glm::pi<float>();
  const float threshold = std::max(sunThreshold * meanLuminance, 1e-6f);
  const float cone = std::cos(sunRadius);

  std::vector<bool> claimed(count, false);
  std::vector<size_t> stack;
  while (result.suns.size() < maxSuns) {
    size_t peak = count;
    for (size_t i = 0; i < count; ++i)
      if (!claimed[i] && luminance[i] >= threshold &&
          (peak == count || luminance[i] > luminance[peak]))
        peak = i;
    if (peak == count) break;
    // Gather the connected bright texels around the peak.
    const glm::vec3 axis = direction(peak);
    glm::vec3 irradiance(0), weighted(0);
    claimed[peak] = true;
    stack.assign(1, peak);
    while (!stack.empty()) {
      const size_t i = stack.back();
      stack.pop_back();
      const auto power = glm::max(pixel(i), glm::vec3(0)) * solidAngle[i / width];
      irradiance += power;
      weighted += direction(i) * luminance[i] * solidAngle[i / width];
      const int x = int(i % width), y = int(i / width);
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          const int ny = y + dy;
          if (ny < 0 || ny >= height) continue;
          const size_t n = size_t(ny) * width + (x + dx + width) % width;
          if (claimed[n] || luminance[n] < threshold || glm::dot(direction(n), axis) < cone)
            continue;
          claimed[n] = true;
          stack.push_back(n);
        }
    }
    total -= irradiance;
    const float length = glm::length(weighted);
    result.suns.push_back({length > 0 ? weighted / length : axis, irradiance});
  }
  result.ambient = glm::max(total, glm::vec3(0)) / (4 * glm::pi<float>());
  return result;
}

void EnvironmentPass::init(const std::shared_ptr<whzcore::Context>& context) {
  _context = context;
  constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  _latLong = context->createSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR,
                                    VK_SAMPLER_ADDRESS_MODE_REPEAT, clamp, clamp, 0,
                                    "Dome latlong");
}

std::shared_ptr<EnvironmentPass::Environment> EnvironmentPass::create(
    const DecodedImage& pixels) const {
  auto e = std::make_shared<Environment>();
  e->sampler = _latLong;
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

  const auto data = floats.empty() ? std::as_bytes(std::span(bytes))
                                   : std::as_bytes(std::span(floats));
  e->staging = c.createStagingBuffer(data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                     "dome image staging");
  e->staging->copyDataToBuffer(data.data(), data.size());
  e->staging->upload();
  e->source = c.createTexture(VK_IMAGE_TYPE_2D, format, 0,
                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                              {uint32_t(width), uint32_t(height), 1}, 1, 1,
                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
                              VK_SAMPLE_COUNT_1_BIT, "dome image");
  return e;
}

void EnvironmentPass::record(VkCommandBuffer cmd, Environment& e,
                             std::vector<std::shared_ptr<whzcore::Buffer>>& transient) const {
  if (e.ready) return;
  auto& c = *_context;
  Barrier(c, cmd, *e.source, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = e.source->vkExtents();
  c.vk().vkCmdCopyBufferToImage(cmd, e.staging->vkBuffer(), e.source->vkImage(),
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  Barrier(c, cmd, *e.source, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  transient.push_back(std::move(e.staging));
  e.ready = true;
}
}  // namespace whzengine
