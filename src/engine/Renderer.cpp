#include "Renderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <type_traits>

#include "CullingComputePass.h"
#include "DeferredShading.h"
#include "LightingPass.h"
#include "Model.h"
#include "SSAOPass.h"
#include "TextureLoadQueue.h"
#include "core/Buffer.h"
#include "core/DynamicRendering.h"
#include "core/Sampler.h"
#include "core/Texture.h"

namespace whzengine {
namespace {
using whzcore::DynamicRendering;
using whzcore::Pipeline;
using Clock = std::chrono::steady_clock;
double Ms(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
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
  std::vector<Vertex> corners;
  std::shared_ptr<const RenderGeometry> owner;
  glm::vec3 center{0}, extents{0};
};
struct Group {
  std::string object, material;
  uint64_t materialRevision = 0;
  bool materialSupported = false;
  std::shared_ptr<Geometry> geometry;
  float metallic = 0, roughness = 0;
  std::array<Image, 6> textures;
  glm::mat4 transform{1};
  bool selected = false, visible = true;
  int primId = 0, instanceId = -1;
};
// ByteAddressBuffer loads in the example use these exact byte strides.
struct DrawRecord {
  VkDrawIndexedIndirectCommand command;
  uint32_t meshId;
  int32_t materialIndex;
};
struct MaterialRecord {
  int32_t baseColor, baseSampler, roughMetal, roughMetalSampler;
  int32_t normal, normalSampler, emissive, emissiveSampler;
  float metallicFactor, roughnessFactor;
  glm::vec2 padding{};
  glm::vec4 color{1};
};
struct ExampleTransforms {
  glm::mat4 model{1}, view{1}, projection{1}, prevView{1}, jitter{1};
};
static_assert(sizeof(DrawRecord) == 28 && offsetof(DrawRecord, meshId) == 20);
static_assert(sizeof(MaterialRecord) == 64 && offsetof(MaterialRecord, metallicFactor) == 32);
static_assert(sizeof(ExampleTransforms) == 320);

struct BindlessBatch {
  std::array<std::shared_ptr<whzcore::Buffer>, 4> buffers;
  std::shared_ptr<whzcore::Buffer> pickingIds;
  std::vector<Image> textures;
  std::vector<DrawRecord> commands;
  std::vector<size_t> groups;
};
using BindlessBatches = std::vector<BindlessBatch>;
struct BindlessDescriptors {
  struct Batch {
    std::array<VkDescriptorSet, 4> sets{};
    VkDescriptorSet culledStorageSet = VK_NULL_HANDLE;
    CullingComputePass::DescriptorSets cullingSets{};
    std::shared_ptr<whzcore::Buffer> commands, culled, bounds, drawCount;
  };

  std::shared_ptr<whzcore::Pipeline> pass, cullingPass;
  std::shared_ptr<const BindlessBatches> batches;
  std::shared_ptr<whzcore::Sampler> sampler;
  std::vector<Batch> draws;
  VkDescriptorSet viewTransforms = VK_NULL_HANDLE, shadowTransforms = VK_NULL_HANDLE;
  VkDescriptorSet cullingFrustum = VK_NULL_HANDLE;
  std::shared_ptr<whzcore::Buffer> transforms, shadow, frustum;
  ~BindlessDescriptors() {
    for (const auto& draw : draws) {
      for (size_t i = 1; i < draw.sets.size(); ++i) pass->freeDescriptorSet(draw.sets[i]);
      pass->freeDescriptorSet(draw.culledStorageSet);
      for (size_t i = 0; i < CullingComputePass::CAMERA_FRUSTUM_SET; ++i)
        cullingPass->freeDescriptorSet(draw.cullingSets[i]);
    }
    if (viewTransforms) pass->freeDescriptorSet(viewTransforms);
    if (shadowTransforms) pass->freeDescriptorSet(shadowTransforms);
    if (cullingFrustum) cullingPass->freeDescriptorSet(cullingFrustum);
  }
};
struct TargetSet {
  std::shared_ptr<whzcore::Context> context;
  std::vector<std::shared_ptr<whzcore::Pipeline>> passes;
  std::shared_ptr<whzcore::Sampler> sampler, comparison;
  std::array<std::shared_ptr<whzcore::Texture>, 6> gbuffer;
  std::shared_ptr<whzcore::Texture> ao, shadow;
  VkDescriptorSet lightingSet = VK_NULL_HANDLE, ssaoSet = VK_NULL_HANDLE, selectionSet = VK_NULL_HANDLE;
  std::array<VkImage, 4> outputs{};
  std::array<VkImageView, 8> geometryViews;
  std::array<VkImageView, 1> colorView;
  VkImageView depthView, shadowView;
  VkExtent2D extent{};
  ~TargetSet() {
    if (lightingSet) passes[1]->freeDescriptorSet(lightingSet);
    if (ssaoSet) passes[3]->freeDescriptorSet(ssaoSet);
    if (selectionSet) passes[6]->freeDescriptorSet(selectionSet);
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
  std::shared_ptr<whzcore::Buffer> uniform, selection;
  std::shared_ptr<TargetSet> targets;
  std::shared_ptr<BindlessDescriptors> bindless;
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
  DeferredShading deferred, deferredShadow;
  LightingPass lighting;
  SSAOPass ssao;
  CullingComputePass culling;
  std::shared_ptr<whzcore::Pipeline> geometryPass, lightingPass, shadowPass, ssaoPass,
      cullingPass, linePass, selectionPass;
  std::shared_ptr<whzcore::Sampler> nearest, comparison;
  glm::mat4 previousView{1};
  std::string previousCamera, invalidLight;
  uint32_t frameIndex = 0;
  bool haveHistory = false;
  std::map<std::string, Image> textures;
  std::map<std::string, std::weak_ptr<Geometry>> geometries;
  std::vector<std::shared_ptr<Group>> groups;
  std::shared_ptr<BindlessBatches> batches;
  uint32_t textureCapacity = 0;
  Image defaultImage;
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
      barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                              VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
      context->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                                             VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1,
                                         &barrier, 0, nullptr, 0, nullptr);
    });
    pendingCopies.clear();
    pendingBytes = 0;
  }
  std::shared_ptr<whzcore::Buffer> UploadBuffer(const void* data, size_t size,
                                                VkBufferUsageFlags usage) {
    auto buffer = context->createBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                        VMA_MEMORY_USAGE_GPU_ONLY);
    auto staging = context->createStagingBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    staging->copyDataToBuffer(data, size);
    staging->upload();
    pendingCopies.push_back({staging, buffer, size});
    pendingBytes += size;
    if (pendingBytes >= 64ull * 1024 * 1024) FlushCopies();
    return buffer;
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
    if (!context->drawIndirectCountEnabled())
      throw std::runtime_error("Deferred engine requires the Vulkan drawIndirectCount feature");
    if (!std::filesystem::is_regular_file(std::filesystem::path(info.shaderDirectory) /
                                          "gbuffer.slang"))
      throw std::runtime_error("Engine shaders not found in " + info.shaderDirectory);
    const auto& limits = context->physicalDevice().properties().properties.limits;
    if (limits.maxBoundDescriptorSets < 5 || limits.maxPerStageDescriptorStorageBuffers < 5 ||
        limits.maxDescriptorSetStorageBuffers < 5 || limits.maxPerStageResources < 10 ||
        limits.maxPerStageDescriptorSampledImages < 4 || limits.maxDescriptorSetSampledImages < 4)
      throw std::runtime_error(
          "Deferred engine requires bindless descriptor capacity for at least four textures "
          "per draw and five storage buffers");
    textureCapacity = std::min({1024u, limits.maxPerStageDescriptorSampledImages,
                                limits.maxDescriptorSetSampledImages,
                                limits.maxPerStageResources - 6});
    stats["bindlessRendering"] = 1;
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
    std::array<std::span<const glm::vec2>, 2> uvs{};
    std::ostringstream cache;
    cache << mesh.geometry.get() << '|';
    for (size_t slot = 0; slot < uvs.size(); ++slot)
      cache << material.textures[slot].uvName << '|';
    uint64_t hash = 1469598103934665603ull;
    for (auto c : corners) hash = (hash ^ c) * 1099511628211ull;
    cache << hash;
    auto& entry = geometries[cache.str()];
    if (auto old = entry.lock()) return old;
    auto out = std::make_shared<Geometry>();
    out->owner = mesh.geometry;
    const auto& g = *mesh.geometry;
    for (size_t slot = 0; slot < uvs.size(); ++slot)
      if (auto it = g.cornerUvs.find(material.textures[slot].uvName);
          it != g.cornerUvs.end())
        uvs[slot] = it->second;
    std::vector<Vertex> vertices;
    vertices.reserve(corners.size());
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (auto i : corners) {
      Vertex v{};
      v.position = g.points[g.indices[i]];
      lo = glm::min(lo, v.position);
      hi = glm::max(hi, v.position);
      v.normal = i < g.cornerNormals.size()        ? g.cornerNormals[i]
                 : g.indices[i] < g.normals.size() ? g.normals[g.indices[i]]
                                                   : glm::vec3(0, 0, 1);
      if (i < uvs[0].size()) v.texCoord = uvs[0][i];
      if (i < uvs[1].size()) v.texCoord1 = uvs[1][i];
      v.tangent = i < g.cornerTangents.size() ? g.cornerTangents[i]
          : g.indices[i] < g.tangents.size() ? g.tangents[g.indices[i]] : glm::vec4(0);
      vertices.push_back(v);
    }
    // Preserve valid authored tangents. Generate a stable basis for other corners.
    for (size_t i = 0; i + 2 < vertices.size(); i += 3) {
      auto& a = vertices[i]; auto& b = vertices[i+1]; auto& c = vertices[i+2];
      auto e1 = b.position-a.position, e2 = c.position-a.position;
      auto d1 = b.texCoord - a.texCoord, d2 = c.texCoord - a.texCoord;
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
    out->corners = std::move(vertices);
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
    deferred.initPipeline(*context, info.shaderDirectory, depth, textureCapacity);
    geometryPass = deferred.pipeline();
    lighting.initPipeline(*context, info.shaderDirectory, color, depth);
    lightingPass = lighting.pipeline();
    if (!shadowPass) {
      deferredShadow.initPipeline(*context, info.shaderDirectory, VK_FORMAT_D32_SFLOAT,
                                  textureCapacity, true);
      shadowPass = deferredShadow.pipeline();
      ssao.initPipeline(*context, info.shaderDirectory);
      ssaoPass = ssao.pipeline();
      culling.initPipeline(*context, info.shaderDirectory);
      cullingPass = culling.pipeline();
    }
    constexpr auto vertex = VK_SHADER_STAGE_VERTEX_BIT;
    constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
    static_assert(std::is_standard_layout_v<LineVertex>);
    constexpr VkVertexInputBindingDescription lineBinding{
        0, sizeof(LineVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    constexpr VkVertexInputAttributeDescription lineAttributes[]{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(LineVertex, position)},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(LineVertex, color)},
    };

    const auto lines = info.shaderDirectory + "/lines.slang";
    const auto lineVertex = context->createSlangShaderModule(lines, vertex, "vertexMain");
    const auto lineFragment = context->createSlangShaderModule(lines, fragment, "fragmentMain");
    linePass = context->createGraphicsPipeline({
        .sets = {{0, {}}},
        .vertexShader = lineVertex,
        .fragmentShader = lineFragment,
        .pushConstants = {{vertex | fragment, 0, sizeof(Constants)}},
        .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
        .colorTextureFormats = {color},
        .depthTextureFormat = depth,
        .primTopology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
        .cullMode = VK_CULL_MODE_NONE,
        .depthTestEnabled = depth != VK_FORMAT_UNDEFINED,
        .depthWriteEnabled = false,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
        .vertexInputInfo = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .vertexBindingDescriptionCount = 1,
            .pVertexBindingDescriptions = &lineBinding,
            .vertexAttributeDescriptionCount = std::size(lineAttributes),
            .pVertexAttributeDescriptions = lineAttributes,
        },
        .descriptorSetMode = Pipeline::DescriptorSetMode::Recyclable,
    });

    const auto selectionVertex = context->createSlangShaderModule(
        info.shaderDirectory + "/fullscreen.slang", vertex, "vertexMain");
    const auto selectionFragment = context->createSlangShaderModule(
        info.shaderDirectory + "/selection.slang", fragment, "fragmentMain");
    selectionPass = context->createGraphicsPipeline({
        .sets = {{0, {
            {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, fragment},
            {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, fragment},
            {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, fragment},
        }}},
        .vertexShader = selectionVertex,
        .fragmentShader = selectionFragment,
        .pushConstants = {{vertex | fragment, 0, sizeof(uint32_t)}},
        .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
        .colorTextureFormats = {color},
        .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        .cullMode = VK_CULL_MODE_NONE,
        .depthTestEnabled = false,
        .depthWriteEnabled = false,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
        .descriptorSetMode = Pipeline::DescriptorSetMode::Recyclable,
    });
  }
  void BuildBindlessBatches() {
    auto next = std::make_shared<BindlessBatches>();
    const auto& limits = context->physicalDevice().properties().properties.limits;
    const size_t maxVertices = limits.maxStorageBufferRange / sizeof(Vertex);
    const size_t maxDraws =
        std::min({size_t(limits.maxDrawIndirectCount),
                  size_t(limits.maxComputeWorkGroupCount[0]) * 256,
                  limits.maxStorageBufferRange / sizeof(MaterialRecord)});
    constexpr std::array<int, 4> textureSlots{0, 1, 3, 4};
    BindlessBatch batch;
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<MaterialRecord> materials;
    std::vector<glm::ivec2> ids;
    std::map<VkImageView, int32_t> textureIndices;
    constexpr auto storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    auto flush = [&] {
      if (batch.commands.empty()) return;
      if (batch.textures.empty()) batch.textures.push_back(defaultImage);
      if (materials.empty()) materials.emplace_back();
      batch.buffers = {
          UploadBuffer(vertices.data(), vertices.size() * sizeof(vertices[0]), storage),
          UploadBuffer(indices.data(), indices.size() * sizeof(indices[0]),
                       storage | VK_BUFFER_USAGE_INDEX_BUFFER_BIT),
          UploadBuffer(batch.commands.data(), batch.commands.size() * sizeof(DrawRecord), storage),
          UploadBuffer(materials.data(), materials.size() * sizeof(materials[0]), storage),
      };
      batch.pickingIds = UploadBuffer(ids.data(), ids.size() * sizeof(ids[0]), storage);
      next->push_back(std::move(batch));
      batch = {};
      vertices.clear();
      indices.clear();
      materials.clear();
      ids.clear();
      textureIndices.clear();
    };
    for (size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex) {
      const auto& group = *groups[groupIndex];
      auto linear = glm::mat3(group.transform);
      auto normalMatrix = glm::inverseTranspose(linear);
      float handedness = glm::determinant(linear) < 0 ? -1.f : 1.f;
      const auto& corners = group.geometry->corners;
      size_t start = 0;
      while (start < corners.size()) {
        std::set<VkImageView> newTextures;
        for (int slot : textureSlots)
          if (const auto& image = group.textures[slot]; image.texture &&
              !textureIndices.contains(image.texture->vkImageView()))
            newTextures.insert(image.texture->vkImageView());
        if (batch.commands.size() == maxDraws || maxVertices - vertices.size() < 3 ||
            textureIndices.size() + newTextures.size() > textureCapacity)
          flush();

        std::array<int32_t, 4> mapIndices{-1, -1, -1, -1};
        for (size_t i = 0; i < textureSlots.size(); ++i) {
          const auto& image = group.textures[textureSlots[i]];
          if (!image.texture) continue;
          auto [it, inserted] = textureIndices.try_emplace(image.texture->vkImageView(),
                                                           batch.textures.size());
          if (inserted) batch.textures.push_back(image);
          mapIndices[i] = it->second;
        }
        int32_t materialIndex = -1;
        if (group.materialSupported) {
          materialIndex = static_cast<int32_t>(materials.size());
          materials.push_back({mapIndices[0], 0, mapIndices[1], 0, mapIndices[2], 0,
                               mapIndices[3], 0, group.metallic, group.roughness});
        }
        size_t count = std::min(corners.size() - start,
                                (maxVertices - vertices.size()) / 3 * 3);
        VkDrawIndexedIndirectCommand command{static_cast<uint32_t>(count), 1,
                                            static_cast<uint32_t>(indices.size()), 0, 0};
        batch.commands.push_back({command, static_cast<uint32_t>(ids.size()), materialIndex});
        ids.emplace_back(group.primId, group.instanceId);
        batch.groups.push_back(groupIndex);
        // The example has one model matrix and exports its input position to
        // lighting. Supply world-space vertices and leave that matrix identity.
        for (size_t i = start; i < start + count; ++i) {
          const auto& corner = corners[i];
          indices.push_back(static_cast<uint32_t>(vertices.size()));
          vertices.push_back({glm::vec3(group.transform * glm::vec4(corner.position, 1)),
                              normalMatrix * corner.normal,
                              glm::vec4(linear * glm::vec3(corner.tangent),
                                        corner.tangent.w * handedness),
                              corner.texCoord, corner.texCoord1, materialIndex, 0});
        }
        start += count;
      }
    }
    flush();
    FlushCopies();
    stats["bindlessBatches"] = next->size();
    batches = std::move(next);
  }
  std::shared_ptr<BindlessDescriptors> BindlessSets(FrameSlot& frame) {
    if (frame.bindless && frame.bindless->batches == batches &&
        frame.bindless->pass == geometryPass)
      return frame.bindless;
    auto descriptors = std::make_shared<BindlessDescriptors>();
    descriptors->pass = geometryPass;
    descriptors->cullingPass = cullingPass;
    descriptors->batches = batches;
    descriptors->sampler = defaultImage.sampler;
    auto& pass = *descriptors->pass;
    descriptors->transforms = context->createPersistentBuffer(
        sizeof(ExampleTransforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    descriptors->shadow = context->createPersistentBuffer(
        sizeof(ExampleTransforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    descriptors->shadowTransforms = pass.allocateDescriptorSet();
    pass.updateBufferDescriptor(descriptors->shadowTransforms, 0,
                                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, *descriptors->shadow);
    descriptors->viewTransforms = pass.allocateDescriptorSet();
    pass.updateBufferDescriptor(descriptors->viewTransforms, 0,
                                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, *descriptors->transforms);
    descriptors->frustum = context->createPersistentBuffer(
        sizeof(CullingComputePass::ViewBuffer), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    descriptors->cullingFrustum =
        cullingPass->allocateDescriptorSet(CullingComputePass::CAMERA_FRUSTUM_SET);
    cullingPass->updateBufferDescriptor(descriptors->cullingFrustum, 0,
                                        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, *descriptors->frustum);
    constexpr auto storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    constexpr auto indirect = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    descriptors->draws.reserve(batches->size());
    for (const auto& batch : *batches) {
      auto& draw = descriptors->draws.emplace_back();
      auto& sets = draw.sets;
      sets[0] = descriptors->viewTransforms;
      for (uint32_t i = 1; i < sets.size(); ++i) sets[i] = pass.allocateDescriptorSet(i);
      std::vector<VkDescriptorImageInfo> images;
      for (const auto& image : batch.textures)
        images.push_back({VK_NULL_HANDLE, image.texture->vkImageView(),
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
      images.resize(textureCapacity, images.front());
      const VkDescriptorImageInfo sampler{descriptors->sampler->vkSampler()};
      std::array<VkDescriptorBufferInfo, 4> buffers;
      for (size_t i = 0; i < buffers.size(); ++i)
        buffers[i] = {batch.buffers[i]->vkBuffer(), 0, batch.buffers[i]->size()};
      const VkDescriptorBufferInfo ids{batch.pickingIds->vkBuffer(), 0, batch.pickingIds->size()};
      constexpr auto storageBuffer = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      const std::array writes{
          Pipeline::imageDescriptorWrite(sets[1], 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, images),
          Pipeline::imageDescriptorWrite(sets[2], 0, VK_DESCRIPTOR_TYPE_SAMPLER, std::span(&sampler, 1)),
          Pipeline::bufferDescriptorWrite(sets[3], 0, storageBuffer, buffers),
          Pipeline::bufferDescriptorWrite(sets[3], 1, storageBuffer, std::span(&ids, 1))};
      pass.updateDescriptorSets(writes);

      const size_t commandBytes = batch.commands.size() * sizeof(DrawRecord);
      draw.commands = context->createPersistentBuffer(commandBytes, storage | indirect);
      draw.bounds = context->createPersistentBuffer(batch.commands.size() * sizeof(Bounds), storage);
      draw.culled = context->createBuffer(commandBytes, storage | indirect,
                                         VMA_MEMORY_USAGE_GPU_ONLY);
      draw.drawCount = context->createBuffer(
          sizeof(uint32_t), storage | indirect | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
          VMA_MEMORY_USAGE_GPU_ONLY);
      std::array cullingBuffers{draw.bounds, draw.commands, draw.culled, draw.drawCount};
      for (uint32_t i = 0; i < cullingBuffers.size(); ++i) {
        draw.cullingSets[i] = cullingPass->allocateDescriptorSet(i);
        cullingPass->updateBufferDescriptor(draw.cullingSets[i], 0, storageBuffer, *cullingBuffers[i]);
      }
      draw.cullingSets[CullingComputePass::CAMERA_FRUSTUM_SET] = descriptors->cullingFrustum;

      draw.culledStorageSet = pass.allocateDescriptorSet(3);
      buffers[2] = {draw.culled->vkBuffer(), 0, draw.culled->size()};
      const std::array culledWrites{
          Pipeline::bufferDescriptorWrite(draw.culledStorageSet, 0, storageBuffer, buffers),
          Pipeline::bufferDescriptorWrite(draw.culledStorageSet, 1, storageBuffer, std::span(&ids, 1))};
      pass.updateDescriptorSets(culledWrites);
    }
    return frame.bindless = descriptors;
  }
  std::shared_ptr<TargetSet> Targets(const FrameRequest& request, FrameSlot& slot) {
    std::array<VkImage, 4> images;
    for (int i = 0; i < 4; ++i) images[i] = request.outputs[i].image;
    auto extent = request.outputs[0].extent;
    if (slot.targets && slot.targets->passes.front() == geometryPass &&
        slot.targets->outputs == images &&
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
    for (size_t i = 0; i < t->gbuffer.size(); ++i)
      t->geometryViews[i] = t->gbuffer[i]->vkImageView();
    t->geometryViews[6] = request.outputs[2].view;
    t->geometryViews[7] = request.outputs[3].view;
    t->colorView = {request.outputs[0].view};
    t->depthView = request.outputs[1].view;
    t->shadowView = t->shadow->vkImageView();
    t->lightingSet = lightingPass->allocateDescriptorSet();
    constexpr std::array buffers{1, 3, 0, -1, 4, -1, -1, 2};
    std::array<VkDescriptorImageInfo, buffers.size()> lightingImages;
    std::array<VkWriteDescriptorSet, buffers.size() + 1> lightingWrites;
    for (uint32_t i = 0; i < buffers.size(); ++i) {
      const auto& image = buffers[i] >= 0 ? t->gbuffer[buffers[i]] : i == 5 ? t->ao : t->shadow;
      lightingImages[i] = {i == 6 ? comparison->vkSampler() : nearest->vkSampler(),
                           image->vkImageView(),
                           (i == 3 || i == 6) ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                              : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      lightingWrites[i] = Pipeline::imageDescriptorWrite(t->lightingSet, i,
          VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, std::span(&lightingImages[i], 1));
    }
    const VkDescriptorBufferInfo frameData{slot.uniform->vkBuffer(), 0, slot.uniform->size()};
    lightingWrites.back() = Pipeline::bufferDescriptorWrite(t->lightingSet, 8,
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, std::span(&frameData, 1));
    lightingPass->updateDescriptorSets(lightingWrites);
    t->ssaoSet = ssaoPass->allocateDescriptorSet();
    constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    ssaoPass->updateImageDescriptor(t->ssaoSet, 0, sampled, *t->gbuffer[4], nearest->vkSampler());
    ssaoPass->updateImageDescriptor(t->ssaoSet, 1, sampled, *t->gbuffer[1], nearest->vkSampler());
    ssaoPass->updateImageDescriptor(t->ssaoSet, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                    *t->ao, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
    ssaoPass->updateImageDescriptor(t->ssaoSet, 3, sampled, *t->shadow,
                                    nearest->vkSampler(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    ssaoPass->updateBufferDescriptor(t->ssaoSet, 4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                     *slot.uniform);
    t->selectionSet = selectionPass->allocateDescriptorSet();
    std::array<VkDescriptorImageInfo, 2> selectionImages;
    std::array<VkWriteDescriptorSet, selectionImages.size()> selectionWrites;
    for (uint32_t i = 0; i < selectionImages.size(); ++i) {
      selectionImages[i] = {VK_NULL_HANDLE, request.outputs[i + 2].view,
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      selectionWrites[i] = Pipeline::imageDescriptorWrite(t->selectionSet, i,
          VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, std::span(&selectionImages[i], 1));
    }
    selectionPass->updateDescriptorSets(selectionWrites);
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
      std::vector<LineVertex> vertices;
      size_t offset = 0;
      for (auto n : c.counts) {
        for (int i = 1; i < n; ++i)
          for (int end = 0; end < 2; ++end) {
            size_t index = offset + i - 1 + end;
            if (index >= c.points.size()) continue;
            const auto color = c.colors.size() == c.points.size() ? c.colors[index]
                               : c.colors.empty()                 ? glm::vec3(.8f)
                                                                  : c.colors[0];
            vertices.push_back({c.points[index], color});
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
      const size_t vertexBytes = vertices.size() * sizeof(LineVertex);
      resource->vertices =
          r.context->createPersistentBuffer(vertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
      resource->vertices->copyDataToBuffer(vertices.data(), vertexBytes);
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
      group->metallic = material.metallic;
      group->roughness = material.roughness;
      for (int s = 0; s < 6; ++s)
        if (const auto& texture = material.textures[s]; !texture.file.empty())
          group->textures[s] = r.Texture(texture, s, images);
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
  auto previousGroups = std::move(r.groups);
  r.groups.clear();
  for (const auto& [key, mesh] : r.meshes)
    for (const auto& g : mesh.groups) r.groups.push_back(g);
  std::stable_sort(r.groups.begin(), r.groups.end(), [](const auto& a, const auto& b) {
    return a->material < b->material;
  });
  if (!r.batches || previousGroups != r.groups) {
    if (!r.groups.empty() && !r.defaultImage.texture)
      r.defaultImage = r.Texture({}, 0, images);
    r.BuildBindlessBatches();
  }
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
  r.PreparePasses(request.outputs[0].format, request.outputs[1].format);
  auto targets = r.Targets(request, f);
  for (int i = 0; i < 4; ++i) {
    auto attachment = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                             : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    if (request.outputs[i].layout != attachment)
      TransitionExternalImage(*r.context, cmd, request.outputs[i], attachment);
  }
  const auto& v = r.context->vk();
  auto bindless = r.batches && !r.batches->empty() ? r.BindlessSets(f) : nullptr;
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
  data.viewport = glm::vec4(targets->extent.width, targets->extent.height, 0, -1);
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
  size_t candidateCount = 0;
  if (bindless) {
    for (const auto& batch : *r.batches)
      candidateCount += batch.commands.size();
    ExampleTransforms transforms;
    transforms.view = data.view;
    transforms.projection = data.projection;
    transforms.prevView = data.prevView;
    bindless->transforms->copyDataToBuffer(&transforms, sizeof(transforms));
    bindless->transforms->upload();
    if (request.enableShadows) {
      ExampleTransforms shadowTransforms;
      shadowTransforms.projection = data.shadowVp;
      bindless->shadow->copyDataToBuffer(&shadowTransforms, sizeof(shadowTransforms));
      bindless->shadow->upload();
    }
  }
  data.viewport.z = candidateCount;
  f.uniform->copyDataToBuffer(&data, sizeof(data));
  f.uniform->upload();
  stamp(0);
  if (bindless) {
    if (request.enableCulling) {
      const auto rows = glm::transpose(data.vp);
      CullingComputePass::ViewBuffer frustum{{rows[3] + rows[0], rows[3] + rows[1],
          rows[3] - rows[0], rows[3] - rows[1], rows[2], rows[3] - rows[2]}};
      bindless->frustum->copyDataToBuffer(&frustum, sizeof(frustum));
      bindless->frustum->upload();
    }
    std::vector<DrawRecord> commands;
    std::vector<Bounds> boxes;
    for (size_t i = 0; i < r.batches->size(); ++i) {
      const auto& batch = (*r.batches)[i];
      const auto& gpu = bindless->draws[i];
      commands = batch.commands;
      for (size_t j = 0; j < commands.size(); ++j) {
        const auto& group = *r.groups[batch.groups[j]];
        commands[j].command.instanceCount =
            group.visible && request.visibleMeshes.contains(group.object) ? 1 : 0;
      }
      gpu.commands->copyDataToBuffer(commands.data(), commands.size() * sizeof(DrawRecord));
      gpu.commands->upload();
      if (!request.enableCulling) continue;

      boxes.clear();
      boxes.reserve(batch.groups.size());
      for (size_t groupIndex : batch.groups) {
        const auto& group = *r.groups[groupIndex];
        glm::vec3 center = group.transform * glm::vec4(group.geometry->center, 1);
        glm::mat3 m(group.transform);
        glm::vec3 ext = glm::abs(m[0]) * group.geometry->extents.x +
                        glm::abs(m[1]) * group.geometry->extents.y +
                        glm::abs(m[2]) * group.geometry->extents.z;
        boxes.push_back({glm::vec4(center, 1), glm::vec4(ext, 0)});
      }
      gpu.bounds->copyDataToBuffer(boxes.data(), boxes.size() * sizeof(Bounds));
      gpu.bounds->upload();
      r.culling.record(cmd, gpu.cullingSets, *gpu.drawCount,
                       static_cast<uint32_t>(commands.size()));
    }
  }
  stamp(1);
  auto draw = [&](const std::shared_ptr<whzcore::Pipeline>& pass, bool shadows) {
    if (!bindless) return;
    const bool useCulled = !shadows && request.enableCulling;
    for (size_t i = 0; i < r.batches->size(); ++i) {
      const auto& batch = (*r.batches)[i];
      const auto& gpu = bindless->draws[i];
      auto sets = gpu.sets;
      if (shadows) sets[0] = bindless->shadowTransforms;
      if (useCulled) sets[3] = gpu.culledStorageSet;
      pass->bindDescriptorSets(cmd, sets);
      pass->bindIndexBuffer(cmd, batch.buffers[1]->vkBuffer());
      const auto drawCount = static_cast<uint32_t>(batch.commands.size());
      if (useCulled)
        v.vkCmdDrawIndexedIndirectCount(cmd, gpu.culled->vkBuffer(), 0,
                                       gpu.drawCount->vkBuffer(), 0, drawCount,
                                       sizeof(DrawRecord));
      else
        v.vkCmdDrawIndexedIndirect(cmd, gpu.commands->vkBuffer(), 0, drawCount,
                                   sizeof(DrawRecord));
    }
  };
  stamp(2);
  // Neutral optional-effect inputs are initialized even when the effects are disabled.
  {
    ImageBarrier(*r.context, cmd, *targets->shadow,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    VkClearValue shadowClear{};
    shadowClear.depthStencil = {1, 0};
    DynamicRendering::beginRenderingCmd(v, cmd, {1024, 1024}, {}, targets->shadowView,
                                        std::span(&shadowClear, 1));
    r.shadowPass->bind(cmd);
    if (request.enableShadows && shadowIndex >= 0) draw(r.shadowPass, true);
    v.vkCmdEndRendering(cmd);
    ImageBarrier(*r.context, cmd, *targets->shadow,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
  }
  stamp(3);
  stamp(4);
  for (auto& g : targets->gbuffer)
    ImageBarrier(*r.context, cmd, *g, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  std::array<VkClearValue, 9> clears{};
  std::memcpy(clears[0].color.float32, &request.clearColor, sizeof(glm::vec4));
  clears[6].color.int32[0] = request.clearPrimId;
  clears[7].color.int32[0] = request.clearInstanceId;
  clears[8].depthStencil = {request.clearDepth, 0};
  DynamicRendering::beginRenderingCmd(v, cmd, targets->extent, targets->geometryViews,
                                      targets->depthView, clears);
  r.geometryPass->bind(cmd);
  draw(r.geometryPass, false);
  v.vkCmdEndRendering(cmd);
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
    r.ssaoPass->bind(cmd);
    r.ssaoPass->bindDescriptorSets(cmd, std::span(&targets->ssaoSet, 1));
    struct AOConstants { glm::mat4 projection; glm::uvec2 resolution; uint32_t frame, pad; };
    // Stable screen-space noise until temporal accumulation is implemented.
    AOConstants ao{request.projection,{extent.width,extent.height},0,0};
    static_assert(sizeof(AOConstants)==80);
    r.ssaoPass->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(ao), &ao);
    v.vkCmdDispatch(cmd, (targets->extent.width + 15) / 16,
                    (targets->extent.height + 15) / 16, 1);
  }
  ImageBarrier(*r.context, cmd, *targets->ao, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  stamp(7);
  stamp(8);
  VkClearValue colorClear{};
  std::memcpy(colorClear.color.float32, &request.clearColor, sizeof(glm::vec4));
  DynamicRendering::beginRenderingCmd(v, cmd, targets->extent, targets->colorView,
                                      VK_NULL_HANDLE, std::span(&colorClear, 1));
  r.lightingPass->bind(cmd);
  r.lightingPass->bindDescriptorSets(cmd, std::span(&targets->lightingSet, 1));
  v.vkCmdDraw(cmd, 4, 1, 0, 0);
  v.vkCmdEndRendering(cmd);
  stamp(9);
  stamp(10);
  struct Lifetime {
    std::shared_ptr<whzcore::Context> context;
    std::shared_ptr<TargetSet> targets;
    std::vector<std::shared_ptr<Group>> groups;
    std::vector<std::shared_ptr<whzcore::Buffer>> buffers;
    std::shared_ptr<FrameSlot> slot;
    std::shared_ptr<BindlessDescriptors> bindless;
  };
  auto lifetime = std::make_shared<Lifetime>();
  lifetime->slot = slot;
  lifetime->bindless = bindless;
  lifetime->context = r.context;
  lifetime->targets = targets;
  lifetime->groups = r.groups;
  lifetime->buffers = {f.uniform};
  lifetime->buffers.reserve(1 + r.curves.size());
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
    r.selectionPass->updateBufferDescriptor(targets->selectionSet, 2,
                                            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, *f.selection);
    for(int i=2;i<4;++i)
      TransitionExternalImage(*r.context,cmd,request.outputs[i],VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    v.vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,1,&barrier,0,nullptr,0,nullptr);
    DynamicRendering::beginRenderingCmd(v, cmd, extent, targets->colorView,
                                        VK_NULL_HANDLE, {}, VK_ATTACHMENT_LOAD_OP_LOAD);
    r.selectionPass->bind(cmd);
    r.selectionPass->bindDescriptorSets(cmd, std::span(&targets->selectionSet, 1));
    uint32_t count=selectedIds.size();
    r.selectionPass->updatePushConstants(cmd, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                          sizeof(count), &count);
    v.vkCmdDraw(cmd,4,1,0,0);
    v.vkCmdEndRendering(cmd);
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

    DynamicRendering::beginRenderingCmd(v, cmd, targets->extent, targets->colorView,
                                        targets->depthView, {}, VK_ATTACHMENT_LOAD_OP_LOAD);
    r.linePass->bind(cmd);
    for (const auto& key : request.visibleCurves) {
      auto it = r.curves.find(key);
      auto c = r.scene.curves.find(key);
      if (it == r.curves.end() || c == r.scene.curves.end()) continue;
      r.linePass->bindVertexBuffer(cmd, it->second->vertices->vkBuffer());
      Constants push{data.vp * c->second.transform, data.camera, 0, 0, -1, 0};
      r.linePass->updatePushConstants(cmd, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                     sizeof(push), &push);
      v.vkCmdDraw(cmd, it->second->count, 1, 0, 0);
      lifetime->buffers.push_back(it->second->vertices);
    }
    v.vkCmdEndRendering(cmd);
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
