#include "Renderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <numeric>
#include <iostream>
#include <sstream>
#include <stdexcept>

#include "CullingComputePass.h"
#include "DeferredShading.h"
#include "LightingPass.h"
#include "OffscreenPass.h"
#include "SSAOPass.h"
#include "ShadowPass.h"
#include "TextureLoadQueue.h"
#include "core/Sampler.h"

namespace whzengine {
namespace {
using Clock = std::chrono::steady_clock;
double Ms(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
struct SurfaceVertex {
  glm::vec3 position, normal;
  glm::vec2 uv[6];
  glm::vec4 tangent;
};
static_assert(sizeof(SurfaceVertex) == 88);
struct Constants {
  glm::mat4 vp;
  glm::vec4 camera;
  float selected;
  int objectId, instanceId;
  float padding;
};
static_assert(sizeof(Constants) == 96);
struct FrameData {
  glm::mat4 vp{1}, inverseVp{1}, shadowVp{1};
  glm::vec4 camera{0};
  glm::vec4 viewport{}, settings{};
  glm::mat4 view{1}, projection{1}, prevView{1};
  struct Transforms { glm::mat4 viewProj{1}, viewProjInv{1}, viewInv{1}; } lightingCamera;
  struct Light {
    glm::vec4 pos{}, dir{}, color{}, ambientColor{};
    glm::mat4 VP{1};
    glm::vec4 cones{};
  } light;
};
static_assert(sizeof(FrameData) == 768);
static_assert(offsetof(FrameData, light) == 624);
struct Bounds {
  glm::vec4 center, extents;
};
VkSamplerAddressMode Address(const std::string& t) {
  return t == "clamp"    ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
         : t == "mirror" ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT
         : t == "black"  ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER
                         : VK_SAMPLER_ADDRESS_MODE_REPEAT;
}
SurfaceMaterial ReferenceMaterial(SurfaceMaterial m) {
  const auto& rough = m.textures[1];
  const auto& metal = m.textures[2];
  bool combined = !rough.file.empty() && rough.file == metal.file &&
      rough.uvName == metal.uvName && rough.wrapS == metal.wrapS &&
      rough.wrapT == metal.wrapT && rough.srgb == metal.srgb &&
      rough.channel == 1 && metal.channel == 2;
  if (!combined) m.textures[1] = {};
  m.textures[2] = {};
  m.textures[5] = {};
  if (!m.supported) for (auto& t : m.textures) t = {};
  return m;
}
std::string Key(const TextureBinding& t, int slot) {
  std::string k = t.file + "|" + t.wrapS + "|" + t.wrapT + "|" + std::to_string(t.srgb);
  if (t.file.empty()) {
    k += "|slot" + std::to_string(slot);
    if (t.connected)
      for (int i = 0; i < 4; ++i) k += "|" + std::to_string(t.fallback[i]);
  }
  return k;
}
struct Image {
  std::shared_ptr<whzcore::Texture> texture;
  std::shared_ptr<whzcore::Sampler> sampler;
};
struct Geometry {
  std::shared_ptr<whzcore::Buffer> vertices, indices;
  std::shared_ptr<const RenderGeometry> owner;
  uint32_t count = 0;
  glm::vec3 center{0}, extents{0};
};
struct Group {
  std::shared_ptr<OffscreenPass> geometryPass, shadowPass;
  ~Group() {
    if (geometryPass)
      for (auto s : sets) geometryPass->Free(s);
    if (shadowPass)
      for (auto s : shadowSets) shadowPass->Free(s);
  }
  std::string object, material;
  uint64_t materialRevision = 0;
  bool materialSupported = false;
  std::shared_ptr<Geometry> geometry;
  std::shared_ptr<whzcore::Buffer> parameters;
  std::array<glm::vec4, 58> data{};
  std::vector<VkDescriptorSet> sets, shadowSets;
  std::array<Image, 6> textures;
  glm::mat4 transform{1};
  bool selected = false, visible = true;
  int primId = 0, instanceId = -1;
};
struct TargetSet {
  std::shared_ptr<whzcore::Context> context;
  std::vector<std::shared_ptr<OffscreenPass>> passes;
  std::shared_ptr<whzcore::Sampler> sampler, comparison;
  std::array<std::shared_ptr<whzcore::Texture>, 6> gbuffer;
  std::shared_ptr<whzcore::Texture> ao, shadow;
  VkFramebuffer geometry = VK_NULL_HANDLE, lighting = VK_NULL_HANDLE,
                shadowFb = VK_NULL_HANDLE, lines = VK_NULL_HANDLE, selection = VK_NULL_HANDLE;
  VkDescriptorSet lightingSet = VK_NULL_HANDLE, ssaoSet = VK_NULL_HANDLE, selectionSet = VK_NULL_HANDLE;
  std::array<VkImage, 4> outputs{};
  VkExtent2D extent{};
  ~TargetSet() {
    if (lightingSet) passes[1]->Free(lightingSet);
    if (ssaoSet) passes[3]->Free(ssaoSet);
    if (selectionSet) passes[6]->Free(selectionSet);
    for (auto fb : {geometry, lighting, shadowFb, lines, selection})
      if (fb) context->vk().vkDestroyFramebuffer(context->device(), fb, nullptr);
  }
};
struct CurveResource {
  std::shared_ptr<whzcore::Buffer> vertices;
  std::shared_ptr<const void> owner;
  uint32_t count = 0;
};
struct QuerySet {
  std::shared_ptr<whzcore::Context> context;
  VkQueryPool pool = VK_NULL_HANDLE;
  bool used = false;
  uint32_t bits = 0;
  ~QuerySet() {
    if (pool) context->vk().vkDestroyQueryPool(context->device(), pool, nullptr);
  }
};
struct FrameSlot {
  std::shared_ptr<QuerySet> queries;

  FrameSlot() = default;
  FrameSlot(FrameSlot&&) = default;
  FrameSlot& operator=(FrameSlot&&) = default;
  FrameSlot(const FrameSlot&) = delete;
  ~FrameSlot() {
    if (cullingOwner && cullingSet) cullingOwner->Free(cullingSet);
  }
  std::shared_ptr<OffscreenPass> cullingOwner;
  std::shared_ptr<whzcore::Buffer> uniform, commands, culled, bounds, selection;
  VkDescriptorSet cullingSet = VK_NULL_HANDLE;
  std::shared_ptr<TargetSet> targets;
};
void ImageBarrier(whzcore::Context& c, VkCommandBuffer cmd, whzcore::Texture& t,
                  VkImageLayout next) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.oldLayout = t.vkLayout();
  b.newLayout = next;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = t.vkImage();
  b.subresourceRange = {
      VkImageAspectFlags(t.isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
  if (t.isStencil()) b.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
  b.srcAccessMask = b.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED
                        ? 0
                        : VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
  b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  c.vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                              nullptr, 1, &b);
  t.setImageLayout(next);
}
}  // namespace
struct Renderer::Impl {
  RendererCreateInfo info;
  std::shared_ptr<whzcore::Context> context;
  std::vector<std::shared_ptr<FrameSlot>> slots;
  DeferredShading deferred;
  LightingPass lighting;
  ShadowPass shadow;
  SSAOPass ssao;
  CullingComputePass culling;
  std::shared_ptr<OffscreenPass> geometryPass, lightingPass, shadowPass, ssaoPass,
      cullingPass, linePass, selectionPass;
  std::shared_ptr<whzcore::Sampler> nearest, comparison;
  glm::mat4 previousView{1};
  std::string previousCamera, invalidLight;
  uint32_t frameIndex = 0;
  bool haveHistory = false;
  std::map<std::string, Image> textures;
  std::map<std::string, std::weak_ptr<Geometry>> geometries;
  std::vector<std::shared_ptr<Group>> groups;
  std::map<std::string, std::shared_ptr<CurveResource>> curves;
  struct Copy {
    std::shared_ptr<whzcore::Buffer> source, destination;
    size_t bytes;
  };
  std::vector<Copy> pendingCopies;
  size_t pendingBytes = 0;
  void FlushCopies() {
    if (pendingCopies.empty()) return;
    info.submitImmediate([&](VkCommandBuffer cmd) {
      for (const auto& c : pendingCopies) {
        VkBufferCopy copy{0, 0, c.bytes};
        context->vk().vkCmdCopyBuffer(cmd, c.source->vkBuffer(),
                                      c.destination->vkBuffer(), 1, &copy);
      }
      VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      barrier.dstAccessMask =
          VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
      context->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1,
                                         &barrier, 0, nullptr, 0, nullptr);
    });
    pendingCopies.clear();
    pendingBytes = 0;
  }
  struct MeshEntry {
    std::shared_ptr<const RenderGeometry> geometry;
    std::string material;
    uint64_t revision = ~uint64_t(0);
    std::map<std::string, uint64_t> dependencies;
    std::vector<std::shared_ptr<Group>> groups;
  };
  std::map<std::string, MeshEntry> meshes;
  RenderScene scene;
  std::map<std::string, double> stats;
  uint64_t meshVersion = ~uint64_t(0), materialVersion = ~uint64_t(0),
           subsetVersion = ~uint64_t(0), lightVersion = ~uint64_t(0);
  VkFormat outputFormat = VK_FORMAT_UNDEFINED, depthFormat = VK_FORMAT_UNDEFINED;
  explicit Impl(RendererCreateInfo i) : info(std::move(i)), context(info.context) {
    if (!context || !info.submitImmediate || !info.frameSlots)
      throw std::invalid_argument(
          "Engine renderer needs context, frame slots and upload submission");
    if (!std::filesystem::is_regular_file(std::filesystem::path(info.shaderDirectory) /
                                          "gbuffer.slang"))
      throw std::runtime_error("Engine shaders not found in " + info.shaderDirectory);
    const auto& limits = context->physicalDevice().properties().properties.limits;
    if (limits.maxColorAttachments < 8 || limits.maxFragmentOutputAttachments < 8 ||
        limits.maxFragmentCombinedOutputResources < 8 || limits.maxPerStageDescriptorSamplers < 8 ||
        limits.maxPushConstantsSize < 96)
      throw std::runtime_error(
          "Deferred engine requires eight color attachments/samplers and 96-byte push "
          "constants");
    slots.resize(info.frameSlots);
    for (auto& f : slots) {
      f = std::make_shared<FrameSlot>();
      f->uniform = context->createPersistentBuffer(
          sizeof(FrameData), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, "engine frame");
    }
    uint32_t queueCount = 0;
    context->instanceVk().vkGetPhysicalDeviceQueueFamilyProperties(
        context->physicalDevice().vkPhysicalDevice(), &queueCount, nullptr);
    std::vector<VkQueueFamilyProperties> queues(queueCount);
    context->instanceVk().vkGetPhysicalDeviceQueueFamilyProperties(
        context->physicalDevice().vkPhysicalDevice(), &queueCount, queues.data());
    const auto& queue = queues.at(context->graphicsQueueFamily());
    if (!(queue.queueFlags & VK_QUEUE_COMPUTE_BIT))
      throw std::runtime_error(
          "Deferred engine requires graphics and compute on the host queue");
    if (queue.timestampValidBits && limits.timestampComputeAndGraphics)
      for (auto& f : slots) {
        f->queries = std::make_shared<QuerySet>();
        f->queries->context = context;
        f->queries->bits = queue.timestampValidBits;
        VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        ci.queryType = VK_QUERY_TYPE_TIMESTAMP;
        ci.queryCount = 12;
        VK_CHECK(context->vk().vkCreateQueryPool(context->device(), &ci, nullptr,
                                                 &f->queries->pool));
      }
    nearest = context->createSampler(
        VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0);
    comparison = std::make_shared<whzcore::Sampler>(*context,
        VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        0, true, VK_COMPARE_OP_LESS_OR_EQUAL, "reference PCF");
    for (auto format : {VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT,
                        VK_FORMAT_R32_SINT}) {
      VkFormatProperties properties{};
      context->instanceVk().vkGetPhysicalDeviceFormatProperties(
          context->physicalDevice().vkPhysicalDevice(), format, &properties);
      if ((properties.optimalTilingFeatures & (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                                               VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) !=
          (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
        throw std::runtime_error("Deferred engine G-buffer formats are unsupported");
    }
    stats["curveVertexUploads"] = 0;
    stats["textureWorkingBudgetBytes"] = 512ull * 1024 * 1024;
  }
  Image Upload(const TextureBinding& t, DecodedImage& pixels) {
    auto start = Clock::now();
    Image image;
    const auto format = pixels.floatingPoint ? VK_FORMAT_R32G32B32A32_SFLOAT
                        : t.srgb             ? VK_FORMAT_R8G8B8A8_SRGB
                                             : VK_FORMAT_R8G8B8A8_UNORM;
    const size_t bytes =
        pixels.floatingPoint ? pixels.floats.size() * 4 : pixels.bytes.size();
    image.texture = context->createTexture(
        VK_IMAGE_TYPE_2D, format, 0,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        {uint32_t(pixels.width), uint32_t(pixels.height), 1}, 1, 1,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    auto staging = context->createStagingBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    staging->copyDataToBuffer(pixels.floatingPoint
                                  ? static_cast<const void*>(pixels.floats.data())
                                  : pixels.bytes.data(),
                              bytes);
    staging->upload();
    info.submitImmediate([&](VkCommandBuffer cmd) {
      ImageBarrier(*context, cmd, *image.texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {uint32_t(pixels.width), uint32_t(pixels.height), 1};
      context->vk().vkCmdCopyBufferToImage(
          cmd, staging->vkBuffer(), image.texture->vkImage(),
          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
      ImageBarrier(*context, cmd, *image.texture,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    });
    image.sampler =
        context->createSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR, Address(t.wrapS),
                               Address(t.wrapT), VK_SAMPLER_ADDRESS_MODE_REPEAT, 0);
    stats["textureLoads"]++;
    stats["textureBytes"] += bytes;
    stats["textureReadMs"] += pixels.readMs;
    stats["textureConvertMs"] += pixels.convertMs;
    stats["textureUploadMs"] += Ms(start);
    return image;
  }
  Image Texture(const TextureBinding& t, int slot, const ImageProvider& provider) {
    auto key = Key(t, slot);
    if (auto it = textures.find(key); it != textures.end()) return it->second;
    DecodedImage pixels;
    if (!t.file.empty())
      pixels = provider.decode(t, slot);
    else {
      glm::vec4 value(1);
      if (slot == 3) value = glm::vec4(.5, .5, 1, 1);
      if (t.connected) value = t.fallback;
      pixels.bytes.resize(4);
      for (int c = 0; c < 4; ++c)
        pixels.bytes[c] = std::clamp(value[c], 0.f, 1.f) * 255.f + .5f;
    }
    return textures[key] = Upload(t, pixels);
  }
  void Prefetch(const RenderScene& input, const ImageProvider& provider) {
    std::set<std::string> used, sources;
    for (const auto& [key, m] : input.meshes)
      if (m.geometry && !m.geometry->indices.empty()) {
        used.insert(m.material);
        sources.insert(m.source.empty() ? key : m.source);
      }
    for (const auto& [key, s] : input.subsets) {
      auto slash = key.rfind('/');
      if (sources.contains(key.substr(0, slash))) used.insert(s.material);
    }
    struct Request {
      std::string key;
      TextureBinding texture;
      int slot;
      size_t weight;
    };
    std::vector<Request> requests;
    std::set<std::string> pending;
    auto start = Clock::now();
    for (const auto& key : used) {
      auto it = input.materials.find(key);
      if (it == input.materials.end() || !it->second.supported) continue;
      const auto material = ReferenceMaterial(it->second);
      for (int slot = 0; slot < 6; ++slot) {
        const auto& t = material.textures[slot];
        auto k = Key(t, slot);
        if (!t.file.empty() && !textures.contains(k) && pending.insert(k).second) {
          size_t weight = provider.estimate ? provider.estimate(t) : 4096;
          requests.push_back({k, t, slot, weight});
          stats["textureLargestWorkingBytes"] =
              std::max(stats["textureLargestWorkingBytes"], double(weight));
        }
      }
    }
    if (requests.empty()) return;
    if (!provider.decode)
      throw std::invalid_argument("Texture image provider is missing");
    size_t workers =
        provider.concurrency > 1 ? std::min<size_t>(8, provider.concurrency - 1) : 0;
    stats["textureDecodeWorkers"] =
        std::max(stats["textureDecodeWorkers"], double(workers ? workers : 1));
    auto queue = detail::RunTextureLoadQueue(
        requests.size(), workers, 512ull * 1024 * 1024,
        [&](size_t i) { return requests[i].weight; },
        [&](size_t i) { return provider.decode(requests[i].texture, requests[i].slot); },
        [&](size_t i, DecodedImage&& pixels) {
          textures[requests[i].key] = Upload(requests[i].texture, pixels);
        });
    stats["textureDecodeWallMs"] += queue.decodeSpanMs;
    stats["texturePipelineWallMs"] += Ms(start);
    stats["texturePeakWorkingBytes"] =
        std::max(stats["texturePeakWorkingBytes"], double(queue.peakWorkingBytes));
  }
  std::shared_ptr<Geometry> BuildGeometry(const RenderMesh& mesh,
                                          const SurfaceMaterial& material,
                                          const std::vector<uint32_t>& corners) {
    std::ostringstream cache;
    cache << mesh.geometry.get() << '|';
    for (const auto& t : material.textures) cache << t.uvName << '|';
    uint64_t hash = 1469598103934665603ull;
    for (auto c : corners) hash = (hash ^ c) * 1099511628211ull;
    cache << hash;
    auto& entry = geometries[cache.str()];
    if (auto old = entry.lock()) return old;
    auto out = std::make_shared<Geometry>();
    out->owner = mesh.geometry;
    out->count = corners.size();
    const auto& g = *mesh.geometry;
    std::array<const std::span<const glm::vec2>*, 6> uvs{};
    for (int s = 0; s < 6; ++s)
      if (auto it = g.cornerUvs.find(material.textures[s].uvName);
          it != g.cornerUvs.end())
        uvs[s] = &it->second;
    std::vector<SurfaceVertex> vertices;
    vertices.reserve(corners.size());
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (auto i : corners) {
      SurfaceVertex v{};
      v.position = g.points[g.indices[i]];
      lo = glm::min(lo, v.position);
      hi = glm::max(hi, v.position);
      v.normal = i < g.cornerNormals.size()        ? g.cornerNormals[i]
                 : g.indices[i] < g.normals.size() ? g.normals[g.indices[i]]
                                                   : glm::vec3(0, 0, 1);
      for (int s = 0; s < 6; ++s)
        if (uvs[s] && i < uvs[s]->size()) v.uv[s] = (*uvs[s])[i];
      v.tangent = i < g.cornerTangents.size() ? g.cornerTangents[i]
          : g.indices[i] < g.tangents.size() ? g.tangents[g.indices[i]] : glm::vec4(0);
      vertices.push_back(v);
    }
    // Preserve valid authored tangents. Generate a stable basis for other corners.
    for (size_t i = 0; i + 2 < vertices.size(); i += 3) {
      auto& a = vertices[i]; auto& b = vertices[i+1]; auto& c = vertices[i+2];
      auto e1 = b.position-a.position, e2 = c.position-a.position;
      auto d1 = b.uv[0]-a.uv[0], d2 = c.uv[0]-a.uv[0];
      float determinant = d1.x*d2.y-d1.y*d2.x;
      glm::vec3 tangent(0), bitangent(0);
      if (std::abs(determinant) > 1e-10f) {
        tangent = (e1*d2.y-e2*d1.y)/determinant;
        bitangent = (e2*d1.x-e1*d2.x)/determinant;
      }
      for (size_t j=0;j<3;++j) {
        auto& v=vertices[i+j];
        if (glm::length(glm::vec3(v.tangent)) > 1e-6f && std::abs(v.tangent.w)>0) continue;
        auto n=glm::normalize(v.normal);
        auto t=tangent-n*glm::dot(n,tangent);
        if (glm::length(t)<1e-6f)
          t=glm::cross(std::abs(n.z)<.9f ? glm::vec3(0,0,1) : glm::vec3(0,1,0),n);
        t=glm::normalize(t);
        v.tangent=glm::vec4(t,glm::dot(glm::cross(n,t),bitangent)<0 ? -1 : 1);
      }
    }
    std::vector<uint32_t> indices(corners.size());
    std::iota(indices.begin(), indices.end(), 0);
    auto upload = [&](const void* data, size_t size, VkBufferUsageFlags usage) {
      auto buffer = context->createBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                          VMA_MEMORY_USAGE_GPU_ONLY);
      auto staging = context->createStagingBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
      staging->copyDataToBuffer(data, size);
      staging->upload();
      pendingCopies.push_back({staging, buffer, size});
      pendingBytes += size;
      if (pendingBytes >= 64ull * 1024 * 1024) FlushCopies();
      return buffer;
    };
    out->vertices = upload(vertices.data(), vertices.size() * sizeof(SurfaceVertex),
                           VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    out->indices =
        upload(indices.data(), indices.size() * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    out->center = (lo + hi) * .5f;
    out->extents = (hi - lo) * .5f;
    entry = out;
    stats["surfaceVertexUploads"]++;
    return out;
  }
  void PreparePasses(VkFormat color, VkFormat depth) {
    if (geometryPass && color == outputFormat && depth == depthFormat) return;
    outputFormat = color;
    depthFormat = depth;
    deferred.initOffscreen(*context, info.shaderDirectory, color, depth);
    geometryPass = deferred.offscreen();
    lighting.initOffscreen(*context, info.shaderDirectory, color, depth);
    lightingPass = lighting.offscreen();
    if (!shadowPass) {
      shadow.initOffscreen(*context, info.shaderDirectory);
      shadowPass = shadow.offscreen();
      ssao.initOffscreen(*context, info.shaderDirectory);
      ssaoPass = ssao.offscreen();
      culling.initOffscreen(*context, info.shaderDirectory);
      cullingPass = culling.offscreen();
    }
    linePass = std::make_shared<OffscreenPass>(*context);
    linePass->Init(info.shaderDirectory + "/lines.slang",
                   info.shaderDirectory + "/lines.slang", {color}, depth, {}, 96, true,
                   true, true);
    selectionPass = std::make_shared<OffscreenPass>(*context);
    selectionPass->Init(info.shaderDirectory + "/fullscreen.slang",
        info.shaderDirectory + "/selection.slang", {color}, VK_FORMAT_UNDEFINED,
        {{0,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,VK_SHADER_STAGE_FRAGMENT_BIT},
         {1,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,VK_SHADER_STAGE_FRAGMENT_BIT},
         {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,VK_SHADER_STAGE_FRAGMENT_BIT}},
        4, false, false, true);
  }
  void BindGroup(Group& g) {
    if (!geometryPass) return;
    if (g.geometryPass)
      for (auto s : g.sets) g.geometryPass->Free(s);
    if (g.shadowPass)
      for (auto s : g.shadowSets) g.shadowPass->Free(s);
    g.geometryPass = geometryPass;
    g.shadowPass = shadowPass;
    g.sets.clear();
    g.shadowSets.clear();
    for (const auto& f : slots)
      for (int shadow = 0; shadow < 2; ++shadow) {
        auto p = shadow ? shadowPass : geometryPass;
        auto set = p->Allocate();
        for (int i = 0; i < 6; ++i)
          p->Image(set, i, *g.textures[i].texture, g.textures[i].sampler->vkSampler());
        p->Buffer(set, 6, *g.parameters);
        p->Buffer(set, 7, *f->uniform);
        (shadow ? g.shadowSets : g.sets).push_back(set);
      }
  }
  std::shared_ptr<TargetSet> Targets(const FrameRequest& request, FrameSlot& slot) {
    std::array<VkImage, 4> images;
    for (int i = 0; i < 4; ++i) images[i] = request.outputs[i].image;
    auto extent = request.outputs[0].extent;
    if (slot.targets && slot.targets->outputs == images &&
        slot.targets->extent.width == extent.width &&
        slot.targets->extent.height == extent.height)
      return slot.targets;
    auto t = std::make_shared<TargetSet>();
    t->context = context;
    t->sampler = nearest;
    t->comparison = comparison;
    t->passes = {geometryPass, lightingPass, shadowPass, ssaoPass, cullingPass, linePass, selectionPass};
    t->outputs = images;
    t->extent = extent;
    for (int i = 0; i < 6; ++i)
      t->gbuffer[i] = context->createTexture(
          VK_IMAGE_TYPE_2D,
          i == 4 ? VK_FORMAT_R32G32B32A32_SFLOAT
          : i == 5 ? VK_FORMAT_R32G32_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT, 0,
          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
          {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    t->ao = context->createTexture(
        VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    t->shadow = context->createTexture(
        VK_IMAGE_TYPE_2D, VK_FORMAT_D32_SFLOAT, 0,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        {1024, 1024, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    std::vector<VkImageView> views;
    for (auto& g : t->gbuffer) views.push_back(g->vkImageView());
    views.push_back(request.outputs[2].view);
    views.push_back(request.outputs[3].view);
    views.push_back(request.outputs[1].view);
    t->geometry = geometryPass->Framebuffer(views, extent);
    t->lighting = lightingPass->Framebuffer({request.outputs[0].view}, extent);
    t->shadowFb = shadowPass->Framebuffer({t->shadow->vkImageView()}, {1024, 1024});
    t->lines =
        linePass->Framebuffer({request.outputs[0].view, request.outputs[1].view}, extent);
    t->lightingSet = lightingPass->Allocate();
    const int buffers[] = {1,3,0,-1,4,-1,-1,2};
    for(int i=0;i<8;++i) {
      auto image = buffers[i]>=0 ? t->gbuffer[buffers[i]] : i==5 ? t->ao : t->shadow;
      lightingPass->Image(t->lightingSet,i,*image,
          i==6 ? comparison->vkSampler() : nearest->vkSampler(),
          (i==3 || i==6) ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                        : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    lightingPass->Buffer(t->lightingSet, 8, *slot.uniform);
    t->ssaoSet = ssaoPass->Allocate();
    ssaoPass->Image(t->ssaoSet, 0, *t->gbuffer[4], nearest->vkSampler());
    ssaoPass->Image(t->ssaoSet, 1, *t->gbuffer[1], nearest->vkSampler());
    ssaoPass->Image(t->ssaoSet, 2, *t->ao, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
    ssaoPass->Image(t->ssaoSet, 3, *t->shadow, nearest->vkSampler(),
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    ssaoPass->Buffer(t->ssaoSet, 4, *slot.uniform);
    t->selection = selectionPass->Framebuffer({request.outputs[0].view},extent);
    t->selectionSet=selectionPass->Allocate();
    for(uint32_t i=0;i<2;++i) {
      VkDescriptorImageInfo image{VK_NULL_HANDLE,request.outputs[i+2].view,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
      write.dstSet=t->selectionSet; write.dstBinding=i; write.descriptorCount=1;
      write.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; write.pImageInfo=&image;
      context->vk().vkUpdateDescriptorSets(context->device(),1,&write,0,nullptr);
    }
    return slot.targets = t;
  }
};
Renderer::Renderer(RendererCreateInfo info)
    : impl(std::make_unique<Impl>(std::move(info))) {}
Renderer::~Renderer() = default;
void Renderer::Sync(const RenderScene& input, const ImageProvider& images) {
  auto& r = *impl;
  auto start = Clock::now();
  if (r.scene.sceneVersion != input.sceneVersion) {
    for (auto it = r.curves.begin(); it != r.curves.end();)
      if (!input.curves.contains(it->first))
        it = r.curves.erase(it);
      else
        ++it;
    for (const auto& [key, c] : input.curves) {
      auto it = r.curves.find(key);
      if (it != r.curves.end() && it->second->owner == c.owner) continue;
      std::vector<SurfaceVertex> vertices;
      size_t offset = 0;
      for (auto n : c.counts) {
        for (int i = 1; i < n; ++i)
          for (int end = 0; end < 2; ++end) {
            size_t index = offset + i - 1 + end;
            if (index >= c.points.size()) continue;
            SurfaceVertex v{};
            v.position = c.points[index];
            v.normal = c.colors.size() == c.points.size() ? c.colors[index]
                       : c.colors.empty()                 ? glm::vec3(.8f)
                                                          : c.colors[0];
            vertices.push_back(v);
          }
        offset += std::max(n, 0);
      }
      if (vertices.empty()) {
        r.curves.erase(key);
        continue;
      }
      auto resource = std::make_shared<CurveResource>();
      resource->owner = c.owner;
      resource->count = vertices.size();
      resource->vertices = r.context->createPersistentBuffer(
          vertices.size() * sizeof(SurfaceVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
      resource->vertices->copyDataToBuffer(vertices.data(),
                                           vertices.size() * sizeof(SurfaceVertex));
      resource->vertices->upload();
      r.curves[key] = resource;
      r.stats["curveVertexUploads"]++;
    }
    r.scene.curves = input.curves;
    r.scene.sceneVersion = input.sceneVersion;
  }
  if (r.meshVersion == input.meshVersion && r.materialVersion == input.materialVersion &&
      r.subsetVersion == input.subsetVersion && r.lightVersion == input.lightingVersion)
    return;
  if (r.lightVersion != input.lightingVersion) {
    r.scene.lights = input.lights;
    r.stats["lightingUploads"]++;
    r.lightVersion = input.lightingVersion;
  }
  if (r.meshVersion == input.meshVersion && r.materialVersion == input.materialVersion &&
      r.subsetVersion == input.subsetVersion)
    return;
  r.Prefetch(input, images);
  for (auto it = r.meshes.begin(); it != r.meshes.end();)
    if (!input.meshes.contains(it->first))
      it = r.meshes.erase(it);
    else
      ++it;
  for (const auto& [key, mesh] : input.meshes) {
    auto& old = r.meshes[key];
    std::map<std::string, uint64_t> dependencies;
    const auto source = mesh.source.empty() ? key : mesh.source;
    for (const auto& [path, subset] : input.subsets)
      if (path.substr(0, path.rfind('/')) == source && subset.faces &&
          !subset.material.empty())
        dependencies[path] = subset.revision;
    bool rebuild = old.geometry != mesh.geometry || old.dependencies != dependencies ||
                   old.material != mesh.material;
    if (!rebuild && old.revision == mesh.revision &&
        r.materialVersion == input.materialVersion)
      continue;
    std::map<std::string, std::vector<uint32_t>> corners;
    if (mesh.geometry) {
      std::map<int, std::string> bindings;
      for (const auto& [path, rev] : dependencies) {
        const auto& sub = input.subsets.at(path);
        for (int face : *sub.faces) bindings[face] = sub.material;
      }
      for (size_t i = 0; i < mesh.geometry->indices.size(); ++i) {
        int face = i / 3 < mesh.geometry->triangleFaces.size()
                       ? mesh.geometry->triangleFaces[i / 3]
                       : -1;
        auto it = bindings.find(face);
        corners[it == bindings.end() ? mesh.material : it->second].push_back(i);
      }
    }
    std::vector<std::shared_ptr<Group>> next;
    for (auto& [materialKey, list] : corners) {
      SurfaceMaterial material;
      if (auto it = input.materials.find(materialKey); it != input.materials.end())
        material = ReferenceMaterial(it->second);
      if (!rebuild && old.revision == mesh.revision) {
        auto cached = std::find_if(
            old.groups.begin(), old.groups.end(),
            [&](const auto& group) { return group->material == materialKey; });
        if (cached != old.groups.end() &&
            (*cached)->materialRevision == material.revision &&
            (*cached)->materialSupported == material.supported) {
          next.push_back(*cached);
          continue;
        }
      }
      if (!material.supported) material.diffuse = mesh.displayColor;
      auto group = std::make_shared<Group>();
      group->object = key;
      group->material = materialKey;
      group->materialRevision = material.revision;
      group->materialSupported = material.supported;
      group->geometry = r.BuildGeometry(mesh, material, list);
      group->transform = mesh.transform;
      group->selected = mesh.selected;
      group->visible = mesh.visible;
      group->primId = mesh.primId;
      group->instanceId = mesh.instanceId;
      auto& data = group->data;
      data[0] = glm::vec4(material.diffuse, material.opacity);
      data[1] = glm::vec4(material.emissive, material.roughness);
      data[2] = glm::vec4(material.metallic, material.opacityThreshold,
                          material.supported ? 1 : 0, !material.textures[1].file.empty() ? 1 : 0);
      for (int s = 0; s < 6; ++s) {
        auto& t = material.textures[s];
        data[3 + s] = t.scale;
        data[9 + s] = t.bias;
        data[15 + s] = glm::vec4(float(t.channel), !t.file.empty() ? 1 : 0, 0, 0);
        group->textures[s] = r.Texture(t, s, images);
      }
      for (int i = 0; i < 4; ++i) data[51 + i] = mesh.transform[i];
      auto normal = glm::inverseTranspose(glm::mat3(mesh.transform));
      for (int i = 0; i < 3; ++i) data[55 + i] = glm::vec4(normal[i], 0);
      group->parameters = r.context->createPersistentBuffer(
          sizeof(data), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
      group->parameters->copyDataToBuffer(data.data(), sizeof(data));
      group->parameters->upload();
      r.BindGroup(*group);
      next.push_back(group);
      r.stats["surfaceParameterUploads"]++;
      r.stats["bindingUpdates"]++;
    }
    old.geometry = mesh.geometry;
    old.dependencies = dependencies;
    old.material = mesh.material;
    old.revision = mesh.revision;
    old.groups = std::move(next);
  }
  r.FlushCopies();
  for (auto it = r.geometries.begin(); it != r.geometries.end();)
    if (it->second.expired())
      it = r.geometries.erase(it);
    else
      ++it;
  r.groups.clear();
  for (const auto& [key, mesh] : r.meshes)
    for (const auto& g : mesh.groups) r.groups.push_back(g);
  std::stable_sort(r.groups.begin(), r.groups.end(), [](const auto& a, const auto& b) {
    return a->material < b->material;
  });
  r.scene = input;
  r.meshVersion = input.meshVersion;
  r.materialVersion = input.materialVersion;
  r.subsetVersion = input.subsetVersion;
  r.stats["surfaceMeshes"] = input.meshes.size();
  r.stats["resourceSyncMs"] = Ms(start);
}
FrameResult Renderer::Record(VkCommandBuffer cmd, const FrameRequest& request,
                             uint32_t index) {
  auto& r = *impl;
  auto start = Clock::now();
  auto slot = r.slots.at(index);
  auto& f = *slot;
  const auto extent = request.outputs[0].extent;
  for (const auto& image : request.outputs)
    if (!image.image || !image.view || !extent.width || !extent.height ||
        image.extent.width != extent.width || image.extent.height != extent.height)
      throw std::invalid_argument(
          "Engine frame outputs require matching nonzero extents and valid images/views");
  bool first = !r.geometryPass;
  r.PreparePasses(request.outputs[0].format, request.outputs[1].format);
  if (first)
    for (auto& g : r.groups) r.BindGroup(*g);
  auto targets = r.Targets(request, f);
  for (int i = 0; i < 4; ++i) {
    auto attachment = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                             : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    if (request.outputs[i].layout != attachment)
      TransitionExternalImage(*r.context, cmd, request.outputs[i], attachment);
  }
  const auto& v = r.context->vk();
  if (f.queries) {
    if (f.queries->used) {
      uint64_t times[12]{};
      auto result = v.vkGetQueryPoolResults(r.context->device(), f.queries->pool, 0, 12,
                                            sizeof(times), times, sizeof(uint64_t),
                                            VK_QUERY_RESULT_64_BIT);
      if (result == VK_SUCCESS) {
        const char* names[] = {"cullingGpuMs", "shadowGpuMs",   "geometryGpuMs",
                               "ssaoGpuMs",    "lightingGpuMs", "curvesGpuMs"};
        uint64_t mask =
            f.queries->bits == 64 ? ~uint64_t(0) : (uint64_t(1) << f.queries->bits) - 1;
        for (int i = 0; i < 6; ++i)
          r.stats[names[i]] =
              double((times[i * 2 + 1] - times[i * 2]) & mask) *
              r.context->physicalDevice().properties().properties.limits.timestampPeriod /
              1e6;
      }
    }
    v.vkCmdResetQueryPool(cmd, f.queries->pool, 0, 12);
    f.queries->used = true;
  }
  auto stamp = [&](uint32_t query) {
    if (f.queries)
      v.vkCmdWriteTimestamp(cmd,
                            query % 2 ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT
                                      : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            f.queries->pool, query);
  };
  FrameData data;
  data.view = request.view;
  data.projection = request.projection;
  data.vp = request.projection * request.view;
  data.inverseVp = glm::inverse(data.vp);
  data.prevView = request.hasPreviousView ? request.previousView
      : r.haveHistory && r.previousCamera == request.cameraId ? r.previousView : request.view;
  data.camera = glm::vec4(request.camera, 1);
  data.lightingCamera = {data.vp, data.inverseVp, glm::inverse(request.view)};
  data.viewport = glm::vec4(targets->extent.width, targets->extent.height, r.groups.size(), -1);
  if (!std::isfinite(request.lightDistanceScale) || request.lightDistanceScale <= 0)
    throw std::invalid_argument("Light distance scale must be finite and positive");
  data.settings = glm::vec4(request.enableSSAO, request.enableShadows, 0,
                            request.lightDistanceScale);
  RenderLight primary;
  primary.type=RenderLight::Spot;
  primary.transform=glm::inverse(request.view);
  primary.color=glm::vec3(5);
  if (!request.enableCameraLight) {
    primary.color = glm::vec3(0);
    primary.ambientColor = glm::vec3(0);
  }
  bool selected=false;
  auto positional=[](const RenderLight& light) {
    return light.visible && (light.type==RenderLight::Point || light.type==RenderLight::Spot);
  };
  if (!request.primaryLightId.empty()) {
    auto it=r.scene.lights.find(request.primaryLightId);
    if(it!=r.scene.lights.end() && positional(it->second)) { primary=it->second; selected=true; }
    else if(r.invalidLight!=request.primaryLightId) {
      std::cerr << "Engine primary light '" << request.primaryLightId
                << "' is absent, invisible or not positional; camera spotlight "
                << (request.enableCameraLight ? "enabled\n" : "disabled\n");
      r.invalidLight=request.primaryLightId;
    }
  } else for(const auto& [key,light]:r.scene.lights)
    if(positional(light)) { primary=light; selected=true; break; }
  if(selected) r.invalidLight.clear();
  data.light.pos=primary.transform[3];
  data.light.dir=primary.transform*glm::vec4(0,0,1,0);
  data.light.color=glm::vec4(primary.color*primary.intensity*std::exp2(primary.exposure),1);
  data.light.ambientColor=glm::vec4(primary.ambientColor,1);
  data.light.cones=glm::vec4(primary.innerAngle,primary.outerAngle,0,0);
  // Same camera projection range/aspect as the original deferred spotlight.
  data.shadowVp=glm::perspectiveRH_ZO(primary.outerAngle*2,1.f,.1f,4000.f)*glm::inverse(primary.transform);
  data.light.VP=data.shadowVp;
  int shadowIndex=request.enableShadows ? 0 : -1;
  std::vector<VkDrawIndexedIndirectCommand> commands;
  std::vector<Bounds> boxes;
  glm::vec3 lo(1e30f), hi(-1e30f);
  for (const auto& g : r.groups) {
    commands.push_back({g->geometry->count,
                        g->visible && request.visibleMeshes.contains(g->object) ? 1u : 0u,
                        0, 0, 0});
    glm::vec3 center = g->transform * glm::vec4(g->geometry->center, 1);
    glm::mat3 m(g->transform);
    glm::vec3 ext = glm::abs(m[0]) * g->geometry->extents.x +
                    glm::abs(m[1]) * g->geometry->extents.y +
                    glm::abs(m[2]) * g->geometry->extents.z;
    boxes.push_back({glm::vec4(center, 1), glm::vec4(ext, 0)});
    lo = glm::min(lo, center - ext);
    hi = glm::max(hi, center + ext);
  }
  f.uniform->copyDataToBuffer(&data, sizeof(data));
  f.uniform->upload();
  stamp(0);
  if (!commands.empty()) {
    size_t bytes = commands.size() * sizeof(commands[0]);
    if (!f.commands || f.commands->size() != bytes) {
      f.commands = r.context->createPersistentBuffer(
          bytes,
          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
      f.culled = r.context->createBuffer(
          bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
          VMA_MEMORY_USAGE_GPU_ONLY);
      f.bounds = r.context->createPersistentBuffer(boxes.size() * sizeof(Bounds),
                                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
      if (f.cullingSet) f.cullingOwner->Free(f.cullingSet);
      f.cullingOwner = r.cullingPass;
      f.cullingSet = r.cullingPass->Allocate();
      r.cullingPass->Buffer(f.cullingSet, 0, *f.commands);
      r.cullingPass->Buffer(f.cullingSet, 1, *f.bounds);
      r.cullingPass->Buffer(f.cullingSet, 2, *f.culled);
      r.cullingPass->Buffer(f.cullingSet, 7, *f.uniform);
    }
    f.commands->copyDataToBuffer(commands.data(), bytes);
    f.commands->upload();
    f.bounds->copyDataToBuffer(boxes.data(), boxes.size() * sizeof(Bounds));
    f.bounds->upload();
    if (request.enableCulling) {
      r.cullingPass->Bind(cmd, f.cullingSet);
      v.vkCmdDispatch(cmd, (commands.size() + 255) / 256, 1, 1);
      VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
      b.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
      v.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &b, 0, nullptr, 0,
                             nullptr);
    }
  }
  stamp(1);
  auto draw = [&](std::shared_ptr<OffscreenPass> pass, bool shadows) {
    for (size_t i = 0; i < r.groups.size(); ++i) {
      auto& g = *r.groups[i];
      if (!g.visible || !request.visibleMeshes.contains(g.object)) continue;
      pass->Bind(cmd, shadows ? g.shadowSets[index] : g.sets[index]);
      VkBuffer buffer = g.geometry->vertices->vkBuffer();
      VkDeviceSize offset = 0;
      v.vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &offset);
      v.vkCmdBindIndexBuffer(cmd, g.geometry->indices->vkBuffer(), 0,
                             VK_INDEX_TYPE_UINT32);
      Constants c{shadows ? data.shadowVp : data.vp,
                  data.camera,
                  g.selected ? 1.f : 0.f,
                  g.primId,
                  g.instanceId,
                  0};
      v.vkCmdPushConstants(cmd, pass->layout,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(c), &c);
      if (shadows)
        v.vkCmdDrawIndexed(cmd, g.geometry->count, 1, 0, 0, 0);
      else
        v.vkCmdDrawIndexedIndirect(
            cmd, (request.enableCulling ? f.culled : f.commands)->vkBuffer(),
            i * sizeof(VkDrawIndexedIndirectCommand), 1,
            sizeof(VkDrawIndexedIndirectCommand));
    }
  };
  stamp(2);
  // Neutral optional-effect inputs are initialized even when the effects are disabled.
  {
    ImageBarrier(*r.context, cmd, *targets->shadow,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    VkClearValue shadowClear{};
    shadowClear.depthStencil = {1, 0};
    r.shadowPass->Begin(cmd, targets->shadowFb, {1024, 1024}, {shadowClear});
    if (request.enableShadows && shadowIndex >= 0) draw(r.shadowPass, true);
    r.shadowPass->End(cmd);
    ImageBarrier(*r.context, cmd, *targets->shadow,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
  }
  stamp(3);
  stamp(4);
  for (auto& g : targets->gbuffer)
    ImageBarrier(*r.context, cmd, *g, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  std::vector<VkClearValue> clears(9);
  std::memcpy(clears[0].color.float32, &request.clearColor, sizeof(glm::vec4));
  clears[6].color.int32[0] = request.clearPrimId;
  clears[7].color.int32[0] = request.clearInstanceId;
  clears[8].depthStencil = {request.clearDepth, 0};
  r.geometryPass->Begin(cmd, targets->geometry, targets->extent, clears);
  draw(r.geometryPass, false);
  r.geometryPass->End(cmd);
  for (auto& g : targets->gbuffer)
    ImageBarrier(*r.context, cmd, *g, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  stamp(5);
  stamp(6);
  ImageBarrier(*r.context, cmd, *targets->ao, VK_IMAGE_LAYOUT_GENERAL);
  if (!request.enableSSAO) {
    VkClearColorValue neutral{{1, 1, 1, 1}};
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    v.vkCmdClearColorImage(cmd, targets->ao->vkImage(), VK_IMAGE_LAYOUT_GENERAL, &neutral,
                           1, &range);
  }
  if (request.enableSSAO) {
    r.ssaoPass->Bind(cmd, targets->ssaoSet);
    struct AOConstants { glm::mat4 projection; glm::uvec2 resolution; uint32_t frame, pad; };
    // Stable screen-space noise until temporal accumulation is implemented.
    AOConstants ao{request.projection,{extent.width,extent.height},0,0};
    static_assert(sizeof(AOConstants)==80);
    v.vkCmdPushConstants(cmd,r.ssaoPass->layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(ao),&ao);
    v.vkCmdDispatch(cmd, (targets->extent.width + 15) / 16,
                    (targets->extent.height + 15) / 16, 1);
  }
  ImageBarrier(*r.context, cmd, *targets->ao, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  stamp(7);
  stamp(8);
  VkClearValue colorClear{};
  std::memcpy(colorClear.color.float32, &request.clearColor, sizeof(glm::vec4));
  r.lightingPass->Begin(cmd, targets->lighting, targets->extent, {colorClear});
  r.lightingPass->Bind(cmd, targets->lightingSet);
  v.vkCmdDraw(cmd, 4, 1, 0, 0);
  r.lightingPass->End(cmd);
  stamp(9);
  stamp(10);
  struct Lifetime {
    std::shared_ptr<whzcore::Context> context;
    std::shared_ptr<TargetSet> targets;
    std::vector<std::shared_ptr<Group>> groups;
    std::vector<std::shared_ptr<whzcore::Buffer>> buffers;
    std::shared_ptr<FrameSlot> slot;
  };
  auto lifetime = std::make_shared<Lifetime>();
  lifetime->slot = slot;
  lifetime->context = r.context;
  lifetime->targets = targets;
  lifetime->groups = r.groups;
  lifetime->buffers = {f.uniform, f.commands, f.culled, f.bounds};
  lifetime->buffers.reserve(4 + r.curves.size());
  std::vector<glm::ivec2> selectedIds;
  for(const auto& g:r.groups)
    if(g->selected && g->visible && request.visibleMeshes.contains(g->object))
      selectedIds.emplace_back(g->primId,g->instanceId);
  if(!selectedIds.empty()) {
    const size_t bytes=selectedIds.size()*sizeof(glm::ivec2);
    if(!f.selection || f.selection->size()!=bytes)
      f.selection=r.context->createPersistentBuffer(bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    f.selection->copyDataToBuffer(selectedIds.data(),bytes); f.selection->upload();
    lifetime->buffers.push_back(f.selection);
    r.selectionPass->Buffer(targets->selectionSet,2,*f.selection);
    for(int i=2;i<4;++i)
      TransitionExternalImage(*r.context,cmd,request.outputs[i],VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    v.vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,1,&barrier,0,nullptr,0,nullptr);
    r.selectionPass->Begin(cmd,targets->selection,extent,{});
    r.selectionPass->Bind(cmd,targets->selectionSet);
    uint32_t count=selectedIds.size();
    v.vkCmdPushConstants(cmd,r.selectionPass->layout,
        VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,4,&count);
    v.vkCmdDraw(cmd,4,1,0,0);
    r.selectionPass->End(cmd);
    for(int i=2;i<4;++i) {
      auto image=request.outputs[i]; image.layout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      TransitionExternalImage(*r.context,cmd,image,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }
  }
  if (!request.visibleCurves.empty()) {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    v.vkCmdPipelineBarrier(cmd,
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           0, 1, &barrier, 0, nullptr, 0, nullptr);

    r.linePass->Begin(cmd, targets->lines, targets->extent, {});
    for (const auto& key : request.visibleCurves) {
      auto it = r.curves.find(key);
      auto c = r.scene.curves.find(key);
      if (it == r.curves.end() || c == r.scene.curves.end()) continue;
      auto buffer = it->second->vertices->vkBuffer();
      VkDeviceSize offset = 0;
      v.vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &offset);
      Constants push{data.vp * c->second.transform, data.camera, 0, 0, -1, 0};
      v.vkCmdPushConstants(cmd, r.linePass->layout,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(push), &push);
      v.vkCmdDraw(cmd, it->second->count, 1, 0, 0);
      lifetime->buffers.push_back(it->second->vertices);
    }
    r.linePass->End(cmd);
  }
  stamp(11);
  r.previousView=request.view; r.previousCamera=request.cameraId; r.haveHistory=true; ++r.frameIndex;
  r.stats["drawMs"] = Ms(start);
  r.stats["deferredFrames"]++;
  r.stats["cullingPasses"] += request.enableCulling;
  r.stats["ssaoPasses"] += request.enableSSAO;
  r.stats["shadowPasses"] += request.enableShadows && shadowIndex >= 0;
  return {{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
           VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
          lifetime};
}
std::map<std::string, double> Renderer::GetStats() const {
  auto stats = impl->stats;
  VmaTotalStatistics memory{};
  vmaCalculateStatistics(impl->context->memoryAllocator(), &memory);
  stats["engineAllocationBytes"] = memory.total.statistics.allocationBytes;
  stats["gbufferBytes"] = 0;
  for (const auto& f : impl->slots)
    if (f->targets)
      for (const auto& image : f->targets->gbuffer)
        stats["gbufferBytes"] += image->vkDeviceSize();
  return stats;
}
std::vector<PickHit> Renderer::Pick(const glm::vec3& origin, const glm::vec3& direction,
                                    const std::set<std::string>& visible,
                                    const glm::mat4* region) const {
  std::vector<PickHit> hits;
  for (const auto& [key, m] : impl->scene.meshes) {
    if (!m.visible || !m.geometry || !visible.contains(key)) continue;
    const auto& g = *m.geometry;
    for (size_t i = 0; i + 2 < g.indices.size(); i += 3) {
      glm::vec3 a = m.transform * glm::vec4(g.points[g.indices[i]], 1),
                b = m.transform * glm::vec4(g.points[g.indices[i + 1]], 1),
                c = m.transform * glm::vec4(g.points[g.indices[i + 2]], 1);
      auto e1 = b - a, e2 = c - a, p = glm::cross(direction, e2);
      float det = glm::dot(e1, p), distance = -1;
      if (std::abs(det) > 1e-8f) {
        float inv = 1 / det;
        auto t = origin - a;
        float u = glm::dot(t, p) * inv;
        auto q = glm::cross(t, e1);
        float v = glm::dot(direction, q) * inv;
        if (u >= 0 && u <= 1 && v >= 0 && u + v <= 1) distance = glm::dot(e2, q) * inv;
      }
      auto point = origin + direction * distance;
      if (distance < 0) {
        if (!region) continue;
        glm::vec3 lo(1e30f), hi(-1e30f);
        bool valid = true;
        for (auto vertex : {a, b, c}) {
          auto clip = *region * glm::vec4(vertex, 1);
          if (std::abs(clip.w) < 1e-8f) {
            valid = false;
            break;
          }
          auto ndc = glm::vec3(clip) / clip.w;
          lo = glm::min(lo, ndc);
          hi = glm::max(hi, ndc);
        }
        if (!valid || hi.x < -1 || lo.x > 1 || hi.y < -1 || lo.y > 1 || hi.z < 0 ||
            lo.z > 1)
          continue;
        point = (a + b + c) / 3.f;
        distance = glm::length(point - origin);
      }
      hits.push_back({key, m.primId, m.instanceId, int(i / 3), point,
                      glm::normalize(glm::cross(e1, e2)), distance});
    }
  }
  std::sort(hits.begin(), hits.end(),
            [](const auto& a, const auto& b) { return a.distance < b.distance; });
  return hits;
}
}  // namespace whzengine
