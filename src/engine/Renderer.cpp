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
#include <limits>
#include <mutex>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>

#include "BrdfLut.h"
#include "CullingComputePass.h"
#include "DeferredShading.h"
#include "EnvironmentPass.h"
#include "FrameData.h"
#include "SSAOPass.h"
#include "ShadowNearestPass.h"
#include "Skinning.h"
#include "SkinningPass.h"
#include "LightingPass.h"
#include "MaterialShaderCache.h"
#include "material/MaterialGenerator.h"
#include "material/MaterialLibrary.h"
#include "material/MaterialSource.h"
#include "TAAPass.h"
#include "SamplerTable.h"
#include "SurfaceBatch.h"
#include "SurfaceGeometry.h"
#include "TextureLoadQueue.h"
#include "core/Buffer.h"
#include "core/DynamicRendering.h"
#include "core/Pipeline.h"
#include "core/Sampler.h"
#include "core/Texture.h"

namespace whzengine {

void TransitionExternalImage(whzcore::Context& c, VkCommandBuffer cmd,
                             const ExternalImageDesc& image, VkImageLayout next) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.oldLayout = image.layout;
  b.newLayout = next;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image.image;
  b.subresourceRange = {
      VkImageAspectFlags(image.format == kDepthFormat ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                      : VK_IMAGE_ASPECT_COLOR_BIT),
      0, 1, 0, 1};
  b.srcAccessMask = image.layout == VK_IMAGE_LAYOUT_UNDEFINED
                        ? 0
                        : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  c.vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                              nullptr, 1, &b);
}

namespace {
using whzcore::beginRenderingCmd;
using whzcore::Pipeline;
using Clock = std::chrono::steady_clock;
double Ms(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
struct Constants {
  glm::mat4 vp;
  glm::vec4 camera;
};
static_assert(sizeof(Constants) == 80);
using detail::FrameData;
struct Bounds {
  glm::vec4 center, extents;
};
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
  if (!m.supported)
    for (auto& t : m.textures) t = {};
  return m;
}
SamplerAddress AddressMode(const std::string& wrap) {
  return wrap == "clamp"    ? SamplerAddress::Clamp
         : wrap == "mirror" ? SamplerAddress::Mirror
         : wrap == "black"  ? SamplerAddress::Border
                            : SamplerAddress::Repeat;
}
// Images are cached by file and upload format; address modes and filtering
// come from the shared sampler table (SamplerTable.h), not from the image.
std::string Key(const TextureBinding& t, int slot) {
  std::string k = t.file + (t.srgb ? "|srgb" : "|linear");
  if (t.file.empty()) {
    k += "|slot" + std::to_string(slot);
    if (t.connected)
      for (int i = 0; i < 4; ++i) k += "|" + std::to_string(t.fallback[i]);
  }
  return k;
}
struct Image {
  std::shared_ptr<whzcore::Texture> texture;
};
using detail::Geometry;
struct Group {
  std::string object, material;
  uint64_t materialRevision = 0;
  bool materialSupported = false;
  std::shared_ptr<Geometry> geometry;
  std::array<Image, 6> textures;
  // The batched material: the default shader's record over textures 0, 1, 3
  // and 4, and the images of record.textures in order.
  detail::MaterialRecord record;
  std::vector<Image> recordImages;
  glm::mat4 transform{1};
  bool selected = false, visible = true;
  int primId = 0, instanceId = -1;
  // Skinned groups: rest vertices and skinning inputs on the GPU (null when the
  // group is not skinned), the constant part of the dispatch, and object-space
  // bounds of the current pose.
  std::shared_ptr<SkinningPass::Set> skin;
  std::shared_ptr<const RenderSkin> skinData;
  SkinningPass::Constants skinConstants;
  bool posed = false;
  glm::vec3 posedCenter{0}, posedExtents{0};
};
Bounds WorldBounds(const Group& group) {
  const glm::vec3 localCenter = group.posed ? group.posedCenter : group.geometry->center;
  const glm::vec3 localExtents = group.posed ? group.posedExtents : group.geometry->extents;
  const glm::vec4 center = group.transform * glm::vec4(localCenter, 1);
  const glm::mat3 transform(group.transform);
  const glm::vec3 extents = glm::abs(transform[0]) * localExtents.x +
                           glm::abs(transform[1]) * localExtents.y +
                           glm::abs(transform[2]) * localExtents.z;
  return {center, glm::vec4(extents, 0)};
}

const std::array<glm::vec3, 6> cubeDirections = {{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
                                                 {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
const std::array<glm::vec3, 6> cubeUps = {{{0, -1, 0}, {0, -1, 0}, {0, 0, 1},
                                          {0, 0, -1}, {0, -1, 0}, {0, -1, 0}}};

glm::vec3 LightUp(glm::vec3 direction) {
  return std::abs(direction.y) < .99f ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, 1);
}

// Near plane of point and spot light shadow projections, in scene units.
constexpr float kShadowNear = .1f;

glm::mat4 DirectionalShadow(glm::vec3 direction, glm::vec3 center, float radius) {
  return OrthographicProjection(-radius, radius, -radius, radius, 0, 2 * radius) *
         glm::lookAtRH(center + direction * radius, center, LightUp(direction));
}

// Dome space to world space, ignoring scale.
glm::mat3 DomeRotation(const RenderLight& dome) {
  glm::mat3 rotation(dome.transform);
  for (int axis = 0; axis < 3; ++axis)
    rotation[axis] = glm::dot(rotation[axis], rotation[axis]) > 0
                         ? glm::normalize(rotation[axis])
                         : glm::vec3(axis == 0, axis == 1, axis == 2);
  return rotation;
}

glm::vec3 LightScale(const RenderLight& light) {
  return light.color * light.intensity * std::exp2(light.exposure);
}

uint32_t PrepareLights(FrameData& frame, const RenderScene& scene, const FrameRequest& request,
                       const std::vector<std::shared_ptr<Group>>& groups,
                       const glm::mat4& cameraTransform,
                       const std::function<const EnvironmentPass::Lighting&(const RenderLight&)>&
                           domeLighting,
                       const RenderLight*& dome) {
  std::vector<const RenderLight*> candidates;
  if (const auto primary = scene.lights.find(request.primaryLightId);
      primary != scene.lights.end() && primary->second.visible)
    candidates.push_back(&primary->second);
  for (const auto& [id, light] : scene.lights)
    if (light.visible && (candidates.empty() || candidates.front() != &light))
      candidates.push_back(&light);
  // Only the first selected dome lights the scene. Its brightest spots become
  // directional suns; the rest of its image lights through the world probe.
  std::vector<RenderLight> suns;
  suns.reserve(EnvironmentPass::maxSuns);
  std::vector<const RenderLight*> lights;
  lights.reserve(maxLights);
  const RenderLight* ambientSource = nullptr;
  dome = nullptr;
  for (const auto* light : candidates) {
    if (lights.size() == maxLights) break;
    if (light->type != RenderLight::Dome) {
      if (!ambientSource) ambientSource = light;
      lights.push_back(light);
      continue;
    }
    if (dome) continue;
    dome = light;
    const auto& lighting = domeLighting(*light);
    const auto rotation = DomeRotation(*light);
    const auto scale = LightScale(*light);
    for (const auto& sun : lighting.suns) {
      if (lights.size() == maxLights) break;
      auto& directional = suns.emplace_back();
      directional.type = RenderLight::Directional;
      directional.transform[2] = glm::vec4(rotation * sun.direction, 0);
      directional.color = sun.irradiance * scale;
      // Extraction gathers a wide cone around each sun; its disc is assumed
      // to be the size of the real sun, as UsdLuxDistantLight's angle fallback.
      directional.size = glm::radians(.53f);
      lights.push_back(&directional);
    }
  }
  RenderLight cameraLight;
  if (lights.empty() && !dome && request.enableCameraLight) {
    cameraLight.type = RenderLight::Spot;
    cameraLight.transform = cameraTransform;
    cameraLight.color = glm::vec3(5);
    lights.push_back(&cameraLight);
    ambientSource = &cameraLight;
  }
  // Keep the scene's ambient fill independent of the number of direct lights.
  frame.ambientCount =
      glm::vec4(ambientSource ? ambientSource->ambientColor : glm::vec3(0), lights.size());

  glm::vec3 center(frame.camera);
  float radius = 1.f;
  if (request.enableShadows && !lights.empty()) {
    glm::vec3 low(std::numeric_limits<float>::max()), high(-low);
    for (const auto& group : groups) {
      if (!group->visible || !request.visibleMeshes.contains(group->object)) continue;
      const auto box = WorldBounds(*group);
      low = glm::min(low, glm::vec3(box.center - box.extents));
      high = glm::max(high, glm::vec3(box.center + box.extents));
    }
    if (low.x <= high.x) {
      center = .5f * low + .5f * high;
      radius = std::max(.1f, .51f * glm::length(high - low));
    }
  }
  uint32_t layers = 0;
  for (size_t i = 0; i < lights.size(); ++i) {
    const auto& light = *lights[i];
    auto& gpu = frame.lights[i];
    const glm::vec3 position(light.transform[3]);
    glm::vec3 direction(light.transform[2]);
    direction = glm::dot(direction, direction) > 0 ? glm::normalize(direction) : glm::vec3(0, 0, 1);
    gpu.position = glm::vec4(position, light.type);
    gpu.direction = glm::vec4(direction, layers);
    gpu.color = glm::vec4(LightScale(light), 0);
    const float outer = glm::clamp(light.outerAngle, .001f, glm::pi<float>());
    const bool cube = light.type == RenderLight::Point ||
                      (light.type == RenderLight::Spot && outer >= glm::half_pi<float>());
    gpu.cone = {std::cos(outer), std::cos(glm::clamp(light.innerAngle, 0.f, outer)), cube, 0};
    if (!request.enableShadows) continue;

    // PCSS penumbra radius in shadow UV, per light (see lighting.slang):
    // orthographic size * (receiver - blocker distance), perspective
    // size * (receiver - blocker) / (receiver * blocker).
    const bool soft = request.shadowFilter == ShadowFilter::PCSS && light.size > 0;
    if (light.type == RenderLight::Directional) {
      gpu.shadowVp[0] = DirectionalShadow(direction, center, radius);
      const float halfAngle = std::min(.5f * light.size, 1.f);
      gpu.shadow = {std::tan(halfAngle) / (2 * radius), 0, 2 * radius,
                    float(soft ? FrameData::ShadowPCSSOrthographic : FrameData::ShadowPCF)};
      ++layers;
    } else {
      const float shadowFar = std::max(4000.f, glm::length(position - center) + radius);
      const float halfFov = cube ? glm::quarter_pi<float>() : outer;
      gpu.shadow = {light.size / (2 * std::tan(std::min(halfFov, 1.5f))), kShadowNear, shadowFar,
                    float(soft ? FrameData::ShadowPCSSPerspective : FrameData::ShadowPCF)};
      if (cube) {
        const auto projection =
            PerspectiveProjection(glm::half_pi<double>(), 1.0, kShadowNear, shadowFar);
        for (size_t face = 0; face < cubeDirections.size(); ++face)
          gpu.shadowVp[face] = projection *
              glm::lookAtRH(position, position + cubeDirections[face], cubeUps[face]);
        layers += cubeDirections.size();
      } else {
        gpu.shadowVp[0] = PerspectiveProjection(2.0 * outer, 1.0, kShadowNear, shadowFar) *
                          glm::lookAtRH(position, position - direction, LightUp(direction));
        ++layers;
      }
    }
  }
  return layers;
}
struct ExampleTransforms {
  glm::mat4 model{1}, view{1}, projection{1}, prevView{1}, jitter{1};
};
static_assert(sizeof(ExampleTransforms) == 320);

struct BindlessBatch {
  std::array<std::shared_ptr<whzcore::Buffer>, 4> buffers;
  std::shared_ptr<whzcore::Buffer> pickingIds;
  std::vector<Image> textures;
  // Sorted by bin; bin b holds commands [binFirst[b], binFirst[b + 1]) and
  // draws with the pipeline for binKeys[b]. groups is indexed by meshIndex.
  std::vector<SurfaceDrawCommand> commands;
  std::vector<uint64_t> binKeys;
  std::vector<uint32_t> binFirst;
  // Bins whose shadows evaluate opacity (SurfaceBatchPlan::binMasked).
  std::vector<uint8_t> binMasked;
  // Bins drawn after opaque lighting (SurfaceBatchPlan::binTransmissive).
  std::vector<uint8_t> binTransmissive;
  std::vector<size_t> groups;
  // Where each group part's vertices and indices live, for in-place patches.
  std::vector<detail::SurfaceBatchPlan::Range> ranges;
  // buffers[0] holds positions, then attributes at layout.attributesOffset.
  detail::SurfaceBatchLayout layout{0, 16};
  // The vertex buffer as skinning output, when the batch holds skinned groups.
  std::shared_ptr<SkinningPass::Set> skinVertices;
};
using BindlessBatches = std::vector<BindlessBatch>;
struct BindlessDescriptors {
  struct Batch {
    std::array<VkDescriptorSet, 4> sets{};
    VkDescriptorSet culledStorageSet = VK_NULL_HANDLE;
    CullingComputePass::DescriptorSets cullingSets{};
    // Per-draw transforms, rewritten when Impl::drawDataGeneration changes.
    std::shared_ptr<whzcore::Buffer> commands, culled, bounds, drawCount, transforms;
  };
  // Impl::drawDataGeneration last written to every batch's transforms and bounds.
  uint64_t transformGeneration = ~uint64_t(0), boundsGeneration = ~uint64_t(0);

  std::shared_ptr<whzcore::Pipeline> pass, cullingPass;
  std::shared_ptr<const BindlessBatches> batches;
  // Set 2: the sampler table, shared by every batch. The samplers are held
  // so pending command buffers outlive the renderer (frame lifetime tokens).
  VkDescriptorSet samplers = VK_NULL_HANDLE;
  std::vector<std::shared_ptr<whzcore::Sampler>> samplerTable;
  std::vector<Batch> draws;
  VkDescriptorSet viewTransforms = VK_NULL_HANDLE;
  VkDescriptorSet cullingFrustum = VK_NULL_HANDLE;
  std::shared_ptr<whzcore::Buffer> transforms, frustum;
  ~BindlessDescriptors() {
    for (const auto& draw : draws) {
      for (size_t i : {1, 3}) pass->freeDescriptorSet(draw.sets[i]);
      pass->freeDescriptorSet(draw.culledStorageSet);
      for (size_t i = 0; i < CullingComputePass::CAMERA_FRUSTUM_SET; ++i)
        cullingPass->freeDescriptorSet(draw.cullingSets[i]);
    }
    if (viewTransforms) pass->freeDescriptorSet(viewTransforms);
    if (samplers) pass->freeDescriptorSet(samplers);
    if (cullingFrustum) cullingPass->freeDescriptorSet(cullingFrustum);
  }
};
// Ping-pong TAA history at the output extent. It outlives frame slots: frame N
// writes color[i] and frame N+1, in any slot, reads it.
struct TaaHistory {
  std::array<std::shared_ptr<whzcore::Texture>, 2> color;
  VkExtent2D extent{};
};
// Everything that changes a TAA frame's image apart from the jitter. Equal keys
// on consecutive frames make the frame still, so TAA accumulates it instead of
// blending it with a fixed weight.
struct TaaStillKey {
  glm::mat4 view{1}, projection{1}, previousView{1};
  bool hasPreviousView = false;
  uint32_t width = 0, height = 0;
  std::string cameraId, primaryLightId;
  glm::vec4 clearColor{0};
  float clearDepth = 0;
  std::optional<float> forwardDepthClear;
  bool enableCulling = false, enableSSAO = false, enableShadows = false,
       enableCameraLight = false, showDomeBackground = false;
  float lightDistanceScale = 0, ssaoDistance = 0;
  std::set<std::string> visibleMeshes, visibleCurves;
  // Scene versions and the number of completed texture loads.
  std::array<uint64_t, 6> versions{};
  double textureLoads = 0;
  // Material shaders published so far: each changes the image.
  size_t materialShaders = 0;
  bool operator==(const TaaStillKey&) const = default;
};
struct TargetSet {
  std::shared_ptr<whzcore::Context> context;
  std::vector<std::shared_ptr<whzcore::Pipeline>> passes;
  std::shared_ptr<whzcore::Sampler> sampler, comparison;
  std::array<std::shared_ptr<whzcore::Texture>, 6> gbuffer;
  // SSAO bent normal and visibility, its indirect light, and direct radiance.
  std::shared_ptr<whzcore::Texture> ao, indirect, radiance;
  // Linear HDR scene color; the display pass encodes it into the host output.
  std::shared_ptr<whzcore::Texture> sceneColor;
  // Stencil 1 on visible selected pixels, outlined by the selection passes.
  std::shared_ptr<whzcore::Texture> selectionStencil;
  std::shared_ptr<whzcore::Texture> cameraDepth, shadow;
  // Transmission (lighting.slang's fragmentTransmission): the lit opaque scene
  // with mips, its camera depth, and the farthest transmissive surfaces.
  std::shared_ptr<whzcore::Texture> opaqueColor, opaqueDepth, transmissiveBackDepth;
  // Nearest occluders of the shadow maps, for the PCSS blocker search.
  std::shared_ptr<ShadowNearestPass::Pyramid> shadowNearest;
  std::shared_ptr<EnvironmentPass::Environment> environment;
  std::shared_ptr<BrdfLut> brdfLut;
  VkDescriptorSet lightingSet = VK_NULL_HANDLE, ssaoSet = VK_NULL_HANDLE,
                  selectionMarkSet = VK_NULL_HANDLE, selectionOutlineSet = VK_NULL_HANDLE,
                  displaySet = VK_NULL_HANDLE;
  // TAA history these sets were built against (null until TAA first runs).
  // taaSets[i] writes history color[i] from color[i ^ 1]; displayTaaSets[i]
  // displays color[i].
  std::shared_ptr<TaaHistory> history;
  std::array<VkDescriptorSet, 2> taaSets{}, displayTaaSets{};
  std::array<VkImage, 4> outputs{};
  std::array<VkImageView, 8> geometryViews;
  std::array<VkImageView, 1> sceneColorView, outputColorView, radianceView;
  VkImageView outputDepthView;
  VkExtent2D extent{};
  ~TargetSet() {
    if (lightingSet) passes[1]->freeDescriptorSet(lightingSet);
    if (ssaoSet) passes[3]->freeDescriptorSet(ssaoSet);
    if (selectionMarkSet) passes[6]->freeDescriptorSet(selectionMarkSet);
    if (selectionOutlineSet) passes[10]->freeDescriptorSet(selectionOutlineSet);
    if (displaySet) passes[8]->freeDescriptorSet(displaySet);
    for (auto set : taaSets)
      if (set) passes[9]->freeDescriptorSet(set);
    for (auto set : displayTaaSets)
      if (set) passes[8]->freeDescriptorSet(set);
  }
};
struct CurveResource {
  std::shared_ptr<whzcore::Buffer> vertices;
  std::shared_ptr<const void> owner;
  uint32_t count = 0;
};
// Linear HDR scene color written by lighting, selection and curves. Only the
// display pass writes the host's color format.
constexpr VkFormat kSceneColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
// Selection mask, written by the selection mark pass and read by its outline.
constexpr VkFormat kSelectionStencilFormat = VK_FORMAT_S8_UINT;
// Timestamp pairs: culling, shadow, geometry, SSAO, lighting, curves, direct lighting,
// display, TAA.
constexpr uint32_t queryCount = 18;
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
  // Joint matrices and blend shape weights read by this slot's skinning dispatches.
  std::shared_ptr<SkinningPass::Set> skinPose;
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
  b.subresourceRange = {VkImageAspectFlags(t.isDepth()     ? VK_IMAGE_ASPECT_DEPTH_BIT
                                           : t.isStencil() ? 0
                                                           : VK_IMAGE_ASPECT_COLOR_BIT),
                        0, t.numMipLevels(), 0, t.numLayers()};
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
// Reusable host-visible staging memory. A page returns to the pool when the last
// pending copy or frame lifetime that references it is released.
class StagingPool : public std::enable_shared_from_this<StagingPool> {
 public:
  static constexpr VkDeviceSize pageBytes = 64ull << 20, maxCachedBytes = 512ull << 20;
  struct Page {
    std::shared_ptr<whzcore::Buffer> buffer;
    VkDeviceSize used = 0;
  };
  explicit StagingPool(std::shared_ptr<whzcore::Context> c) : context(std::move(c)) {}
  std::shared_ptr<Page> Acquire(VkDeviceSize bytes) {
    std::unique_ptr<Page> page;
    {
      std::lock_guard lock(mutex);
      auto it = std::find_if(free.begin(), free.end(),
                             [&](const auto& p) { return p->buffer->size() >= bytes; });
      if (it != free.end()) {
        cachedBytes -= (*it)->buffer->size();
        page = std::move(*it);
        free.erase(it);
      }
    }
    if (!page) {
      page = std::make_unique<Page>();
      page->buffer = context->createStagingBuffer(std::max(bytes, pageBytes),
                                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                                  "staging page");
      page->buffer->map();
      ++created;
    }
    page->used = 0;
    std::weak_ptr<StagingPool> pool = weak_from_this();
    return std::shared_ptr<Page>(page.release(), [pool](Page* released) {
      if (auto owner = pool.lock())
        owner->Release(released);
      else
        delete released;
    });
  }
  size_t created = 0;

 private:
  void Release(Page* page) {
    std::lock_guard lock(mutex);
    if (cachedBytes + page->buffer->size() > maxCachedBytes) {
      delete page;
      return;
    }
    cachedBytes += page->buffer->size();
    free.emplace_back(page);
  }
  std::shared_ptr<whzcore::Context> context;
  std::mutex mutex;
  std::vector<std::unique_ptr<Page>> free;
  VkDeviceSize cachedBytes = 0;
};
}  // namespace
struct Renderer::Impl {
  RendererCreateInfo info;
  detail::GeometryWorkers workers;
  std::shared_ptr<whzcore::Context> context;
  std::vector<std::shared_ptr<FrameSlot>> slots;
  DeferredShading deferred, deferredShadow;
  // MaterialX materials: the library and generator (created on first use),
  // generated instances by source, and the compiled shaders. Declared after
  // deferred, whose pipeline the compile workers use, so they stop first.
  std::shared_ptr<const material::MaterialLibrary> materialLibrary;
  std::string materialLibraryError;
  std::unique_ptr<material::MaterialGenerator> materialGenerator;
  struct GeneratedMaterial {
    std::shared_ptr<const material::MaterialSource> source;  // Keeps the key's address
    std::shared_ptr<const material::MaterialInstance> instance;
  };
  std::map<const material::MaterialSource*, GeneratedMaterial> generatedMaterials;
  std::unique_ptr<MaterialShaderCache> materialShaders;
  // Hot reload (RendererCreateInfo::watchShaderSources): the last check and
  // the shader files' names, times and sizes then.
  std::chrono::steady_clock::time_point shaderSourcesChecked{};
  std::string shaderSourcesStamp;
  LightingPass lighting;
  // Computed by the first frame recorded (brdfLutRecorded).
  std::shared_ptr<BrdfLut> brdfLut;
  bool brdfLutRecorded = false;
  SSAOPass ssao;
  CullingComputePass culling;
  SkinningPass skinning;
  // Bumped when skinned batch vertices must be rewritten (new pose, rebuilt or
  // patched batches); Record skins again when it differs from skinnedGeneration.
  uint64_t skinGeneration = 0, skinnedGeneration = ~uint64_t(0);
  TAAPass taa;
  ShadowNearestPass shadowNearestPass;
  EnvironmentPass environmentPass;
  // Dome images by file, plus the uniform white fallback.
  std::map<std::string, std::shared_ptr<EnvironmentPass::Environment>> environments;
  std::shared_ptr<EnvironmentPass::Environment> whiteEnvironment;
  std::shared_ptr<whzcore::Pipeline> geometryPass, lightingPass, directLightingPass, shadowPass,
      ssaoPass, transmissionLightingPass, transmissiveDepthPass,
      cullingPass, linePass, selectionMarkPass, displayPass, taaPass, selectionOutlinePass;
  std::shared_ptr<whzcore::Sampler> nearest, comparison;
  std::vector<std::shared_ptr<whzcore::Sampler>> samplerTable;
  glm::mat4 previousView{1}, previousProjection{1};
  // TAA history and the camera it accumulated. taaCurrent is the image the
  // next resolve writes; taaValid is false after a frame without TAA.
  std::shared_ptr<TaaHistory> taaHistory;
  uint32_t taaCurrent = 0;
  bool taaValid = false;
  std::string taaCamera;
  // Consecutive still frames accumulated into the history, and their key.
  uint32_t taaStillFrames = 0;
  TaaStillKey taaKey;
  std::string previousCamera;
  uint32_t frameIndex = 0;
  bool haveHistory = false;
  std::map<std::string, Image> textures;
  std::vector<std::shared_ptr<Group>> groups;
  std::shared_ptr<BindlessBatches> batches;
  uint32_t textureCapacity = 0;
  Image defaultImage;
  std::map<VkFormat, bool> mipFormats;
  std::map<std::string, std::shared_ptr<CurveResource>> curves;
  struct Copy {
    std::shared_ptr<StagingPool::Page> source;
    VkDeviceSize offset;
    std::shared_ptr<whzcore::Buffer> destination;
    size_t bytes;
    VkDeviceSize destinationOffset = 0;
  };
  std::shared_ptr<StagingPool> stagingPool;
  std::shared_ptr<StagingPool::Page> stagingPage;
  std::vector<Copy> pendingCopies;
  size_t pendingBytes = 0;
  void RecordCopies(VkCommandBuffer cmd) {
    // Patches overwrite buffers that earlier submissions may still read.
    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    before.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    context->vk().vkCmdPipelineBarrier(
        cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &before, 0, nullptr, 0, nullptr);
    for (const auto& c : pendingCopies) {
      VkBufferCopy copy{c.offset, c.destinationOffset, c.bytes};
      context->vk().vkCmdCopyBuffer(cmd, c.source->buffer->vkBuffer(),
                                    c.destination->vkBuffer(), 1, &copy);
    }
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
                            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    context->vk().vkCmdPipelineBarrier(
        cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0, 1, &barrier, 0, nullptr, 0, nullptr);
    stats["bufferCopyBytes"] += pendingBytes;
  }
  // Submit pending copies and wait. Their staging pages are reusable afterwards.
  void FlushCopies() {
    if (pendingCopies.empty()) return;
    const auto start = Clock::now();
    const auto& submit =
        info.submitBufferCopies ? info.submitBufferCopies : info.submitImmediate;
    submit([&](VkCommandBuffer cmd) { RecordCopies(cmd); });
    stats["bufferCopySubmitMs"] += Ms(start);
    stats["bufferCopyFlushes"]++;
    ResetPendingCopies();
  }
  void ResetPendingCopies() {
    pendingCopies.clear();
    stagingPage.reset();
    pendingBytes = 0;
  }
  // Record pending copies into a frame; the frame lifetime keeps their staging.
  void RecordDeferredCopies(VkCommandBuffer cmd,
                            std::vector<std::shared_ptr<const void>>& keep) {
    if (pendingCopies.empty()) return;
    RecordCopies(cmd);
    stats["bufferCopyDeferred"]++;
    for (auto& c : pendingCopies) keep.push_back(std::move(c.source));
    ResetPendingCopies();
  }
  // Reserve staging memory for a copy into destination at destinationOffset.
  // The caller fills the returned pointer and then calls FinishStaging.
  std::byte* StageCopy(const std::shared_ptr<whzcore::Buffer>& destination,
                       VkDeviceSize destinationOffset, size_t size) {
    if (!stagingPage || stagingPage->buffer->size() - stagingPage->used < size)
      stagingPage = stagingPool->Acquire(size);
    const VkDeviceSize offset = stagingPage->used;
    stagingPage->used = (offset + size + 15) & ~VkDeviceSize(15);
    pendingCopies.push_back({stagingPage, offset, destination, size, destinationOffset});
    pendingBytes += size;
    return static_cast<std::byte*>(stagingPage->buffer->map()) + offset;
  }
  void FinishStaging(const Copy& copy) {
    copy.source->buffer->upload(copy.offset, copy.bytes);
  }
  std::shared_ptr<whzcore::Buffer> UploadBuffer(const void* data, size_t size,
                                                VkBufferUsageFlags usage) {
    auto buffer = context->createBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                        VMA_MEMORY_USAGE_GPU_ONLY);
    const auto stageStart = Clock::now();
    std::memcpy(StageCopy(buffer, 0, size), data, size);
    FinishStaging(pendingCopies.back());
    stats["bufferStagingMs"] += Ms(stageStart);
    if (pendingBytes >= StagingPool::pageBytes) FlushCopies();
    return buffer;
  }
  // Overwrite the vertices of groups whose geometry changed in place, when the
  // batch layout is unaffected (same groups, materials, textures, IDs, parts
  // and triangles). Returns false when the batches must be rebuilt instead.
  bool PatchBindlessBatches(const std::vector<std::shared_ptr<Group>>& next) {
    if (!batches || next.size() != groups.size()) return false;
    std::vector<char> changed(next.size(), 0);
    bool any = false;
    for (size_t i = 0; i < next.size(); ++i) {
      if (next[i] == groups[i]) continue;
      const Group &a = *groups[i], &b = *next[i];
      if (a.object != b.object || a.material != b.material ||
          a.materialRevision != b.materialRevision ||
          a.materialSupported != b.materialSupported ||
          std::memcmp(&a.record.header, &b.record.header, sizeof(MaterialHeader)) ||
          a.record.shaderKey != b.record.shaderKey || a.record.params != b.record.params ||
          a.primId != b.primId ||
          a.instanceId != b.instanceId)
        return false;
      if (!a.geometry || !b.geometry ||
          a.geometry->parts != b.geometry->parts ||
          a.geometry->indices != b.geometry->indices)
        return false;
      for (size_t t = 0; t < a.textures.size(); ++t)
        if (a.textures[t].texture != b.textures[t].texture) return false;
      if (a.recordImages.size() != b.recordImages.size()) return false;
      for (size_t t = 0; t < a.recordImages.size(); ++t)
        if (a.recordImages[t].texture != b.recordImages[t].texture) return false;
      changed[i] = any = true;
    }
    if (!any) return true;
    const auto start = Clock::now();
    size_t bytes = 0;
    for (const auto& batch : *batches)
      for (const auto& range : batch.ranges) {
        if (!changed[range.group] || !range.vertexCount) continue;
        const Geometry& geometry = *next[range.group]->geometry;
        // Indices are unchanged, so only the two vertex streams are rewritten.
        auto stage = [&](size_t destination, const void* source, size_t size) {
          std::memcpy(StageCopy(batch.buffers[0], destination, size), source, size);
          FinishStaging(pendingCopies.back());
          bytes += size;
          if (pendingBytes > std::max<size_t>(info.deferredCopyBytes, StagingPool::pageBytes))
            FlushCopies();
        };
        stage(range.vertexDestination * kSurfacePositionBytes,
              geometry.positions.data() + range.vertexSource,
              range.vertexCount * kSurfacePositionBytes);
        stage(batch.layout.attributesOffset +
                  range.vertexDestination * sizeof(SurfaceAttributes),
              geometry.attributes.data() + range.vertexSource,
              range.vertexCount * sizeof(SurfaceAttributes));
      }
    stats["batchPatches"]++;
    stats["batchPatchBytes"] += bytes;
    stats["batchPatchMs"] += Ms(start);
    if (pendingBytes > info.deferredCopyBytes) FlushCopies();
    return true;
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
           subsetVersion = ~uint64_t(0), lightVersion = ~uint64_t(0),
           transformVersion = ~uint64_t(0), poseVersion = ~uint64_t(0);
  // Bumped whenever group transforms or geometry bounds may have changed, so
  // Record re-uploads per-draw transforms and culling bounds only then.
  uint64_t drawDataGeneration = 0;
  // Apply transform-only edits to the cached groups and the picking scene.
  void UpdateTransforms(const RenderScene& input) {
    for (const auto& [key, mesh] : input.meshes) {
      if (auto entry = meshes.find(key); entry != meshes.end())
        for (const auto& group : entry->second.groups) group->transform = mesh.transform;
      if (auto cached = scene.meshes.find(key); cached != scene.meshes.end())
        cached->second.transform = mesh.transform;
    }
    transformVersion = input.transformVersion;
    ++drawDataGeneration;
    stats["transformUpdates"]++;
  }
  // Upload a skinned group's rest vertices and skinning inputs. Layout matches
  // the offsets in shaders/skinning.slang.
  void CreateSkin(Group& group, const RenderMesh& mesh) {
    const RenderSkin& skin = *mesh.skin;
    const Geometry& geometry = *group.geometry;
    const std::span<const uint32_t> vertexPoints = geometry.vertexPoints;
    skinning.ensure(*context, info.shaderDirectory);
    auto align = [](size_t bytes) { return (bytes + 15) & ~size_t(15); };
    SkinningPass::Constants c;
    size_t size = align(geometry.positions.size() * kSurfacePositionBytes);
    const size_t restAttributesOffset = size;
    size = align(size + geometry.attributes.size() * sizeof(SurfaceAttributes));
    const size_t pointsOffset = size;
    size = align(size + vertexPoints.size_bytes());
    const size_t influencesOffset = size;
    size = align(size + skin.influences.size_bytes());
    const size_t rangesOffset = size;
    size = align(size + skin.blendShapeOffsetRanges.size_bytes());
    const size_t offsetsOffset = size;
    size = std::max<size_t>(align(size + skin.blendShapeOffsets.size_bytes()), 16);
    const auto& limits = context->physicalDevice().properties().properties.limits;
    if (size > limits.maxStorageBufferRange) {
      stats["skinningOversized"]++;
      return;  // Drawn in rest pose.
    }
    std::vector<std::byte> bytes(size);
    auto put = [&](size_t offset, auto span) {
      if (!span.empty()) std::memcpy(bytes.data() + offset, span.data(), span.size_bytes());
    };
    put(0, std::span(geometry.positions));
    put(restAttributesOffset, std::span(geometry.attributes));
    put(pointsOffset, vertexPoints);
    put(influencesOffset, skin.influences);
    put(rangesOffset, skin.blendShapeOffsetRanges);
    put(offsetsOffset, skin.blendShapeOffsets);
    c.restAttributesOffset = uint32_t(restAttributesOffset);
    c.vertexPointsOffset = uint32_t(pointsOffset);
    c.influencesOffset = uint32_t(influencesOffset);
    c.rangesOffset = uint32_t(rangesOffset);
    c.offsetsOffset = uint32_t(offsetsOffset);
    c.rangeCount = uint32_t(skin.blendShapeOffsetRanges.size());
    c.stride = uint32_t(std::max(skin.influencesPerPoint, 0));
    c.flags = skin.constantInfluences ? 1u : 0u;
    group.skin = skinning.makeSet(SkinningPass::SKIN_SET,
                                  UploadBuffer(bytes.data(), size,
                                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT));
    group.skinConstants = c;
    group.skinData = mesh.skin;
    stats["skinUploadBytes"] += double(size);
  }
  static void PoseGroup(Group& group, const RenderMesh& mesh) {
    if (!group.skin || !group.skinData) return;
    PosedBounds(*group.skinData, mesh.pose, group.geometry->center, group.geometry->extents,
                group.posedCenter, group.posedExtents);
    group.posed = true;
  }
  // Apply pose-only edits: posed bounds now, vertices in the next Record.
  void UpdatePoses(const RenderScene& input) {
    for (const auto& [key, mesh] : input.meshes) {
      if (!mesh.skin) continue;
      if (auto cached = scene.meshes.find(key); cached != scene.meshes.end())
        cached->second.pose = mesh.pose;
      if (auto entry = meshes.find(key); entry != meshes.end())
        for (const auto& group : entry->second.groups) PoseGroup(*group, mesh);
    }
    poseVersion = input.poseVersion;
    ++drawDataGeneration;
    ++skinGeneration;
    stats["poseUpdates"]++;
  }
  // Skin every skinned group into the batch vertex buffers when the pose or
  // the batches changed since the last dispatch.
  void RecordSkinning(VkCommandBuffer cmd, FrameSlot& frame) {
    if (!batches || skinnedGeneration == skinGeneration) return;
    skinnedGeneration = skinGeneration;
    struct PoseRange {
      uint32_t poseOffset, weightOffset, weightCount, jointCount;
    };
    std::map<std::string_view, PoseRange> ranges;
    std::vector<glm::vec4> pose;
    for (const auto& group : groups) {
      if (!group->skin || ranges.contains(group->object)) continue;
      const auto mesh = scene.meshes.find(group->object);
      if (mesh == scene.meshes.end()) continue;
      const RenderPose& p = mesh->second.pose;
      PoseRange range{uint32_t(pose.size() * sizeof(glm::vec4)), 0,
                      uint32_t(p.blendShapeWeights.size()), uint32_t(p.joints.size())};
      for (const glm::mat4& m : p.joints) {
        const glm::mat3 normal = glm::inverseTranspose(glm::mat3(m));
        pose.insert(pose.end(), {m[0], m[1], m[2], m[3], glm::vec4(normal[0], 0),
                                 glm::vec4(normal[1], 0), glm::vec4(normal[2], 0)});
      }
      range.weightOffset = uint32_t(pose.size() * sizeof(glm::vec4));
      for (size_t i = 0; i < p.blendShapeWeights.size(); i += 4) {
        glm::vec4 weights(0);
        for (size_t k = 0; k < 4 && i + k < p.blendShapeWeights.size(); ++k)
          weights[int(k)] = p.blendShapeWeights[i + k];
        pose.push_back(weights);
      }
      ranges.emplace(group->object, range);
    }
    if (ranges.empty()) return;
    const size_t bytes = std::max<size_t>(pose.size() * sizeof(glm::vec4), 16);
    if (!frame.skinPose || frame.skinPose->buffer->size() < bytes)
      frame.skinPose = skinning.makeSet(
          SkinningPass::POSE_SET,
          context->createPersistentBuffer(std::max(bytes, size_t(64) << 10),
                                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                          "skinning pose"));
    if (!pose.empty()) {
      frame.skinPose->buffer->copyDataToBuffer(pose.data(), pose.size() * sizeof(glm::vec4));
      frame.skinPose->buffer->upload();
    }
    skinning.begin(cmd);
    size_t vertices = 0;
    for (const auto& batch : *batches) {
      if (!batch.skinVertices) continue;
      for (const auto& range : batch.ranges) {
        const Group& group = *groups[range.group];
        if (!group.skin) continue;
        const auto found = ranges.find(group.object);
        if (found == ranges.end()) continue;
        SkinningPass::Constants c = group.skinConstants;
        c.count = uint32_t(range.vertexCount);
        c.source = uint32_t(range.vertexSource);
        c.destination = uint32_t(range.vertexDestination);
        c.attributesOffset = uint32_t(batch.layout.attributesOffset);
        c.poseOffset = found->second.poseOffset;
        c.weightOffset = found->second.weightOffset;
        c.weightCount = found->second.weightCount;
        c.jointCount = found->second.jointCount;
        skinning.dispatch(cmd, *frame.skinPose, *group.skin, *batch.skinVertices, c);
        vertices += range.vertexCount;
      }
    }
    skinning.end(cmd);
    stats["skinningDispatches"]++;
    stats["skinnedVertices"] = double(vertices);
    stats["skinningPoseBytes"] = double(pose.size() * sizeof(glm::vec4));
  }
  VkFormat outputFormat = VK_FORMAT_UNDEFINED;
  explicit Impl(RendererCreateInfo i)
      : info(std::move(i)), workers(info.geometryWorkers), context(info.context) {
    if (!context || !info.submitImmediate || !info.frameSlots)
      throw std::invalid_argument(
          "Engine renderer needs context, frame slots and upload submission");
    if (!std::filesystem::is_regular_file(std::filesystem::path(info.shaderDirectory) /
                                          "gbuffer.slang"))
      throw std::runtime_error("Engine shaders not found in " + info.shaderDirectory);
    const auto& limits = context->physicalDevice().properties().properties.limits;
    // The geometry passes bind five batch buffers plus picking IDs and transforms.
    if (limits.maxBoundDescriptorSets < 5 ||
        limits.maxPerStageDescriptorStorageBuffers < 6 ||
        limits.maxDescriptorSetStorageBuffers < 7 || limits.maxPerStageResources < 10 ||
        limits.maxPerStageDescriptorSampledImages < 4 ||
        limits.maxDescriptorSetSampledImages < 4)
      throw std::runtime_error(
          "Deferred engine requires bindless descriptor capacity for at least four "
          "textures "
          "per draw and six storage buffers per stage");
    textureCapacity =
        std::min({1024u, limits.maxPerStageDescriptorSampledImages,
                  limits.maxDescriptorSetSampledImages, limits.maxPerStageResources - 6});
    stats["geometryWorkers"] = std::max<size_t>(1, info.geometryWorkers);
    stats["bindlessRendering"] = 1;
    if (limits.maxColorAttachments < 8 || limits.maxFragmentOutputAttachments < 8 ||
        limits.maxFragmentCombinedOutputResources < 8 ||
        limits.maxPerStageDescriptorSamplers < kSamplerTableSize ||
        limits.maxDescriptorSetSamplers < kSamplerTableSize ||
        limits.maxPushConstantsSize < 96)
      throw std::runtime_error(
          "Deferred engine requires eight color attachments, a 32-entry sampler table "
          "and 96-byte push constants");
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
        ci.queryCount = queryCount;
        VK_CHECK(context->vk().vkCreateQueryPool(context->device(), &ci, nullptr,
                                                 &f->queries->pool));
      }
    nearest = context->createSampler(
        VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0);
    samplerTable.resize(kSamplerTableSize);
    for (uint32_t u = 0; u < kSamplerAddressModes; ++u)
      for (uint32_t v = 0; v < kSamplerAddressModes; ++v)
        for (uint32_t f = 0; f < kSamplerFilters; ++f) {
          const auto au = SamplerAddress(u), av = SamplerAddress(v);
          const auto filter = f == uint32_t(SamplerFilter::Nearest) ? VK_FILTER_NEAREST
                                                                    : VK_FILTER_LINEAR;
          samplerTable[SamplerIndex(au, av, SamplerFilter(f))] = context->createSampler(
              filter, filter, VkAddressMode(au), VkAddressMode(av),
              VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_LOD_CLAMP_NONE,
              "material " + std::to_string(SamplerIndex(au, av, SamplerFilter(f))));
        }
    comparison = std::make_shared<whzcore::Sampler>(
        *context, VK_FILTER_NEAREST, VK_FILTER_NEAREST,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0, true, kDepthCompareOp, "shadow PCF");
    for (auto format : {VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT,
                        VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_R32_SINT}) {
      VkFormatProperties properties{};
      context->instanceVk().vkGetPhysicalDeviceFormatProperties(
          context->physicalDevice().vkPhysicalDevice(), format, &properties);
      if ((properties.optimalTilingFeatures & (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                                               VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) !=
          (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
        throw std::runtime_error("Deferred engine G-buffer formats are unsupported");
    }
    stagingPool = std::make_shared<StagingPool>(context);
    stats["curveVertexUploads"] = 0;
    stats["textureWorkingBudgetBytes"] = 512ull * 1024 * 1024;
    if (!info.pipelineCachePath.empty())
      stats["pipelineCacheLoaded"] = context->loadPipelineCache(info.pipelineCachePath);
  }
  ~Impl() {
    materialShaders.reset();  // Waits for running compiles
    if (!info.pipelineCachePath.empty()) {
      try {
        context->savePipelineCache(info.pipelineCachePath);
      } catch (const std::exception& e) {
        std::cerr << "Wolfi: cannot save the pipeline cache: " << e.what() << "\n";
      }
    }
  }
  // Materials the scene's meshes and subsets draw with.
  static std::set<std::string> UsedMaterials(const RenderScene& input) {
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
    return used;
  }
  MaterialShaderCache& MaterialShaders() {
    if (!materialShaders) {
      if (!geometryPass) CreatePasses();
      materialShaders = std::make_unique<MaterialShaderCache>(
          MaterialShaderCache::Options{info.shaderDirectory,
                                       std::max<size_t>(1, info.materialShaderThreads), 256,
                                       info.materialDumpDirectory, info.shaderCacheDirectory},
          [this](const whzcore::CompiledEntryPoint& gbuffer,
                 const whzcore::CompiledEntryPoint& shadow, const std::string& name) {
            return MaterialShaderCache::Pipelines{
                deferred.materialPipeline(gbuffer, name),
                deferredShadow.materialPipeline(shadow, name + "_shadow")};
          });
    }
    return *materialShaders;
  }
  // Generates the MaterialX materials in use (once per source) and drops
  // the instances of sources no longer in the scene.
  void GenerateMaterials(const RenderScene& input, const std::set<std::string>& used) {
    std::set<const material::MaterialSource*> live;
    const auto start = Clock::now();
    for (const auto& key : used) {
      const auto it = input.materials.find(key);
      if (it == input.materials.end() || !it->second.mtlx) continue;
      const auto& source = it->second.mtlx;
      live.insert(source.get());
      if (generatedMaterials.contains(source.get())) continue;
      GeneratedMaterial& generated = generatedMaterials[source.get()];
      generated.source = source;
      if (!materialLibrary && materialLibraryError.empty()) {
        if (info.materialLibrary.empty())
          materialLibraryError = "no MaterialX library (RendererCreateInfo::materialLibrary)";
        else
          materialLibrary = material::MaterialLibrary::Load(info.materialLibrary,
                                                            &materialLibraryError);
        if (!materialLibrary)
          std::cerr << "Wolfi: MaterialX materials draw with their fallback constants: "
                    << materialLibraryError << "\n";
      }
      if (!materialLibrary) {
        stats["materialGenerateFailures"]++;
        continue;
      }
      if (!materialGenerator)
        materialGenerator = std::make_unique<material::MaterialGenerator>(materialLibrary);
      try {
        const auto element = material::MaterialElement(*source);
        if (!element)
          throw std::runtime_error(source->element.empty() ? "no material in the document"
                                                           : "no element " + source->element);
        generated.instance = std::make_shared<const material::MaterialInstance>(
            materialGenerator->Generate(element));
        stats["materialGenerations"]++;
      } catch (const std::exception& e) {
        stats["materialGenerateFailures"]++;
        std::cerr << "Wolfi: material " << key << " draws with its fallback constants: "
                  << e.what() << "\n";
      }
    }
    std::erase_if(generatedMaterials,
                  [&](const auto& item) { return !live.contains(item.first); });
    stats["materialGenerateMs"] += Ms(start);
  }
  const material::MaterialInstance* Instance(const SurfaceMaterial& material) const {
    if (!material.mtlx) return nullptr;
    const auto it = generatedMaterials.find(material.mtlx.get());
    return it == generatedMaterials.end() ? nullptr : it->second.instance.get();
  }
  // A generated texture: uploaded unconverted, the shader decodes its color space.
  // UDIM tiles 1001 to 1100: ten columns by ten rows.
  static constexpr uint32_t kUdimTiles = 100;
  static void Store(std::vector<std::byte>& bytes, uint32_t offset, int32_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
  }
  static TextureBinding GeneratedTexture(const material::TextureBinding& texture) {
    TextureBinding binding;
    binding.file = texture.file;
    binding.connected = true;
    return binding;
  }
  // The images of a generated texture: itself (tile 0), or for a file name
  // with a <UDIM> token the tiles 1001 to 1100 that exist on disk.
  static std::vector<std::pair<int, TextureBinding>> GeneratedImages(
      const material::TextureBinding& texture) {
    static const std::string token = "<UDIM>";
    const auto at = texture.file.find(token);
    if (at == std::string::npos) return {{0, GeneratedTexture(texture)}};
    std::vector<std::pair<int, TextureBinding>> tiles;
    for (int tile = 1001; tile <= 1100; ++tile) {
      material::TextureBinding one = texture;
      one.file.replace(at, token.size(), std::to_string(tile));
      std::error_code error;
      if (std::filesystem::is_regular_file(one.file, error))
        tiles.emplace_back(tile, GeneratedTexture(one));
    }
    return tiles;
  }
  // The mesh UV set feeding a generated material's texture coordinate 0: the
  // primvar it names, or the first of the mesh's sets the default primvar
  // table assigns to it ("st" when none does).
  static std::string Texcoord0(const material::MaterialInstance& instance,
                               const RenderGeometry* geometry) {
    for (const auto& binding : instance.primvars)
      if (binding.slot == material::VertexSlot::Texcoord0 && !binding.primvar.empty())
        return binding.primvar;
    static const auto slots = material::DefaultPrimvarSlots();
    if (geometry && !geometry->cornerUvs.contains("st"))
      for (const auto& [name, uvs] : geometry->cornerUvs)
        if (auto it = slots.find(name); it != slots.end() &&
                                        it->second == material::VertexSlot::Texcoord0)
          return name;
    return "st";
  }
  // A generated material's record: its parameter block, its textures, and
  // the SurfaceMaterial constants in the header for the default shader.
  detail::MaterialRecord GeneratedRecord(const SurfaceMaterial& material,
                                         const material::MaterialInstance& instance,
                                         glm::vec3 displayColor, std::vector<Image>& images,
                                         const ImageProvider& provider) {
    detail::MaterialRecord record;
    record.header.baseColor =
        glm::vec4(material.supported ? material.diffuse : displayColor, material.opacity);
    record.header.emission = glm::vec4(material.emissive, material.metallic);
    record.header.roughness = material.roughness;
    record.header.flags = kMaterialFlagGeneratedParams;
    if (instance.masked) record.header.flags |= kMaterialFlagShadowMasked;
    if (instance.transmissive) record.header.flags |= kMaterialFlagTransmissive;
    record.shaderKey = instance.shader->key;
    record.params = instance.params;
    // images parallels record.textures: batches look images up by index.
    auto add = [&](Image image, uint32_t offset) {
      record.textures.push_back(
          {image.texture ? image.texture->vkImageView() : VK_NULL_HANDLE, offset});
      images.push_back(std::move(image));
    };
    for (const auto& texture : instance.textures) {
      if (texture.file.empty()) {  // No image: the shader reads zero
        add({}, texture.offset);
        continue;
      }
      if (texture.file.find("<UDIM>") == std::string::npos) {
        add(Texture(GeneratedTexture(texture), 0, provider), texture.offset);
        continue;
      }
      // UDIM: a table of the tiles' images (1001 to 1100, -1 where missing)
      // after the parameter block. The field's image holds -2 minus the
      // table's distance in words (material_prelude.slang), and its sampler
      // clamps, so filtering stays within each tile.
      const auto table = uint32_t(record.params.size());
      record.params.resize(table + kUdimTiles * sizeof(int32_t));
      for (uint32_t tile = 0; tile < kUdimTiles; ++tile)
        Store(record.params, table + tile * 4, int32_t(-1));
      Store(record.params, texture.offset, int32_t(-2 - int32_t((table - texture.offset) / 4)));
      Store(record.params, texture.offset + 4,
            int32_t(SamplerIndex(SamplerAddress::Clamp, SamplerAddress::Clamp)));
      for (auto& [tile, binding] : GeneratedImages(texture))
        add(Texture(binding, 0, provider), table + uint32_t(tile - 1001) * 4);
      stats["materialUdimTextures"]++;
    }
    if (!MaterialShaders().Request(instance.shader)) stats["materialShadersRefused"]++;
    return record;
  }
  bool CanGenerateMips(VkFormat format) {
    if (auto it = mipFormats.find(format); it != mipFormats.end()) return it->second;
    VkFormatProperties properties{};
    context->instanceVk().vkGetPhysicalDeviceFormatProperties(
        context->physicalDevice().vkPhysicalDevice(), format, &properties);
    constexpr VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                            VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return mipFormats[format] = (properties.optimalTilingFeatures & needed) == needed;
  }
  Image Upload(const TextureBinding& t, const DecodedImage& pixels) {
    auto start = Clock::now();
    Image image;
    const auto format = pixels.floatingPoint ? VK_FORMAT_R32G32B32A32_SFLOAT
                        : t.srgb             ? VK_FORMAT_R8G8B8A8_SRGB
                                             : VK_FORMAT_R8G8B8A8_UNORM;
    const auto bytes = pixels.floatingPoint ? std::as_bytes(std::span(pixels.floats))
                                            : std::as_bytes(pixels.BytePixels());
    // The full mip chain is generated by blits; formats that cannot be blitted
    // with linear filtering keep a single level.
    const bool mips = (pixels.width > 1 || pixels.height > 1) && CanGenerateMips(format);
    image.texture = context->createTexture(
        VK_IMAGE_TYPE_2D, format, 0,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            (mips ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
        {uint32_t(pixels.width), uint32_t(pixels.height), 1}, 1, 1,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, mips);
    auto staging =
        context->createStagingBuffer(bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    staging->copyDataToBuffer(bytes.data(), bytes.size());
    staging->upload();
    info.submitImmediate([&](VkCommandBuffer cmd) {
      ImageBarrier(*context, cmd, *image.texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {uint32_t(pixels.width), uint32_t(pixels.height), 1};
      context->vk().vkCmdCopyBufferToImage(
          cmd, staging->vkBuffer(), image.texture->vkImage(),
          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
      if (mips)
        image.texture->generateMips(cmd);  // Leaves every level shader-readable.
      else
        ImageBarrier(*context, cmd, *image.texture,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    });
    stats["textureLoads"]++;
    stats["textureMipLevels"] += image.texture->numMipLevels();
    stats["textureBytes"] += bytes.size();
    stats["textureReadMs"] += pixels.readMs;
    stats["textureConvertMs"] += pixels.convertMs;
    stats["textureUploadMs"] += Ms(start);
    return image;
  }
  void EnsureEnvironmentPass() {
    if (!environmentPass.initialized()) environmentPass.init(context, info.shaderDirectory);
  }
  // Decode, analyze and stage the images of visible domes; uploads are recorded per frame.
  void SyncEnvironments(const std::map<std::string, RenderLight>& lights,
                        const ImageProvider& provider) {
    std::map<std::string, TextureBinding> files;
    for (const auto& [id, light] : lights)
      if (light.type == RenderLight::Dome && light.visible && !light.texture.file.empty())
        files.emplace(light.texture.file, light.texture);
    std::erase_if(environments, [&](const auto& item) { return !files.contains(item.first); });
    for (const auto& [file, texture] : files) {
      if (environments.contains(file)) continue;
      if (!provider.decode) throw std::invalid_argument("Texture image provider is missing");
      EnsureEnvironmentPass();
      const auto start = Clock::now();
      environments[file] = environmentPass.create(provider.decode(texture, 0));
      stats["environmentLoads"]++;
      stats["environmentLoadMs"] += Ms(start);
    }
  }
  std::shared_ptr<EnvironmentPass::Environment> Environment(const RenderLight* dome) {
    EnsureEnvironmentPass();
    if (dome && !dome->texture.file.empty())
      if (auto it = environments.find(dome->texture.file); it != environments.end())
        return it->second;
    if (!whiteEnvironment) whiteEnvironment = environmentPass.create({});
    return whiteEnvironment;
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
  void Prefetch(const RenderScene& input, const ImageProvider& provider,
                const std::set<std::string>& used) {
    struct Target {
      std::string key;
      TextureBinding texture;
    };
    struct Request {
      Target target;
      int slot;
      size_t weight;
      std::vector<Target> otherTargets;
    };
    std::vector<Request> requests;
    std::set<std::string> pending;
    std::map<std::string, size_t> requestsByFile;
    auto start = Clock::now();
    for (const auto& key : used) {
      auto it = input.materials.find(key);
      if (it == input.materials.end()) continue;
      // A generated material's textures, or the default shader's slots.
      std::vector<std::pair<TextureBinding, int>> bindings;
      if (const auto* instance = Instance(it->second)) {
        for (const auto& texture : instance->textures)
          for (auto& [tile, binding] : GeneratedImages(texture))
            bindings.emplace_back(std::move(binding), 0);
      } else if (it->second.supported) {
        const auto material = ReferenceMaterial(it->second);
        for (int slot = 0; slot < 6; ++slot) bindings.emplace_back(material.textures[slot], slot);
      }
      for (const auto& [t, slot] : bindings) {
        auto k = Key(t, slot);
        if (!t.file.empty() && !textures.contains(k) && pending.insert(k).second) {
          if (provider.decodeByFile) {
            auto [request, inserted] =
                requestsByFile.try_emplace(t.file, requests.size());
            if (!inserted) {
              requests[request->second].otherTargets.push_back({std::move(k), t});
              continue;
            }
          }
          size_t weight = provider.estimate ? provider.estimate(t) : 4096;
          requests.push_back({{std::move(k), t}, slot, weight, {}});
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
        [&](size_t i) {
          return provider.decode(requests[i].target.texture, requests[i].slot);
        },
        [&](size_t i, DecodedImage&& pixels) {
          const auto& request = requests[i];
          textures[request.target.key] = Upload(request.target.texture, pixels);
          pixels.readMs = pixels.convertMs = 0;
          for (const auto& target : request.otherTargets)
            textures[target.key] = Upload(target.texture, pixels);
        });
    stats["textureDecodeWallMs"] += queue.decodeSpanMs;
    stats["texturePipelineWallMs"] += Ms(start);
    stats["texturePeakWorkingBytes"] =
        std::max(stats["texturePeakWorkingBytes"], double(queue.peakWorkingBytes));
  }
  struct GeometryRequest {
    std::shared_ptr<const RenderGeometry> source;
    std::array<std::string, 2> uvNames;
    std::vector<uint32_t> corners;
    std::vector<Group*> consumers;
    std::shared_ptr<Geometry> result;
  };
  using GeometryKey =
      std::tuple<const RenderGeometry*, std::array<std::string, 2>, uint64_t>;
  std::map<GeometryKey, std::weak_ptr<Geometry>> geometries;

  static GeometryKey CacheKey(const RenderGeometry* source,
                              const std::array<std::string, 2>& uvNames,
                              std::span<const uint32_t> corners) {
    uint64_t hash = 1469598103934665603ull;
    for (auto c : corners) hash = (hash ^ c) * 1099511628211ull;
    return {source, uvNames, hash};
  }
  void PreparePasses(VkFormat color) {
    if (!geometryPass) CreatePasses();
    if (displayPass && color == outputFormat) return;
    outputFormat = color;
    // The only pipeline that writes the host's color format.
    constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
    const auto displayVertex = context->createShaderModule(
        info.shaderDirectory + "/fullscreen.slang", VK_SHADER_STAGE_VERTEX_BIT, "vertexMain");
    const auto displayFragment = context->createShaderModule(
        info.shaderDirectory + "/display.slang", fragment, "fragmentMain");
    // Layout from reflection: the scene color and the encodeSRGB flag.
    displayPass = Pipeline::createGraphics(*context, {
        .vertexShader = displayVertex,
        .fragmentShader = displayFragment,
        .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
        .colorTextureFormats = {color},
        .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        .cullMode = VK_CULL_MODE_NONE,
        .depthTestEnabled = false,
        .depthWriteEnabled = false,
    }, "Display");
    displayPass->requirePushConstants<uint32_t>();
  }
  // Pipelines that render only into internal targets, independent of the host's
  // output format; created once.
  void CreatePasses() {
    deferred.initPipeline(*context, info.shaderDirectory, kDepthFormat, textureCapacity);
    geometryPass = deferred.pipeline();
    lighting.initPipeline(*context, info.shaderDirectory, kSceneColorFormat, kDepthFormat);
    lightingPass = lighting.pipeline();
    directLightingPass = lighting.directPipeline();
    transmissionLightingPass = lighting.transmissionPipeline();
    brdfLut = std::make_shared<BrdfLut>();
    brdfLut->init(*context, info.shaderDirectory);
    deferredShadow.initPipeline(*context, info.shaderDirectory, kDepthFormat, textureCapacity,
                                true);
    shadowPass = deferredShadow.pipeline();
    // The farthest transmissive surface of each pixel, from positions alone:
    // the shadow pass's stages and layout, keeping the smallest reversed depth.
    {
      const auto shader = info.shaderDirectory + "/shadowPass.slang";
      transmissiveDepthPass = Pipeline::createGraphics(*context, {
          .vertexShader = context->createShaderModule(shader, VK_SHADER_STAGE_VERTEX_BIT,
                                                      "vertexMain"),
          .fragmentShader = context->createShaderModule(shader, VK_SHADER_STAGE_FRAGMENT_BIT,
                                                        "fragmentMain"),
          .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
          .depthTextureFormat = kDepthFormat,
          .cullMode = VK_CULL_MODE_NONE,
          .depthTestEnabled = true,
          .depthWriteEnabled = true,
          .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
          .layoutFrom = shadowPass,
      }, "Transmissive back depth");
    }
    shadowNearestPass.init(context, info.shaderDirectory);
    ssao.initPipeline(*context, info.shaderDirectory);
    ssaoPass = ssao.pipeline();
    culling.initPipeline(*context, info.shaderDirectory);
    cullingPass = culling.pipeline();
    taa.initPipeline(*context, info.shaderDirectory, kSceneColorFormat);
    taaPass = taa.pipeline();
    constexpr auto vertex = VK_SHADER_STAGE_VERTEX_BIT;
    constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
    static_assert(std::is_standard_layout_v<LineVertex>);
    constexpr VkVertexInputBindingDescription lineBinding{0, sizeof(LineVertex),
                                                          VK_VERTEX_INPUT_RATE_VERTEX};
    constexpr VkVertexInputAttributeDescription lineAttributes[]{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(LineVertex, position)},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(LineVertex, color)},
    };

    const auto lines = info.shaderDirectory + "/lines.slang";
    const auto lineVertex = context->createShaderModule(lines, vertex, "vertexMain");
    const auto lineFragment =
        context->createShaderModule(lines, fragment, "fragmentMain");
    // Layout from reflection: Constants only.
    linePass = Pipeline::createGraphics(*context, {
        .vertexShader = lineVertex,
        .fragmentShader = lineFragment,
        .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
        .colorTextureFormats = {kSceneColorFormat},
        .depthTextureFormat = kDepthFormat,
        .primTopology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
        .cullMode = VK_CULL_MODE_NONE,
        .depthTestEnabled = true,
        .depthWriteEnabled = false,
        .depthCompareOp = kDepthCompareOp,
        .vertexInputInfo =
            {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
                .vertexBindingDescriptionCount = 1,
                .pVertexBindingDescriptions = &lineBinding,
                .vertexAttributeDescriptionCount = std::size(lineAttributes),
                .pVertexAttributeDescriptions = lineAttributes,
            },
    }, "Lines");
    linePass->requirePushConstants<Constants>();

    // The selection outline: a stencil mask of the visible selected pixels,
    // then a color ring around it (selection.slang).
    VkFormatProperties stencilProperties;
    context->instanceVk().vkGetPhysicalDeviceFormatProperties(
        context->physicalDevice().vkPhysicalDevice(), kSelectionStencilFormat,
        &stencilProperties);
    constexpr VkFormatFeatureFlags stencilFeatures =
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((stencilProperties.optimalTilingFeatures & stencilFeatures) != stencilFeatures)
      throw std::runtime_error(
          "Selection outline requires a sampled VK_FORMAT_S8_UINT stencil attachment");
    const auto selection = info.shaderDirectory + "/selection.slang";
    const auto selectionVertex = context->createShaderModule(
        info.shaderDirectory + "/fullscreen.slang", vertex, "vertexMain");
    const auto selectionMark = context->createShaderModule(selection, fragment, "markMain");
    const auto selectionOutline =
        context->createShaderModule(selection, fragment, "outlineMain");
    // Layouts from reflection. Mark: prim and instance ids, the selected
    // ids and their count. Outline: the stencil mask.
    selectionMarkPass = Pipeline::createGraphics(*context, {
        .vertexShader = selectionVertex,
        .fragmentShader = selectionMark,
        .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
        .stencilTextureFormat = kSelectionStencilFormat,
        .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        .cullMode = VK_CULL_MODE_NONE,
        .depthTestEnabled = false,
        .depthWriteEnabled = false,
        .stencilTestEnabled = true,
        .stencilOp = {.failOp = VK_STENCIL_OP_KEEP,
                      .passOp = VK_STENCIL_OP_REPLACE,
                      .depthFailOp = VK_STENCIL_OP_KEEP,
                      .compareOp = VK_COMPARE_OP_ALWAYS,
                      .compareMask = 1,
                      .writeMask = 1,
                      .reference = 1},
    }, "Selection mark");
    selectionMarkPass->requirePushConstants<uint32_t>();
    selectionOutlinePass = Pipeline::createGraphics(*context, {
        .vertexShader = selectionVertex,
        .fragmentShader = selectionOutline,
        .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
        .colorTextureFormats = {kSceneColorFormat},
        .stencilTextureFormat = kSelectionStencilFormat,
        .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        .cullMode = VK_CULL_MODE_NONE,
        .depthTestEnabled = false,
        .depthWriteEnabled = false,
        // Only unmarked pixels can be outline.
        .stencilTestEnabled = true,
        .stencilOp = {.failOp = VK_STENCIL_OP_KEEP,
                      .passOp = VK_STENCIL_OP_KEEP,
                      .depthFailOp = VK_STENCIL_OP_KEEP,
                      .compareOp = VK_COMPARE_OP_EQUAL,
                      .compareMask = 1,
                      .writeMask = 0,
                      .reference = 0},
    }, "Selection outline");
  }
  // Every geometry part fits one batch. Skinning binds a batch's whole vertex
  // buffer (both streams and their alignment gap) and the shaders bind the
  // index buffer, so each is limited by the storage descriptor range.
  detail::GeometryLimits PartLimits() const {
    const auto& limits = context->physicalDevice().properties().properties.limits;
    const size_t range = limits.maxStorageBufferRange;
    const size_t vertexBytes = kSurfacePositionBytes + sizeof(SurfaceAttributes);
    const size_t gap = std::max<size_t>(StorageAlignment(), 16);
    return {std::min<size_t>((range > gap ? range - gap : 0) / vertexBytes, UINT32_MAX),
            std::min<size_t>(range / sizeof(uint32_t), UINT32_MAX)};
  }
  size_t StorageAlignment() const {
    return context->physicalDevice().properties().properties.limits
        .minStorageBufferOffsetAlignment;
  }
  void BuildBindlessBatches(const std::vector<std::shared_ptr<Group>>& nextGroups) {
    auto planStart = Clock::now();
    auto next = std::make_shared<BindlessBatches>();
    const auto& limits = context->physicalDevice().properties().properties.limits;
    const auto partLimits = PartLimits();
    const detail::BatchLimits batchLimits{
        partLimits.vertices, partLimits.indices,
        std::min({size_t(limits.maxDrawIndirectCount),
                  size_t(limits.maxComputeWorkGroupCount[0]) * 256,
                  limits.maxStorageBufferRange / sizeof(SurfaceDrawCommand)}),
        textureCapacity, limits.maxStorageBufferRange};
    std::vector<detail::BatchSource> sources;
    sources.reserve(nextGroups.size());
    for (const auto& group : nextGroups) {
      auto& source = sources.emplace_back();
      const Geometry& geometry = *group->geometry;
      source.positions = geometry.positions;
      source.attributes = geometry.attributes;
      source.indices = geometry.indices;
      source.parts = geometry.parts;
      source.ids = {group->primId, group->instanceId};
      source.material = &group->record;
    }
    double vertexCount = 0, indexCount = 0;
    detail::PlanSurfaceBatches(
        sources, batchLimits,
        [&](detail::SurfaceBatchPlan& plan) {
          stats["batchPlanMs"] += Ms(planStart);
          const auto fillStart = Clock::now();
          auto data = detail::FillSurfaceBatch(sources, plan, workers, StorageAlignment());
          stats["batchFillMs"] += Ms(fillStart);
          vertexCount += plan.vertexCount;
          indexCount += plan.indexCount;
          constexpr auto storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
          BindlessBatch batch;
          for (auto [group, texture] : plan.textures)
            batch.textures.push_back(nextGroups[group]->recordImages[texture]);
          if (batch.textures.empty()) batch.textures.push_back(defaultImage);
          batch.commands = std::move(plan.commands);
          batch.binKeys = std::move(plan.binKeys);
          batch.binFirst = std::move(plan.binFirst);
          batch.binMasked = std::move(plan.binMasked);
          batch.binTransmissive = std::move(plan.binTransmissive);
          batch.groups = std::move(plan.groups);
          batch.ranges = std::move(plan.ranges);
          batch.layout = data.layout;
          batch.buffers = {
              UploadBuffer(data.vertices.get(), data.layout.bytes, storage),
              UploadBuffer(data.indices.get(),
                           std::max<size_t>(plan.indexCount, 1) * sizeof(uint32_t),
                           storage | VK_BUFFER_USAGE_INDEX_BUFFER_BIT),
              UploadBuffer(batch.commands.data(),
                           batch.commands.size() * sizeof(SurfaceDrawCommand), storage),
              UploadBuffer(plan.materials.data(), plan.materials.size(), storage),
          };
          batch.pickingIds = UploadBuffer(plan.ids.data(),
                                          plan.ids.size() * sizeof(glm::ivec2), storage);
          if (std::any_of(batch.groups.begin(), batch.groups.end(),
                          [&](size_t group) { return nextGroups[group]->skin != nullptr; })) {
            skinning.ensure(*context, info.shaderDirectory);
            batch.skinVertices =
                skinning.makeSet(SkinningPass::VERTEX_SET, batch.buffers[0]);
          }
          next->push_back(std::move(batch));
          planStart = Clock::now();
        });
    // Small updates are recorded into the next frame instead of blocking here.
    if (pendingBytes > info.deferredCopyBytes) FlushCopies();
    stats["stagingPages"] = stagingPool->created;
    stats["bindlessBatches"] = next->size();
    stats["batchVertices"] = vertexCount;
    stats["batchIndices"] = indexCount;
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
    auto& pass = *descriptors->pass;
    descriptors->samplers = pass.allocateDescriptorSet(pass.setOf("BindlessSampler"));
    {
      descriptors->samplerTable = samplerTable;
      std::vector<VkDescriptorImageInfo> table;
      for (const auto& sampler : samplerTable) table.push_back({sampler->vkSampler()});
      const std::array writes{pass.descriptorWrite(descriptors->samplers, "BindlessSampler",
                                                   std::span<const VkDescriptorImageInfo>(table))};
      pass.updateDescriptorSets(writes);
    }
    descriptors->transforms = context->createPersistentBuffer(
        sizeof(ExampleTransforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    descriptors->viewTransforms = pass.allocateDescriptorSet(pass.setOf("MVP"));
    pass.updateBufferDescriptor(descriptors->viewTransforms, "MVP", *descriptors->transforms);
    descriptors->frustum = context->createPersistentBuffer(
        sizeof(CullingComputePass::ViewBuffer), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    descriptors->cullingFrustum =
        cullingPass->allocateDescriptorSet(CullingComputePass::CAMERA_FRUSTUM_SET);
    cullingPass->updateBufferDescriptor(
        descriptors->cullingFrustum,
        CullingComputePass::setParameters[CullingComputePass::CAMERA_FRUSTUM_SET],
        *descriptors->frustum);
    constexpr auto storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    constexpr auto indirect = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    descriptors->draws.reserve(batches->size());
    for (const auto& batch : *batches) {
      auto& draw = descriptors->draws.emplace_back();
      auto& sets = draw.sets;
      sets[0] = descriptors->viewTransforms;
      sets[1] = pass.allocateDescriptorSet(pass.setOf("BindlessImage2D"));
      sets[2] = descriptors->samplers;
      sets[3] = pass.allocateDescriptorSet(pass.setOf("bindlessBuffers"));
      std::vector<VkDescriptorImageInfo> images;
      for (const auto& image : batch.textures)
        images.push_back({VK_NULL_HANDLE, image.texture->vkImageView(),
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
      images.resize(textureCapacity, images.front());
      // Positions, indices, draws, materials, attributes (common.slang).
      std::array<VkDescriptorBufferInfo, 5> buffers;
      for (size_t i = 0; i < batch.buffers.size(); ++i)
        buffers[i] = {batch.buffers[i]->vkBuffer(), 0, batch.buffers[i]->size()};
      const auto& layout = batch.layout;
      buffers[0].range = std::max<size_t>(layout.PositionsBytes(), 16);
      buffers[4] = {batch.buffers[0]->vkBuffer(), layout.attributesOffset,
                    std::max<size_t>(layout.AttributesBytes(), 16)};
      const VkDescriptorBufferInfo ids{batch.pickingIds->vkBuffer(), 0,
                                       batch.pickingIds->size()};
      draw.transforms = context->createPersistentBuffer(
          batch.commands.size() * sizeof(DrawTransform), storage, "draw transforms");
      const VkDescriptorBufferInfo transforms{draw.transforms->vkBuffer(), 0,
                                              draw.transforms->size()};
      // The writes point into buffers, ids and transforms. They are applied
      // before buffers[2] is switched to the culled commands below, so the
      // culled set's writes pick up the new buffer.
      const auto storageWrites = [&](VkDescriptorSet set) {
        return std::array{
            pass.descriptorWrite(set, "bindlessBuffers", buffers),
            pass.descriptorWrite(set, "pickingIds", std::span(&ids, 1)),
            pass.descriptorWrite(set, "drawTransforms", std::span(&transforms, 1))};
      };
      const auto [bufferWrite, pickingWrite, transformWrite] = storageWrites(sets[3]);
      const std::array writes{
          pass.descriptorWrite(sets[1], "BindlessImage2D", images),
          bufferWrite, pickingWrite, transformWrite};
      pass.updateDescriptorSets(writes);

      const size_t commandBytes = batch.commands.size() * sizeof(SurfaceDrawCommand);
      draw.commands = context->createPersistentBuffer(commandBytes, storage | indirect);
      draw.bounds = context->createPersistentBuffer(
          batch.commands.size() * sizeof(Bounds), storage);
      draw.culled = context->createBuffer(commandBytes, storage | indirect,
                                          VMA_MEMORY_USAGE_GPU_ONLY);
      // Per bin: the visible count, then the first slot (CullingComputePass).
      draw.drawCount = context->createBuffer(
          2 * sizeof(uint32_t) * batch.binKeys.size(), storage | indirect | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
          VMA_MEMORY_USAGE_GPU_ONLY);
      std::array cullingBuffers{draw.bounds, draw.commands, draw.culled, draw.drawCount};
      for (uint32_t i = 0; i < cullingBuffers.size(); ++i) {
        draw.cullingSets[i] = cullingPass->allocateDescriptorSet(i);
        cullingPass->updateBufferDescriptor(draw.cullingSets[i],
                                            CullingComputePass::setParameters[i],
                                            *cullingBuffers[i]);
      }
      draw.cullingSets[CullingComputePass::CAMERA_FRUSTUM_SET] =
          descriptors->cullingFrustum;

      draw.culledStorageSet = pass.allocateDescriptorSet(pass.setOf("bindlessBuffers"));
      buffers[2] = {draw.culled->vkBuffer(), 0, draw.culled->size()};
      pass.updateDescriptorSets(storageWrites(draw.culledStorageSet));
    }
    return frame.bindless = descriptors;
  }
  // Recreates the TAA history for a new extent; a new history has no valid content.
  void EnsureTaaHistory(VkExtent2D extent) {
    if (taaHistory && taaHistory->extent.width == extent.width &&
        taaHistory->extent.height == extent.height)
      return;
    auto history = std::make_shared<TaaHistory>();
    history->extent = extent;
    for (auto& image : history->color)
      image = context->createTexture(
          VK_IMAGE_TYPE_2D, kSceneColorFormat, 0,
          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
          {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    taaHistory = history;
    taaCurrent = 0;
    taaValid = false;
    taaStillFrames = 0;
  }
  std::shared_ptr<TargetSet> Targets(
      const FrameRequest& request, FrameSlot& slot, uint32_t shadowFaces,
      const std::shared_ptr<EnvironmentPass::Environment>& environment) {
    const uint32_t shadowLayers = std::max(1u, shadowFaces);
    // Bound memory per frame slot, including the six faces of point lights.
    const uint32_t shadowSize = shadowFaces == 0 ? 1 : shadowLayers == 1 ? 4096
                                : shadowLayers <= 12 ? 2048
                                : shadowLayers <= 48 ? 1024 : 512;
    std::array<VkImage, 4> images;
    for (int i = 0; i < 4; ++i) images[i] = request.outputs[i].image;
    auto extent = request.outputs[0].extent;
    // Only the display pipeline is recreated (for a new output format); its
    // descriptor set belongs to the target set.
    if (slot.targets && slot.targets->passes[8] == displayPass &&
        slot.targets->outputs == images && slot.targets->extent.width == extent.width &&
        slot.targets->extent.height == extent.height &&
        slot.targets->shadow->numLayers() == shadowLayers &&
        slot.targets->shadow->vkExtents().width == shadowSize &&
        slot.targets->environment == environment &&
        (!request.enableTAA || slot.targets->history == taaHistory))
      return slot.targets;
    auto t = std::make_shared<TargetSet>();
    t->context = context;
    t->sampler = nearest;
    t->comparison = comparison;
    t->passes = {geometryPass, lightingPass, shadowPass,   ssaoPass,
                 cullingPass,  linePass,     selectionMarkPass, directLightingPass,
                 displayPass,  taaPass,      selectionOutlinePass};
    t->outputs = images;
    t->extent = extent;
    for (int i = 0; i < 6; ++i)
      t->gbuffer[i] = context->createTexture(
          VK_IMAGE_TYPE_2D,
          i == 4   ? VK_FORMAT_R32G32B32A32_UINT  // gbuffer_pack.slang
          : i == 5 ? VK_FORMAT_R32G32_SFLOAT
                   : VK_FORMAT_R16G16B16A16_SFLOAT,
          0, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
          {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    for (auto* target : {&t->ao, &t->indirect})
      *target = context->createTexture(
          VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, 0,
          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
              VK_IMAGE_USAGE_TRANSFER_DST_BIT,
          {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    t->radiance = context->createTexture(
        VK_IMAGE_TYPE_2D, LightingPass::radianceFormat, 0,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    t->radianceView = {t->radiance->vkImageView()};
    t->sceneColor = context->createTexture(
        VK_IMAGE_TYPE_2D, kSceneColorFormat, 0,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    // The mip chain blurs what rough transmissive surfaces refract.
    t->opaqueColor = context->createTexture(
        VK_IMAGE_TYPE_2D, kSceneColorFormat, 0,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true,
        VK_SAMPLE_COUNT_1_BIT, "Opaque color");
    // Attachment usage only for the depth read-only layout.
    t->opaqueDepth = context->createTexture(
        VK_IMAGE_TYPE_2D, kDepthFormat, 0,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
        VK_SAMPLE_COUNT_1_BIT, "Opaque depth");
    t->transmissiveBackDepth = context->createTexture(
        VK_IMAGE_TYPE_2D, kDepthFormat, 0,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
        VK_SAMPLE_COUNT_1_BIT, "Transmissive back depth");
    t->sceneColorView = {t->sceneColor->vkImageView()};
    t->selectionStencil = context->createTexture(
        VK_IMAGE_TYPE_2D, kSelectionStencilFormat, 0,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    t->cameraDepth = context->createTexture(
        VK_IMAGE_TYPE_2D, kDepthFormat, 0,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    t->shadow = std::make_shared<whzcore::Texture>(
        *context, VK_IMAGE_TYPE_2D, kDepthFormat, 0,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VkExtent3D{shadowSize, shadowSize, 1}, 1, shadowLayers,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT, "Shadow maps", true);
    t->shadowNearest = shadowNearestPass.create(t->shadow);
    for (size_t i = 0; i < t->gbuffer.size(); ++i)
      t->geometryViews[i] = t->gbuffer[i]->vkImageView();
    t->geometryViews[6] = request.outputs[2].view;
    t->geometryViews[7] = request.outputs[3].view;
    t->outputColorView = {request.outputs[0].view};
    t->outputDepthView = request.outputs[1].view;
    t->lightingSet = lightingPass->allocateDescriptorSet();
    t->environment = environment;
    t->brdfLut = brdfLut;
    constexpr auto readOnly = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr auto depthReadOnly = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    {
      // Every lighting.slang texture; the composite and direct pipelines share
      // this set's layout.
      const VkSampler linearClamp =
          samplerTable[SamplerIndex(SamplerAddress::Clamp, SamplerAddress::Clamp)]->vkSampler();
      const std::array<std::pair<const char*, VkDescriptorImageInfo>, 18> images{{
          {"gBufferNormals", {nearest->vkSampler(), t->gbuffer[1]->vkImageView(), readOnly}},
          {"gBufferMaterial", {nearest->vkSampler(), t->gbuffer[3]->vkImageView(), readOnly}},
          {"gBufferBaseColor", {nearest->vkSampler(), t->gbuffer[0]->vkImageView(), readOnly}},
          {"gBufferDepth", {nearest->vkSampler(), t->cameraDepth->vkImageView(), depthReadOnly}},
          {"gBufferLayers", {nearest->vkSampler(), t->gbuffer[4]->vkImageView(), readOnly}},
          {"ambientOcclusion", {nearest->vkSampler(), t->ao->vkImageView(), readOnly}},
          {"shadowMap", {comparison->vkSampler(), t->shadow->vkImageView(), depthReadOnly}},
          {"gBufferEmission", {nearest->vkSampler(), t->gbuffer[2]->vkImageView(), readOnly}},
          {"domeBackground",
           {environmentPass.cubeSampler(), environment->background->vkImageView(), readOnly}},
          {"indirectDiffuse", {nearest->vkSampler(), t->indirect->vkImageView(), readOnly}},
          {"directRadiance", {nearest->vkSampler(), t->radiance->vkImageView(), readOnly}},
          {"worldProbe",
           {environmentPass.cubeSampler(), environment->probe->vkImageView(), readOnly}},
          // The shadow maps again, without depth comparison, for the PCSS blocker search.
          {"shadowDepth", {nearest->vkSampler(), t->shadow->vkImageView(), depthReadOnly}},
          {"brdfLut", {brdfLut->sampler(), brdfLut->texture()->vkImageView(), readOnly}},
          {"shadowNearest",
           {shadowNearestPass.sampler().vkSampler(), t->shadowNearest->sampledView,
            VK_IMAGE_LAYOUT_GENERAL}},
          {"opaqueColor", {linearClamp, t->opaqueColor->vkImageView(), readOnly}},
          {"opaqueDepth", {nearest->vkSampler(), t->opaqueDepth->vkImageView(), depthReadOnly}},
          {"transmissiveBackDepth",
           {nearest->vkSampler(), t->transmissiveBackDepth->vkImageView(), depthReadOnly}},
      }};
      std::array<VkWriteDescriptorSet, images.size() + 1> writes;
      for (size_t i = 0; i < images.size(); ++i)
        writes[i] = lightingPass->descriptorWrite(t->lightingSet, images[i].first,
                                                  std::span(&images[i].second, 1));
      const VkDescriptorBufferInfo frameData{slot.uniform->vkBuffer(), 0,
                                             slot.uniform->size()};
      writes.back() = lightingPass->descriptorWrite(t->lightingSet, "frame",
                                                    std::span(&frameData, 1));
      lightingPass->updateDescriptorSets(writes);
    }
    t->ssaoSet = ssaoPass->allocateDescriptorSet();
    ssaoPass->updateImageDescriptor(t->ssaoSet, "gBufferDepth", *t->cameraDepth,
                                    nearest->vkSampler(), depthReadOnly);
    ssaoPass->updateImageDescriptor(t->ssaoSet, "gBufferNormals", *t->gbuffer[1],
                                    nearest->vkSampler());
    ssaoPass->updateImageDescriptor(t->ssaoSet, "outputHorizon", *t->ao, VK_NULL_HANDLE,
                                    VK_IMAGE_LAYOUT_GENERAL);
    ssaoPass->updateBufferDescriptor(t->ssaoSet, "frame", *slot.uniform);
    ssaoPass->updateImageDescriptor(t->ssaoSet, "directRadiance", *t->radiance,
                                    nearest->vkSampler());
    ssaoPass->updateImageDescriptor(t->ssaoSet, "outputIndirect", *t->indirect,
                                    VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
    t->selectionMarkSet = selectionMarkPass->allocateDescriptorSet();
    // The prim and instance id outputs.
    const std::array<VkDescriptorImageInfo, 2> selectionImages{{
        {VK_NULL_HANDLE, request.outputs[2].view, readOnly},
        {VK_NULL_HANDLE, request.outputs[3].view, readOnly},
    }};
    const std::array selectionWrites{
        selectionMarkPass->descriptorWrite(t->selectionMarkSet, "primIds",
                                           std::span(&selectionImages[0], 1)),
        selectionMarkPass->descriptorWrite(t->selectionMarkSet, "instanceIds",
                                           std::span(&selectionImages[1], 1))};
    selectionMarkPass->updateDescriptorSets(selectionWrites);
    // Sampled while also bound, read-only, for the outline pass's stencil test.
    t->selectionOutlineSet = selectionOutlinePass->allocateDescriptorSet();
    selectionOutlinePass->updateImageDescriptor(t->selectionOutlineSet, "stencil",
                                                *t->selectionStencil, VK_NULL_HANDLE,
                                                depthReadOnly);
    t->displaySet = displayPass->allocateDescriptorSet();
    displayPass->updateImageDescriptor(t->displaySet, "sceneColor", *t->sceneColor,
                                       VK_NULL_HANDLE);
    if (request.enableTAA && taaHistory) {
      t->history = taaHistory;
      for (uint32_t i = 0; i < 2; ++i) {
        t->taaSets[i] = taaPass->allocateDescriptorSet();
        const std::array<std::pair<std::string_view, VkDescriptorImageInfo>, 4> taaImages{{
            {"sceneColor", {nearest->vkSampler(), t->sceneColor->vkImageView(), readOnly}},
            {"velocity", {nearest->vkSampler(), t->gbuffer[5]->vkImageView(), readOnly}},
            {"depth", {nearest->vkSampler(), t->cameraDepth->vkImageView(), depthReadOnly}},
            {"history",
             {taa.historySampler()->vkSampler(), taaHistory->color[i ^ 1]->vkImageView(),
              readOnly}},
        }};
        std::array<VkWriteDescriptorSet, taaImages.size()> taaWrites;
        for (size_t b = 0; b < taaImages.size(); ++b) {
          const auto& [name, image] = taaImages[b];
          taaWrites[b] = taaPass->descriptorWrite(t->taaSets[i], name, std::span(&image, 1));
        }
        taaPass->updateDescriptorSets(taaWrites);
        t->displayTaaSets[i] = displayPass->allocateDescriptorSet();
        displayPass->updateImageDescriptor(t->displayTaaSets[i], "sceneColor",
                                           *taaHistory->color[i], VK_NULL_HANDLE);
      }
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
  if (r.info.watchShaderSources && r.materialShaders &&
      start - r.shaderSourcesChecked >= std::chrono::milliseconds(500)) {
    r.shaderSourcesChecked = start;
    std::map<std::string, std::string> files;  // Sorted: directory order is unspecified
    std::error_code error;
    for (const auto& entry :
         std::filesystem::directory_iterator(r.info.shaderDirectory, error))
      if (entry.path().extension() == ".slang")
        files[entry.path().filename().string()] =
            std::to_string(entry.last_write_time(error).time_since_epoch().count()) + ":" +
            std::to_string(entry.file_size(error));
    std::string stamp;
    for (const auto& [name, state] : files) stamp += name + ":" + state + ";";
    // Reload compares the sources' contents, so a touched but unchanged file
    // recompiles nothing.
    if (stamp != r.shaderSourcesStamp) {
      r.shaderSourcesStamp = std::move(stamp);
      r.materialShaders->Reload();
    }
  }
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
      resource->vertices = r.context->createPersistentBuffer(
          vertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
      resource->vertices->copyDataToBuffer(vertices.data(), vertexBytes);
      resource->vertices->upload();
      r.curves[key] = resource;
      r.stats["curveVertexUploads"]++;
    }
    r.scene.curves = input.curves;
    r.scene.sceneVersion = input.sceneVersion;
  }
  const bool surfacesUnchanged = r.meshVersion == input.meshVersion &&
                                 r.materialVersion == input.materialVersion &&
                                 r.subsetVersion == input.subsetVersion;
  if (surfacesUnchanged && r.transformVersion != input.transformVersion)
    r.UpdateTransforms(input);
  if (surfacesUnchanged && r.poseVersion != input.poseVersion) r.UpdatePoses(input);
  if (surfacesUnchanged && r.lightVersion == input.lightingVersion) return;
  if (r.lightVersion != input.lightingVersion) {
    r.SyncEnvironments(input.lights, images);
    r.scene.lights = input.lights;
    r.stats["lightingUploads"]++;
    r.lightVersion = input.lightingVersion;
  }
  if (surfacesUnchanged) return;
  const auto used = Impl::UsedMaterials(input);
  r.GenerateMaterials(input, used);
  r.Prefetch(input, images, used);
  // Index subsets by their mesh path once, instead of scanning all subsets per mesh.
  std::map<std::string_view, std::vector<std::pair<const std::string*, const RenderSubset*>>>
      subsetsBySource;
  for (const auto& [path, subset] : input.subsets)
    subsetsBySource[std::string_view(path).substr(0, path.rfind('/'))].emplace_back(&path,
                                                                                &subset);
  std::map<Impl::GeometryKey, Impl::GeometryRequest> misses;
  std::map<std::string, Impl::MeshEntry> updates;
  std::vector<std::shared_ptr<Group>> groups;
  // New skinned groups; their geometry records each vertex's rest point.
  std::vector<std::pair<Group*, const RenderMesh*>> newSkins;
  size_t changedGroups = 0, missingCorners = 0;
  for (const auto& [key, mesh] : input.meshes) {
    const Impl::MeshEntry empty;
    const auto cachedMesh = r.meshes.find(key);
    const auto& old = cachedMesh == r.meshes.end() ? empty : cachedMesh->second;
    std::map<std::string, uint64_t> dependencies;
    const auto source = mesh.source.empty() ? key : mesh.source;
    if (auto found = subsetsBySource.find(source); found != subsetsBySource.end())
      for (const auto& [path, subset] : found->second)
        if (subset->faces && !subset->material.empty())
          dependencies[*path] = subset->revision;
    bool rebuild = old.geometry != mesh.geometry || old.dependencies != dependencies ||
                   old.material != mesh.material;
    if (cachedMesh != r.meshes.end() && !rebuild && old.revision == mesh.revision &&
        r.materialVersion == input.materialVersion) {
      // Transform-only edits keep the revision; refresh the reused groups.
      for (const auto& group : old.groups) group->transform = mesh.transform;
      groups.insert(groups.end(), old.groups.begin(), old.groups.end());
      continue;
    }
    std::map<std::string, std::vector<uint32_t>> corners;
    if (mesh.geometry && dependencies.empty() && !mesh.geometry->indices.empty()) {
      auto& all = corners[mesh.material];
      all.resize(mesh.geometry->indices.size());
      std::iota(all.begin(), all.end(), 0u);
    } else if (mesh.geometry) {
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
          (*cached)->transform = mesh.transform;
          next.push_back(*cached);
          continue;
        }
      }
      auto group = std::make_shared<Group>();
      group->object = key;
      group->material = materialKey;
      group->materialRevision = material.revision;
      group->materialSupported = material.supported;
      const material::MaterialInstance* instance =
          materialKey.empty() ? nullptr : [&]() -> const material::MaterialInstance* {
        const auto it = input.materials.find(materialKey);
        return it == input.materials.end() ? nullptr : r.Instance(it->second);
      }();
      std::array uvNames{material.textures[0].uvName, material.textures[1].uvName};
      if (instance) uvNames = {Impl::Texcoord0(*instance, mesh.geometry.get()), ""};
      if (mesh.skin && mesh.geometry) newSkins.emplace_back(group.get(), &mesh);
      auto geometryKey = Impl::CacheKey(mesh.geometry.get(), uvNames, list);
      if (auto hit = r.geometries.find(geometryKey); hit != r.geometries.end())
        group->geometry = hit->second.lock();
      if (!group->geometry) {
        auto [it, inserted] = misses.try_emplace(std::move(geometryKey));
        auto& request = it->second;
        if (inserted) {
          missingCorners += list.size();
          request.source = mesh.geometry;
          request.uvNames = std::move(uvNames);
          request.corners = std::move(list);
        }
        request.consumers.push_back(group.get());
      }
      group->transform = mesh.transform;
      group->selected = mesh.selected;
      group->visible = mesh.visible;
      group->primId = mesh.primId;
      group->instanceId = mesh.instanceId;
      if (instance) {
        group->record = r.GeneratedRecord(material, *instance, mesh.displayColor,
                                          group->recordImages, images);
        next.push_back(group);
        ++changedGroups;
        continue;
      }
      // Without a usable material, UsdPreviewSurface's fallbacks apply
      // (SurfaceMaterial's defaults) with displayColor as the diffuse color.
      for (int s = 0; s < 6; ++s)
        if (const auto& texture = material.textures[s]; !texture.file.empty())
          group->textures[s] = r.Texture(texture, s, images);
      constexpr std::array<int, 4> slots{0, 1, 3, 4};  // DefaultMaterialParams order
      std::array<VkImageView, 4> views{};
      std::array<uint32_t, 4> samplers{};
      for (size_t i = 0; i < slots.size(); ++i) {
        const auto& binding = material.textures[slots[i]];
        samplers[i] = SamplerIndex(AddressMode(binding.wrapS), AddressMode(binding.wrapT));
        if (const auto& image = group->textures[slots[i]]; image.texture) {
          views[i] = image.texture->vkImageView();
          group->recordImages.push_back(image);
        }
      }
      group->record = detail::DefaultMaterialRecord(
          material.supported ? material.diffuse : mesh.displayColor, material.metallic,
          material.roughness, views, samplers);
      next.push_back(group);
      ++changedGroups;
    }
    groups.insert(groups.end(), next.begin(), next.end());
    updates.emplace(key, Impl::MeshEntry{mesh.geometry, mesh.material, mesh.revision,
                                         std::move(dependencies), std::move(next)});
  }
  if (!misses.empty()) {
    const auto prepareStart = Clock::now();
    std::vector<Impl::GeometryRequest*> jobs;
    jobs.reserve(misses.size());
    for (auto& [key, request] : misses) jobs.push_back(&request);
    const auto partLimits = r.PartLimits();
    r.workers.Run(jobs.size(), missingCorners, [&](size_t i) {
      auto& job = *jobs[i];
      job.result = detail::BuildGeometry(job.source, job.uvNames, job.corners, partLimits);
      std::vector<uint32_t>().swap(job.corners);
    });
    r.stats["geometryPrepareMs"] += Ms(prepareStart);
    for (auto& [key, request] : misses)
      for (auto* group : request.consumers) group->geometry = request.result;
  }
  for (auto& [group, mesh] : newSkins)
    if (group->geometry) r.CreateSkin(*group, *mesh);
  for (const auto& group : groups)
    if (group->skin) Impl::PoseGroup(*group, input.meshes.at(group->object));
  std::stable_sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) {
    return a->material < b->material;
  });
  if (!r.batches || groups != r.groups) {
    if (!groups.empty() && !r.defaultImage.texture)
      r.defaultImage = r.Texture({}, 0, images);
    // Earlier deferred copies belong to published batches; discard only this build's.
    const size_t copiesBefore = r.pendingCopies.size();
    const size_t bytesBefore = r.pendingBytes;
    const auto flushesBefore = r.stats["bufferCopyFlushes"];
    try {
      if (!r.PatchBindlessBatches(groups)) r.BuildBindlessBatches(groups);
    } catch (...) {
      const bool flushed = r.stats["bufferCopyFlushes"] != flushesBefore;
      r.pendingCopies.resize(flushed ? 0 : copiesBefore);
      r.pendingBytes = flushed ? 0 : bytesBefore;
      r.stagingPage.reset();
      throw;
    }
  }
  r.groups = std::move(groups);
  if (r.materialShaders) {
    std::set<uint64_t> live;
    for (const auto& group : r.groups)
      if (group->record.shaderKey) live.insert(group->record.shaderKey);
    r.materialShaders->Retain(live);
  }
  std::erase_if(r.meshes, [&](const auto& item) {
    return !input.meshes.contains(item.first) || updates.contains(item.first);
  });
  r.meshes.merge(updates);
  std::erase_if(r.geometries, [](const auto& item) { return item.second.expired(); });
  for (const auto& [key, request] : misses) r.geometries[key] = request.result;
  r.stats["surfaceVertexUploads"] += misses.size();
  r.stats["surfaceParameterUploads"] += changedGroups;
  r.stats["bindingUpdates"] += changedGroups;
  r.scene = input;
  r.meshVersion = input.meshVersion;
  r.materialVersion = input.materialVersion;
  r.subsetVersion = input.subsetVersion;
  r.transformVersion = input.transformVersion;
  r.poseVersion = input.poseVersion;
  ++r.drawDataGeneration;
  ++r.skinGeneration;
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
  if (request.outputs[1].format != kDepthFormat)
    throw std::invalid_argument(
        "Engine frame depth output requires VK_FORMAT_D32_SFLOAT");
  r.PreparePasses(request.outputs[0].format);
  // Material shaders compiled since the last frame draw from this one on.
  if (r.materialShaders) r.materialShaders->Collect();
  if (!std::isfinite(request.lightDistanceScale) || request.lightDistanceScale <= 0)
    throw std::invalid_argument("Light distance scale must be finite and positive");
  if (!std::isfinite(request.ssaoDistance) || request.ssaoDistance <= 0)
    throw std::invalid_argument("SSAO distance must be finite and positive");
  const auto cameraTransform = glm::inverse(request.view);
  FrameData data;
  data.view = request.view;
  data.camera = cameraTransform[3];
  const RenderLight* dome = nullptr;
  const uint32_t shadowFaces = PrepareLights(
      data, r.scene, request, r.groups, cameraTransform,
      [&](const RenderLight& light) -> const EnvironmentPass::Lighting& {
        return r.Environment(&light)->lighting;
      },
      dome);
  // Camera-relative and inverted in double: un-projecting through the full view
  // matrix subtracts nearly equal world positions and quantizes the view rays.
  const glm::dmat4 viewRotationProjection =
      glm::dmat4(request.projection) * glm::dmat4(glm::dmat3(glm::dmat4(request.view)));
  data.inverseViewRotationProjection = glm::mat4(glm::inverse(viewRotationProjection));
  data.viewRotationProjection = glm::mat4(viewRotationProjection);
  if (dome) {
    data.dome.rotation = glm::mat4(glm::inverse(DomeRotation(*dome)));
    data.dome.scaleMips = glm::vec4(LightScale(*dome), EnvironmentPass::probeMips);
    data.dome.flags.x = request.showDomeBackground;
  }
  // Every frame binds a dome image; without a dome it is the white fallback.
  const auto environment = r.Environment(dome);
  if (dome)
    for (size_t k = 0; k < data.dome.irradiance.size(); ++k)
      data.dome.irradiance[k] = glm::vec4(environment->lighting.irradiance[k], 0);
  std::vector<std::shared_ptr<whzcore::Buffer>> environmentUploads;
  r.environmentPass.record(cmd, *environment, environmentUploads);
  if (!r.brdfLutRecorded) {
    r.brdfLut->record(cmd);
    r.brdfLutRecorded = true;
  }
  std::vector<std::shared_ptr<const void>> deferredStaging;
  r.RecordDeferredCopies(cmd, deferredStaging);
  r.RecordSkinning(cmd, f);
  if (request.enableTAA) r.EnsureTaaHistory(extent);
  auto targets = r.Targets(request, f, shadowFaces, environment);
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
      uint64_t times[queryCount]{};
      auto result = v.vkGetQueryPoolResults(r.context->device(), f.queries->pool, 0, queryCount,
                                            sizeof(times), times, sizeof(uint64_t),
                                            VK_QUERY_RESULT_64_BIT);
      if (result == VK_SUCCESS) {
        // Timestamp pairs in query order.
        const char* names[] = {"cullingGpuMs", "shadowGpuMs",   "geometryGpuMs",
                               "ssaoGpuMs",    "lightingGpuMs", "curvesGpuMs",
                               "directLightingGpuMs", "displayGpuMs", "taaGpuMs"};
        uint64_t mask =
            f.queries->bits == 64 ? ~uint64_t(0) : (uint64_t(1) << f.queries->bits) - 1;
        for (uint32_t i = 0; i < queryCount / 2; ++i)
          r.stats[names[i]] =
              double((times[i * 2 + 1] - times[i * 2]) & mask) *
              r.context->physicalDevice().properties().properties.limits.timestampPeriod /
              1e6;
      }
    }
    v.vkCmdResetQueryPool(cmd, f.queries->pool, 0, queryCount);
    f.queries->used = true;
  }
  auto stamp = [&](uint32_t query) {
    if (f.queries)
      v.vkCmdWriteTimestamp(cmd,
                            query % 2 ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT
                                      : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            f.queries->pool, query);
  };
  const auto vp = request.projection * request.view;
  const float outputClearDepth = request.forwardDepthClear.value_or(request.clearDepth);
  const float cameraClearDepth =
      request.forwardDepthClear ? 1.f - outputClearDepth : outputClearDepth;
  data.settings = glm::vec4(request.forwardDepthClear.has_value(), shadowFaces != 0,
                            outputClearDepth, request.lightDistanceScale);
  const bool sameCamera = r.haveHistory && r.previousCamera == request.cameraId;
  const glm::mat4 prevView = request.hasPreviousView ? request.previousView
                             : sameCamera            ? r.previousView
                                                     : request.view;
  const glm::mat4 prevProjection = sameCamera ? r.previousProjection : request.projection;
  // TAA jitters only the G-buffer projection, by a sub-pixel clip-space
  // translation. Velocity uses the same jittered projection for both
  // positions, so the jitter cancels; lighting reconstructs from the
  // unjittered matrices in FrameData.
  //
  // A still frame (same camera, request and scene as the last TAA frame) adds
  // one more sample of a longer jitter sequence to a plain running average.
  // Once it holds TAAPass::stillSamples samples, the image is final: the
  // resolve is skipped, the history is displayed unchanged, and the G-buffer
  // is rendered without jitter so the depth and ID outputs stop moving too.
  const bool taaHistoryValid = request.enableTAA && r.taaValid &&
                               r.taaCamera == request.cameraId;
  bool taaStill = false, taaFrozen = false;
  if (request.enableTAA) {
    TaaStillKey key{request.view, request.projection, request.previousView,
                    request.hasPreviousView, extent.width, extent.height,
                    request.cameraId, request.primaryLightId, request.clearColor,
                    request.clearDepth, request.forwardDepthClear, request.enableCulling,
                    request.enableSSAO, request.enableShadows, request.enableCameraLight,
                    request.showDomeBackground, request.lightDistanceScale,
                    request.ssaoDistance, request.visibleMeshes, request.visibleCurves,
                    {r.scene.sceneVersion, r.scene.meshVersion, r.scene.materialVersion,
                     r.scene.subsetVersion, r.scene.lightingVersion,
                     r.scene.transformVersion},
                    r.stats.contains("textureLoads") ? r.stats.at("textureLoads") : 0.,
                    r.materialShaders ? r.materialShaders->GetStats().published : 0};
    taaStill = taaHistoryValid && key == r.taaKey;
    r.taaStillFrames = taaStill ? std::min(r.taaStillFrames + 1, TAAPass::stillSamples + 1)
                                : 0;
    taaFrozen = r.taaStillFrames > TAAPass::stillSamples;
    r.taaKey = std::move(key);
  }
  glm::mat4 jitter{1};
  if (request.enableTAA && !taaFrozen) {
    const glm::vec2 offset = taaStill ? TAAPass::Jitter(r.taaStillFrames, TAAPass::stillSamples)
                                      : TAAPass::Jitter(r.frameIndex, TAAPass::jitterCount);
    jitter[3][0] = 2.f * offset.x / float(extent.width);
    jitter[3][1] = 2.f * offset.y / float(extent.height);
  }
  if (bindless) {
    ExampleTransforms transforms;
    transforms.view = request.view;
    transforms.projection = jitter * request.projection;
    transforms.prevView = prevView;
    transforms.jitter = jitter;
    bindless->transforms->copyDataToBuffer(&transforms, sizeof(transforms));
    bindless->transforms->upload();
  }
  // Stochastic filters (PCSS taps) take a new noise rotation each TAA frame.
  // A still image steps through the sequence with its running average, so it
  // converges to the same result every time; without TAA the noise stays fixed.
  data.noise.x = !request.enableTAA ? 0.f
                 : taaStill         ? float(r.taaStillFrames)
                                    : float(r.frameIndex % 64);
  // The camera depth is rendered with the jittered projection.
  data.noise.y = jitter[3][0];
  data.noise.z = jitter[3][1];
  f.uniform->copyDataToBuffer(&data, sizeof(data));
  f.uniform->upload();
  stamp(0);
  if (bindless) {
    if (request.enableCulling) {
      const CullingComputePass::ViewBuffer frustum{FrustumPlanes(vp)};
      bindless->frustum->copyDataToBuffer(&frustum, sizeof(frustum));
      bindless->frustum->upload();
    }
    std::vector<SurfaceDrawCommand> commands;
    std::vector<Bounds> boxes;
    std::vector<DrawTransform> drawTransforms;
    // Transforms and bounds only change with Sync; static frames skip them.
    const bool uploadTransforms = bindless->transformGeneration != r.drawDataGeneration;
    const bool uploadBounds =
        request.enableCulling && bindless->boundsGeneration != r.drawDataGeneration;
    for (size_t i = 0; i < r.batches->size(); ++i) {
      const auto& batch = (*r.batches)[i];
      const auto& gpu = bindless->draws[i];
      commands = batch.commands;
      for (auto& command : commands) {
        const auto& group = *r.groups[batch.groups[command.meshIndex]];
        command.command.instanceCount =
            group.visible && request.visibleMeshes.contains(group.object) ? 1 : 0;
      }
      gpu.commands->copyDataToBuffer(commands.data(),
                                     commands.size() * sizeof(SurfaceDrawCommand));
      gpu.commands->upload();
      if (uploadTransforms) {
        // Indexed by meshIndex, like batch.groups.
        drawTransforms.resize(batch.groups.size());
        for (size_t j = 0; j < batch.groups.size(); ++j)
          drawTransforms[j] = MakeDrawTransform(r.groups[batch.groups[j]]->transform);
        gpu.transforms->copyDataToBuffer(drawTransforms.data(),
                                         drawTransforms.size() * sizeof(DrawTransform));
        gpu.transforms->upload();
        r.stats["transformUploadBytes"] += drawTransforms.size() * sizeof(DrawTransform);
      }
      if (!request.enableCulling) continue;

      if (uploadBounds) {
        boxes.clear();
        boxes.reserve(batch.groups.size());
        for (size_t groupIndex : batch.groups) boxes.push_back(WorldBounds(*r.groups[groupIndex]));
        gpu.bounds->copyDataToBuffer(boxes.data(), boxes.size() * sizeof(Bounds));
        gpu.bounds->upload();
      }
      r.culling.record(cmd, gpu.cullingSets, *gpu.drawCount,
                       static_cast<uint32_t>(commands.size()), batch.binFirst);
    }
    bindless->transformGeneration = r.drawDataGeneration;
    if (request.enableCulling) bindless->boundsGeneration = r.drawDataGeneration;
  }
  stamp(1);
  // Material pipelines this frame binds; the frame's lifetime keeps them.
  std::vector<std::shared_ptr<whzcore::Pipeline>> materialPipelines;
  // Which bins a camera pass draws: opaque ones in the G-buffer pass,
  // transmissive ones after opaque lighting (with their materials, or
  // positions only for their back depth). Shadow passes draw every bin.
  enum class Bins { Opaque, Transmissive, TransmissiveDepth };
  auto isTransmissive = [](const BindlessBatch& batch, size_t b) {
    return b < batch.binTransmissive.size() && batch.binTransmissive[b];
  };
  bool anyTransmissive = false;
  if (bindless)
    for (const auto& batch : *r.batches)
      for (size_t b = 0; b < batch.binKeys.size(); ++b)
        anyTransmissive |= isTransmissive(batch, b) && batch.binFirst[b + 1] > batch.binFirst[b];
  auto draw = [&](const std::shared_ptr<whzcore::Pipeline>& pass, bool shadows,
                  Bins bins = Bins::Opaque) {
    if (!bindless) return;
    // Material pipelines share pass's layout, so bound sets and push
    // constants survive switching between them.
    const whzcore::Pipeline* bound = pass.get();
    const bool useCulled = !shadows && request.enableCulling;
    for (size_t i = 0; i < r.batches->size(); ++i) {
      const auto& batch = (*r.batches)[i];
      const auto& gpu = bindless->draws[i];
      auto sets = gpu.sets;
      if (useCulled) sets[3] = gpu.culledStorageSet;
      pass->bindDescriptorSets(cmd, sets);
      pass->bindIndexBuffer(cmd, batch.buffers[1]->vkBuffer());
      constexpr auto stride = sizeof(SurfaceDrawCommand);
      if (shadows) {
        // Opaque depth from positions in one draw over every bin, unless a
        // bin has masked materials and its shader's shadow pipeline is ready.
        auto maskedShadow = [&](size_t b) {
          return b < batch.binMasked.size() && batch.binMasked[b] && batch.binKeys[b] &&
                         r.materialShaders
                     ? r.materialShaders->FindShadow(batch.binKeys[b])
                     : nullptr;
        };
        bool masked = false;
        for (size_t b = 0; b < batch.binKeys.size() && !masked; ++b)
          masked = maskedShadow(b) != nullptr;
        if (!masked) {
          if (bound != pass.get()) {
            pass->bind(cmd);
            bound = pass.get();
          }
          const uint32_t first = 0;
          pass->updatePushConstants(cmd, VK_SHADER_STAGE_VERTEX_BIT, sizeof(glm::mat4),
                                    sizeof(first), &first);
          v.vkCmdDrawIndexedIndirect(cmd, gpu.commands->vkBuffer(), 0,
                                     uint32_t(batch.commands.size()), stride);
          continue;
        }
        for (size_t b = 0; b < batch.binKeys.size(); ++b) {
          const uint32_t first = batch.binFirst[b], count = batch.binFirst[b + 1] - first;
          if (!count) continue;
          std::shared_ptr<whzcore::Pipeline> pipeline = maskedShadow(b);
          const whzcore::Pipeline* use = pipeline ? pipeline.get() : pass.get();
          if (use != bound) {
            (pipeline ? pipeline : pass)->bind(cmd);
            bound = use;
          }
          if (pipeline &&
              std::find(materialPipelines.begin(), materialPipelines.end(), pipeline) ==
                  materialPipelines.end())
            materialPipelines.push_back(std::move(pipeline));
          pass->updatePushConstants(cmd, VK_SHADER_STAGE_VERTEX_BIT, sizeof(glm::mat4),
                                    sizeof(first), &first);
          v.vkCmdDrawIndexedIndirect(cmd, gpu.commands->vkBuffer(), first * stride, count,
                                     stride);
        }
        continue;
      }
      // Each bin draws its own range; drawBase locates its records (gbuffer.slang).
      for (size_t b = 0; b < batch.binKeys.size(); ++b) {
        const uint32_t first = batch.binFirst[b], count = batch.binFirst[b + 1] - first;
        if (!count || isTransmissive(batch, b) != (bins != Bins::Opaque)) continue;
        // A bin's own pipeline once compiled, the default shader until then.
        // The back depth draws positions with pass alone.
        std::shared_ptr<whzcore::Pipeline> pipeline;
        if (batch.binKeys[b] && r.materialShaders && bins != Bins::TransmissiveDepth)
          pipeline = r.materialShaders->Find(batch.binKeys[b]);
        const whzcore::Pipeline* use = pipeline ? pipeline.get() : pass.get();
        if (use != bound) {
          (pipeline ? pipeline : pass)->bind(cmd);
          bound = use;
        }
        if (pipeline &&
            std::find(materialPipelines.begin(), materialPipelines.end(), pipeline) ==
                materialPipelines.end())
          materialPipelines.push_back(std::move(pipeline));
        if (bins == Bins::TransmissiveDepth)  // ShadowDraw: after the view-projection
          pass->updatePushConstants(cmd, VK_SHADER_STAGE_VERTEX_BIT, sizeof(glm::mat4),
                                    sizeof(first), &first);
        else
          pass->updatePushConstants(cmd, VK_SHADER_STAGE_VERTEX_BIT, sizeof(first), &first);
        if (useCulled)
          v.vkCmdDrawIndexedIndirectCount(cmd, gpu.culled->vkBuffer(), first * stride,
                                          gpu.drawCount->vkBuffer(), b * sizeof(uint32_t),
                                          count, stride);
        else
          v.vkCmdDrawIndexedIndirect(cmd, gpu.commands->vkBuffer(), first * stride, count,
                                     stride);
      }
    }
  };
  stamp(2);
  if (shadowFaces) {
    ImageBarrier(*r.context, cmd, *targets->shadow,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    VkClearValue shadowClear{};
    shadowClear.depthStencil = {kDepthClear, 0};
    const auto extent = targets->shadow->vkExtents();
    const auto lightCount = static_cast<uint32_t>(data.ambientCount.w);
    for (uint32_t i = 0; i < lightCount; ++i) {
      const auto& light = data.lights[i];
      const auto firstLayer = static_cast<uint32_t>(light.direction.w);
      const auto nextLayer = i + 1 < lightCount
                                 ? static_cast<uint32_t>(data.lights[i + 1].direction.w)
                                 : shadowFaces;
      for (uint32_t layer = firstLayer; layer < nextLayer; ++layer) {
        beginRenderingCmd(v, cmd, {extent.width, extent.height}, {},
                          targets->shadow->vkLayerView(layer), std::span(&shadowClear, 1));
        r.shadowPass->bind(cmd);
        r.shadowPass->updatePushConstants(cmd, VK_SHADER_STAGE_VERTEX_BIT, sizeof(glm::mat4),
                                          &light.shadowVp[layer - firstLayer]);
        draw(r.shadowPass, true);
        v.vkCmdEndRendering(cmd);
      }
    }
  }
  ImageBarrier(*r.context, cmd, *targets->shadow,
               VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
  // Only PCSS reads the nearest-occluder pyramid.
  bool pcss = false;
  for (uint32_t i = 0; shadowFaces && i < static_cast<uint32_t>(data.ambientCount.w); ++i)
    pcss = pcss || static_cast<int>(data.lights[i].shadow.w) != FrameData::ShadowPCF;
  r.shadowNearestPass.record(cmd, *targets->shadowNearest, pcss);
  stamp(3);
  stamp(4);
  for (auto& g : targets->gbuffer)
    ImageBarrier(*r.context, cmd, *g, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  ImageBarrier(*r.context, cmd, *targets->cameraDepth,
               VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
  std::array<VkClearValue, 9> clears{};
  std::memcpy(clears[0].color.float32, &request.clearColor, sizeof(glm::vec4));
  clears[6].color.int32[0] = request.clearPrimId;
  clears[7].color.int32[0] = request.clearInstanceId;
  clears[8].depthStencil = {cameraClearDepth, 0};
  beginRenderingCmd(v, cmd, targets->extent, targets->geometryViews,
                    targets->cameraDepth->vkImageView(), clears);
  r.geometryPass->bind(cmd);
  draw(r.geometryPass, false);
  v.vkCmdEndRendering(cmd);
  for (auto& g : targets->gbuffer)
    ImageBarrier(*r.context, cmd, *g, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  ImageBarrier(*r.context, cmd, *targets->cameraDepth,
               VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
  stamp(5);
  // Direct light, read by the SSAO indirect bounce and the composite.
  stamp(12);
  ImageBarrier(*r.context, cmd, *targets->radiance, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  const VkClearValue radianceClear{};
  beginRenderingCmd(v, cmd, targets->extent, targets->radianceView, VK_NULL_HANDLE,
                    std::span(&radianceClear, 1));
  r.directLightingPass->bind(cmd);
  // The lighting set's layout is identical to the direct pipeline's.
  r.directLightingPass->bindDescriptorSets(cmd, std::span(&targets->lightingSet, 1));
  v.vkCmdDraw(cmd, 4, 1, 0, 0);
  v.vkCmdEndRendering(cmd);
  ImageBarrier(*r.context, cmd, *targets->radiance, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  stamp(13);
  stamp(6);
  ImageBarrier(*r.context, cmd, *targets->ao, VK_IMAGE_LAYOUT_GENERAL);
  ImageBarrier(*r.context, cmd, *targets->indirect, VK_IMAGE_LAYOUT_GENERAL);
  if (request.enableSSAO) {
    r.ssaoPass->bind(cmd);
    r.ssaoPass->bindDescriptorSets(cmd, std::span(&targets->ssaoSet, 1));
    // Stable screen-space noise; the composite resolves it spatially.
    const SSAOPass::Constants constants{request.projection,
                                     {extent.width, extent.height},
                                     0,
                                     request.ssaoDistance / request.lightDistanceScale};
    r.ssaoPass->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(constants),
                                       &constants);
    v.vkCmdDispatch(cmd, (extent.width + 15) / 16, (extent.height + 15) / 16, 1);
  } else {
    // Zero bent normals select the surface normal; visibility is full.
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    const VkClearColorValue neutral{{0, 0, 0, 1}}, black{{0, 0, 0, 0}};
    v.vkCmdClearColorImage(cmd, targets->ao->vkImage(), VK_IMAGE_LAYOUT_GENERAL,
                           &neutral, 1, &range);
    v.vkCmdClearColorImage(cmd, targets->indirect->vkImage(), VK_IMAGE_LAYOUT_GENERAL,
                           &black, 1, &range);
  }
  ImageBarrier(*r.context, cmd, *targets->ao, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  ImageBarrier(*r.context, cmd, *targets->indirect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  stamp(7);
  stamp(8);
  std::array<VkClearValue, 2> outputClears{};
  std::memcpy(outputClears[0].color.float32, &request.clearColor, sizeof(glm::vec4));
  outputClears[1].depthStencil = {outputClearDepth, 0};
  ImageBarrier(*r.context, cmd, *targets->sceneColor, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  beginRenderingCmd(v, cmd, targets->extent, targets->sceneColorView,
                    targets->outputDepthView, outputClears);
  r.lightingPass->bind(cmd);
  r.lightingPass->bindDescriptorSets(cmd, std::span(&targets->lightingSet, 1));
  v.vkCmdDraw(cmd, 4, 1, 0, 0);
  v.vkCmdEndRendering(cmd);
  if (anyTransmissive) {
    // Transmissive surfaces refract the lit opaque scene: copy it (with mips
    // for roughness) and its depth, draw the transmissive bins into the
    // G-buffer over the opaque surfaces, find their farthest surfaces for the
    // thickness, and shade them over the scene color.
    const VkExtent3D size{extent.width, extent.height, 1};
    ImageBarrier(*r.context, cmd, *targets->sceneColor, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    ImageBarrier(*r.context, cmd, *targets->opaqueColor, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    ImageBarrier(*r.context, cmd, *targets->cameraDepth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    ImageBarrier(*r.context, cmd, *targets->opaqueDepth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkImageSubresourceLayers color{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        depthLayers{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    const VkImageCopy colorCopy{color, {}, color, {}, size}, depthCopy{depthLayers, {}, depthLayers, {}, size};
    v.vkCmdCopyImage(cmd, targets->sceneColor->vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     targets->opaqueColor->vkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                     &colorCopy);
    v.vkCmdCopyImage(cmd, targets->cameraDepth->vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     targets->opaqueDepth->vkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                     &depthCopy);
    targets->opaqueColor->generateMips(cmd);  // Leaves it shader-readable
    ImageBarrier(*r.context, cmd, *targets->opaqueDepth,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);

    for (auto& g : targets->gbuffer)
      ImageBarrier(*r.context, cmd, *g, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    ImageBarrier(*r.context, cmd, *targets->cameraDepth,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    beginRenderingCmd(v, cmd, targets->extent, targets->geometryViews,
                      targets->cameraDepth->vkImageView(), {}, VK_ATTACHMENT_LOAD_OP_LOAD);
    r.geometryPass->bind(cmd);
    draw(r.geometryPass, false, Bins::Transmissive);
    v.vkCmdEndRendering(cmd);

    // Reversed depth: clear to the near plane and keep the smallest.
    ImageBarrier(*r.context, cmd, *targets->transmissiveBackDepth,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    const VkClearValue nearClear{.depthStencil = {1.f, 0}};
    beginRenderingCmd(v, cmd, targets->extent, {},
                      targets->transmissiveBackDepth->vkImageView(), std::span(&nearClear, 1));
    r.transmissiveDepthPass->bind(cmd);
    // The G-buffer's jittered view-projection (gbuffer.slang).
    const glm::mat4 cameraVp = jitter * request.projection * request.view;
    r.transmissiveDepthPass->updatePushConstants(cmd, VK_SHADER_STAGE_VERTEX_BIT,
                                                 sizeof(cameraVp), &cameraVp);
    draw(r.transmissiveDepthPass, false, Bins::TransmissiveDepth);
    v.vkCmdEndRendering(cmd);

    for (auto& g : targets->gbuffer)
      ImageBarrier(*r.context, cmd, *g, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    ImageBarrier(*r.context, cmd, *targets->cameraDepth,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    ImageBarrier(*r.context, cmd, *targets->transmissiveBackDepth,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    ImageBarrier(*r.context, cmd, *targets->sceneColor, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    beginRenderingCmd(v, cmd, targets->extent, targets->sceneColorView,
                      targets->outputDepthView, {}, VK_ATTACHMENT_LOAD_OP_LOAD);
    r.transmissionLightingPass->bind(cmd);
    r.transmissionLightingPass->bindDescriptorSets(cmd, std::span(&targets->lightingSet, 1));
    v.vkCmdDraw(cmd, 4, 1, 0, 0);
    v.vkCmdEndRendering(cmd);
  }
  stamp(9);
  stamp(10);
  struct Lifetime {
    std::shared_ptr<whzcore::Context> context;
    std::vector<std::shared_ptr<const void>> staging;
    std::shared_ptr<TargetSet> targets;
    std::vector<std::shared_ptr<Group>> groups;
    std::vector<std::shared_ptr<whzcore::Buffer>> buffers;
    std::shared_ptr<FrameSlot> slot;
    std::shared_ptr<BindlessDescriptors> bindless;
    std::vector<std::shared_ptr<whzcore::Pipeline>> pipelines;
  };
  auto lifetime = std::make_shared<Lifetime>();
  lifetime->pipelines = std::move(materialPipelines);
  lifetime->slot = slot;
  lifetime->staging = std::move(deferredStaging);
  lifetime->bindless = bindless;
  lifetime->context = r.context;
  lifetime->targets = targets;
  lifetime->groups = r.groups;
  lifetime->buffers = {f.uniform};
  lifetime->buffers.reserve(1 + r.curves.size() + environmentUploads.size());
  lifetime->buffers.insert(lifetime->buffers.end(), environmentUploads.begin(),
                           environmentUploads.end());
  std::vector<glm::ivec2> selectedIds;
  for (const auto& g : r.groups)
    if (g->selected && g->visible && request.visibleMeshes.contains(g->object))
      selectedIds.emplace_back(g->primId, g->instanceId);
  if (!selectedIds.empty()) {
    const size_t bytes = selectedIds.size() * sizeof(glm::ivec2);
    if (!f.selection || f.selection->size() != bytes)
      f.selection =
          r.context->createPersistentBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    f.selection->copyDataToBuffer(selectedIds.data(), bytes);
    f.selection->upload();
    lifetime->buffers.push_back(f.selection);
    r.selectionMarkPass->updateBufferDescriptor(targets->selectionMarkSet, "selected",
                                                *f.selection);
    for (int i = 2; i < 4; ++i)
      TransitionExternalImage(*r.context, cmd, request.outputs[i],
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    // Mark: stencil 1 on the visible selected pixels.
    auto& stencil = *targets->selectionStencil;
    ImageBarrier(*r.context, cmd, stencil, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    const VkClearValue stencilClear{.depthStencil = {0, 0}};
    beginRenderingCmd(v, cmd, extent, {}, VK_NULL_HANDLE, std::span(&stencilClear, 1),
                      VK_ATTACHMENT_LOAD_OP_CLEAR, stencil.vkImageView());
    r.selectionMarkPass->bind(cmd);
    r.selectionMarkPass->bindDescriptorSets(cmd, std::span(&targets->selectionMarkSet, 1));
    uint32_t count = selectedIds.size();
    r.selectionMarkPass->updatePushConstants(
        cmd, r.selectionMarkPass->pushConstantStages(), sizeof(count), &count);
    v.vkCmdDraw(cmd, 4, 1, 0, 0);
    v.vkCmdEndRendering(cmd);
    // Outline: the ring of unmarked pixels near marked ones, over the lit scene.
    ImageBarrier(*r.context, cmd, stencil, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    v.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &barrier,
                           0, nullptr, 0, nullptr);
    beginRenderingCmd(v, cmd, extent, targets->sceneColorView, VK_NULL_HANDLE, {},
                      VK_ATTACHMENT_LOAD_OP_LOAD, stencil.vkImageView(),
                      VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    r.selectionOutlinePass->bind(cmd);
    r.selectionOutlinePass->bindDescriptorSets(cmd,
                                               std::span(&targets->selectionOutlineSet, 1));
    v.vkCmdDraw(cmd, 4, 1, 0, 0);
    v.vkCmdEndRendering(cmd);
    for (int i = 2; i < 4; ++i) {
      auto image = request.outputs[i];
      image.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      TransitionExternalImage(*r.context, cmd, image,
                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }
  }
  if (!request.visibleCurves.empty()) {
    ImageBarrier(*r.context, cmd, *targets->cameraDepth,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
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

    beginRenderingCmd(v, cmd, targets->extent, targets->sceneColorView,
                      targets->cameraDepth->vkImageView(), {}, VK_ATTACHMENT_LOAD_OP_LOAD);
    r.linePass->bind(cmd);
    for (const auto& key : request.visibleCurves) {
      auto it = r.curves.find(key);
      auto c = r.scene.curves.find(key);
      if (it == r.curves.end() || c == r.scene.curves.end()) continue;
      r.linePass->bindVertexBuffer(cmd, it->second->vertices->vkBuffer());
      Constants push{vp * c->second.transform, glm::vec4(request.camera, 1)};
      r.linePass->updatePushConstants(cmd, r.linePass->pushConstantStages(), sizeof(push),
                                      &push);
      v.vkCmdDraw(cmd, it->second->count, 1, 0, 0);
      lifetime->buffers.push_back(it->second->vertices);
    }
    v.vkCmdEndRendering(cmd);
  }
  stamp(11);
  ImageBarrier(*r.context, cmd, *targets->sceneColor, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  // Temporal anti-aliasing: scene color and the reprojected history resolve
  // into history color[current], which the display pass then reads.
  stamp(16);
  // A frozen frame displays the last resolved image, color[current ^ 1].
  const uint32_t taaDisplayed = taaFrozen ? r.taaCurrent ^ 1 : r.taaCurrent;
  const uint32_t taaCurrent = r.taaCurrent;
  if (request.enableTAA && !taaFrozen) {
    auto& history = *targets->history;
    ImageBarrier(*r.context, cmd, *targets->cameraDepth,
                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    ImageBarrier(*r.context, cmd, *history.color[taaCurrent ^ 1],
                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    ImageBarrier(*r.context, cmd, *history.color[taaCurrent],
                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    // Camera-relative reprojection in double, as for inverseViewRotationProjection.
    const glm::dvec3 eye = glm::dvec3(glm::inverse(glm::dmat4(request.view))[3]);
    const glm::dmat4 recenter = glm::translate(glm::dmat4(1), eye);
    TAAPass::Constants constants;
    constants.reprojection = glm::mat4(
        glm::dmat4(prevProjection) * glm::dmat4(prevView) * recenter *
        glm::inverse(glm::dmat4(request.projection) * glm::dmat4(request.view) * recenter));
    constants.invResolution = 1.f / glm::vec2(extent.width, extent.height);
    constants.historyWeight = taaHistoryValid ? 1.f : 0.f;
    constants.clearDepth = cameraClearDepth;
    // Running average: the history holds taaStillFrames earlier samples
    // (counting the moving history as one).
    constants.stillWeight = taaStill ? 1.f / float(r.taaStillFrames + 1) : 0.f;
    const std::array<VkImageView, 1> resolveView{history.color[taaCurrent]->vkImageView()};
    beginRenderingCmd(v, cmd, targets->extent, resolveView, VK_NULL_HANDLE, {},
                      VK_ATTACHMENT_LOAD_OP_DONT_CARE);
    r.taaPass->bind(cmd);
    r.taaPass->bindDescriptorSets(cmd, std::span(&targets->taaSets[taaCurrent], 1));
    r.taaPass->updatePushConstants(cmd, VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(constants),
                                   &constants);
    v.vkCmdDraw(cmd, 4, 1, 0, 0);
    v.vkCmdEndRendering(cmd);
    ImageBarrier(*r.context, cmd, *history.color[taaCurrent],
                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    r.taaCurrent ^= 1;
    r.taaCamera = request.cameraId;
  }
  r.taaValid = request.enableTAA;
  stamp(17);
  // Display transform: the one write of the host color output.
  stamp(14);
  beginRenderingCmd(v, cmd, targets->extent, targets->outputColorView, VK_NULL_HANDLE, {},
                    VK_ATTACHMENT_LOAD_OP_DONT_CARE);
  r.displayPass->bind(cmd);
  r.displayPass->bindDescriptorSets(
      cmd, std::span(request.enableTAA ? &targets->displayTaaSets[taaDisplayed]
                                       : &targets->displaySet,
                     1));
  const uint32_t encodeSRGB = request.encodeSRGB;
  r.displayPass->updatePushConstants(cmd, VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(encodeSRGB),
                                     &encodeSRGB);
  v.vkCmdDraw(cmd, 4, 1, 0, 0);
  v.vkCmdEndRendering(cmd);
  stamp(15);
  r.previousView = request.view;
  r.previousProjection = request.projection;
  r.previousCamera = request.cameraId;
  r.haveHistory = true;
  ++r.frameIndex;
  r.stats["drawMs"] = Ms(start);
  r.stats["deferredFrames"]++;
  r.stats["cullingPasses"] += request.enableCulling;
  r.stats["ssaoPasses"] += request.enableSSAO;
  r.stats["taaPasses"] += request.enableTAA && !taaFrozen;
  r.stats["taaConverged"] = taaFrozen;
  r.stats["shadowPasses"] += shadowFaces;
  r.stats["activeLights"] = data.ambientCount.w;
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
  stats["materialInstances"] = double(std::count_if(
      impl->generatedMaterials.begin(), impl->generatedMaterials.end(),
      [](const auto& item) { return item.second.instance != nullptr; }));
  if (impl->materialShaders) {
    const auto shaders = impl->materialShaders->GetStats();
    stats["materialShadersPending"] = double(shaders.pending);
    stats["materialPipelines"] = double(shaders.ready);
    stats["materialShadersFailed"] = double(shaders.failed);
    stats["materialShadersRejected"] = double(shaders.rejected);
    stats["materialShaderCompileMs"] = shaders.compileMs;
    stats["materialShaderReloads"] = double(shaders.reloads);
    stats["materialShaderReloadFailures"] = double(shaders.reloadFailures);
    stats["materialSpirvCacheHits"] = double(shaders.spirvHits);
    stats["materialSpirvCacheWrites"] = double(shaders.spirvWrites);
    stats["materialPipelineMs"] = shaders.pipelineMs;
  }
  return stats;
}
bool Renderer::ReloadMaterialShaders() {
  return impl->materialShaders && impl->materialShaders->Reload();
}
bool Renderer::MaterialShadersPending() const {
  return impl->materialShaders && impl->materialShaders->GetStats().pending > 0;
}
void Renderer::WaitForMaterialShaders() {
  if (impl->materialShaders) impl->materialShaders->Wait();
}
std::vector<PickHit> Renderer::Pick(const glm::vec3& origin, const glm::vec3& direction,
                                    const std::set<std::string>& visible,
                                    const glm::mat4* region) const {
  std::vector<PickHit> hits;
  for (const auto& [key, m] : impl->scene.meshes) {
    if (!m.visible || !m.geometry || !visible.contains(key)) continue;
    const auto& g = *m.geometry;
    // Skinned meshes are picked in their current pose.
    std::vector<glm::vec3> posed;
    if (m.skin && !g.points.empty()) posed = SkinPoints(g.points, *m.skin, m.pose);
    auto vertexAt = [&](uint32_t index) {
      return index < posed.size() ? posed[index] : g.point(index);
    };
    for (size_t i = 0; i + 2 < g.indices.size(); i += 3) {
      glm::vec3 a = m.transform * glm::vec4(vertexAt(g.indices[i]), 1),
                b = m.transform * glm::vec4(vertexAt(g.indices[i + 1]), 1),
                c = m.transform * glm::vec4(vertexAt(g.indices[i + 2]), 1);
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
