#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "Depth.h"
#include "RenderScene.h"
#include "TextureLoading.h"
#include "core/Context.h"

namespace whzengine {
inline constexpr uint32_t maxLights = 16;
enum class ShadowFilter { PCF, PCSS };

struct RendererCreateInfo {
  std::shared_ptr<whzcore::Context> context;
  std::string shaderDirectory;
  uint32_t frameSlots = 2;
  // Called only by Sync on the host thread; returns after completion.
  std::function<void(const std::function<void(VkCommandBuffer)>&)> submitImmediate;
  // Includes the calling thread. One runs inline.
  size_t geometryWorkers = 1;
  // Optional synchronous buffer-copy submission for hosts tracking upload waits.
  decltype(submitImmediate) submitBufferCopies;
  // Sync leaves up to this many bytes of buffer copies for the next Record to
  // record into its command buffer, avoiding a blocking submission. Larger
  // uploads are submitted from Sync in bounded chunks. Zero submits every copy.
  size_t deferredCopyBytes = 128ull << 20;
  // MaterialX library root (<root>/libraries and <root>/wolfi, see
  // material/MaterialLibrary.h), loaded on first use. Empty: MaterialX
  // materials (SurfaceMaterial::mtlx) draw with their SurfaceMaterial
  // constants.
  std::string materialLibrary;
  // Threads compiling material shaders off the host thread.
  size_t materialShaderThreads = 1;
  // Optional Vulkan pipeline cache file: loaded at creation, saved when the
  // renderer is destroyed.
  std::string pipelineCachePath;
  // Optional: write every generated material module here (<key>.slang).
  std::string materialDumpDirectory;
  // Optional directory for compiled material SPIR-V, reused across runs
  // (MaterialShaderCache::Options::spirvCacheDirectory).
  std::string shaderCacheDirectory;
  // Hot reload: Sync checks the shader directory's .slang files (names,
  // sizes, times) at most twice a second and calls ReloadMaterialShaders
  // when they changed.
  bool watchShaderSources = false;
};

struct ExternalImageDesc {
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkExtent2D extent{};
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};
struct FrameRequest {
  std::array<ExternalImageDesc, 4> outputs;  // color, depth, prim ID, instance ID
  glm::mat4 view{1};
  glm::mat4 projection{1};  // Reversed Vulkan depth. See Depth.h.
  // An explicit previous view overrides engine history (e.g. offline frame evaluation).
  glm::mat4 previousView{1};
  bool hasPreviousView = false;
  std::string cameraId;
  std::string primaryLightId;  // Give this scene light the first slot.
  glm::vec3 camera{0};
  glm::vec4 clearColor{0};
  float clearDepth = kDepthClear;
  // OpenUSD's host compositor requires forward depth. Supplying its clear
  // value requests conversion on export and overrides clearDepth.
  std::optional<float> forwardDepthClear;
  int clearPrimId = -1, clearInstanceId = -1;
  bool enableCulling = true, enableSSAO = true, enableShadows = true;
  // PCF blurs every shadow edge by a fixed 4x4 texel kernel. PCSS (percentage-
  // closer soft shadows) widens the penumbra with the light's size and the
  // blocker-receiver distance; lights with zero size still use PCF.
  ShadowFilter shadowFilter = ShadowFilter::PCF;
  bool enableCameraLight = true;
  // Temporal anti-aliasing. Jitters the G-buffer projection by a sub-pixel
  // Halton offset per frame, so the depth and ID outputs move by up to half a
  // pixel while it is enabled. History follows cameraId and the output extent.
  bool enableTAA = false;
  // Show the active dome light's image behind geometry instead of clearColor.
  bool showDomeBackground = true;
  // Encode the color output as sRGB for hosts that display it without their own
  // color correction. Lighting stays linear; the native default keeps linear output.
  bool encodeSRGB = false;
  // Convert scene distances to the lighting model's meter convention.
  // The native example uses millimeter coordinates; Hydra supplies its own scale.
  float lightDistanceScale = .001f;
  // SSAO search distance in meters: ambient occlusion,
  // bent normals and screen-space indirect light come from geometry this close.
  float ssaoDistance = 1.f;
  // Host-specific filtering is resolved before recording; no geometry changes.
  std::set<std::string> visibleMeshes, visibleCurves;
};
struct PickHit {
  std::string object;
  int primId = 0, instanceId = -1, elementIndex = -1;
  glm::vec3 position{0}, normal{0};
  float distance = 0;
};

struct FrameResult {
  std::array<VkImageLayout, 4> layouts;
  std::shared_ptr<void> lifetime;
};

// Native host handoff, also used by the standalone example and engine tests.
void TransitionExternalImage(whzcore::Context& context, VkCommandBuffer command,
                             const ExternalImageDesc& image, VkImageLayout next);

class Renderer {
 public:
  explicit Renderer(RendererCreateInfo info);
  ~Renderer();
  // Host thread only. Revisions govern incremental updates. Mesh preparation
  // can use geometryWorkers concurrent threads and image decoding may
  // invoke the provider on workers. submitImmediate must finish before returning.
  void Sync(const RenderScene& scene, const ImageProvider& images);
  // The caller owns command recording/submission and borrowed output images.
  // Keep FrameResult::lifetime until GPU completion and finish a slot before reuse.
  FrameResult Record(VkCommandBuffer command, const FrameRequest& frame, uint32_t slot);
  std::vector<PickHit> Pick(const glm::vec3& origin, const glm::vec3& direction,
                            const std::set<std::string>& visible,
                            const glm::mat4* region = nullptr) const;
  std::map<std::string, double> GetStats() const;
  // Host thread. Blocks until every queued material shader compile has
  // finished; the next Record draws with them. Offline hosts call it after
  // Sync so no frame shows the default shader's stand-in.
  void WaitForMaterialShaders();
  // Whether material shader compiles are queued or running.
  bool MaterialShadersPending() const;
  // Host thread. Recompiles every material shader if the engine shader
  // sources changed since they were compiled (MaterialShaderCache::Reload)
  // and returns whether it did. Materials keep drawing with their current
  // pipelines until the new ones are ready, and keep them if a recompile
  // fails. The fixed passes (lighting, the default material) are not
  // reloaded.
  bool ReloadMaterialShaders();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};
}  // namespace whzengine
