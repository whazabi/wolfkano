#pragma once
#include <pxr/base/vt/dictionary.h>

#include "MaterialNetwork.h"
#include "Session.h"
#include "core/CommandQueueManager.h"
#include "engine/Renderer.h"

PXR_NAMESPACE_OPEN_SCOPE
class Hgi;
class HdWolfiRenderBuffer;
class HdWolfiVulkanHost;
class HdWolfiEngineAdapter {
 public:
  static constexpr size_t FrameSlotCount = 2;
  // With an HgiVulkan host and no current OpenGL context, WOLFI uses the
  // host's GPU and renders into host textures. OpenGL hosts keep the shared
  // image and presentation path.
  explicit HdWolfiEngineAdapter(Hgi* hgi = nullptr);
  const auto& Context() const { return _context; }
  // Null unless output images can be shared with an HgiVulkan host.
  HdWolfiVulkanHost* VulkanHost() const;
  size_t NextFrameSlot() const { return _nextSlot; }
  void NoteSharedImageImport() { ++_sharedImageImports; }
  void Readback(whzcore::Texture& texture, std::span<uint8_t> bytes);
  ~HdWolfiEngineAdapter();
  void Sync(const HdWolfiSceneSnapshot& snapshot);
  void Render(whzengine::FrameRequest request,
              const std::array<HdWolfiRenderBuffer*, 4>& outputs);
  std::vector<whzengine::PickHit> Pick(const glm::vec3& origin,
                                       const glm::vec3& direction,
                                       const std::set<std::string>& visible,
                                       const glm::mat4* region = nullptr) const;
  void GetStats(VtDictionary* stats) const;
  // Material shaders still compiling: the image is not final yet.
  bool MaterialShadersPending() const { return _engine->MaterialShadersPending(); }

 private:
  void SubmitImmediate(const std::function<void(VkCommandBuffer)>& record, bool bufferCopy = false);
  double _bufferSlotWaitMs = 0, _bufferFenceWaitMs = 0;
  std::unique_ptr<HdWolfiVulkanHost> _host;
  std::string _hostSharing = "no HgiVulkan host";
  int64_t _hostFrames = 0;
  std::shared_ptr<whzcore::Context> _context;
  std::unique_ptr<whzengine::Renderer> _engine;
  whzengine::RenderScene _scene;
  std::map<std::shared_ptr<const HdWolfiMeshGeometry>,
           std::weak_ptr<const whzengine::RenderGeometry>,
           std::owner_less<std::shared_ptr<const HdWolfiMeshGeometry>>>
      _geometry;
  uint64_t _sceneVersion = ~uint64_t(0);
  uint64_t _meshVersion = ~uint64_t(0), _materialVersion = ~uint64_t(0),
           _subsetVersion = ~uint64_t(0), _lightVersion = ~uint64_t(0),
           _transformVersion = ~uint64_t(0), _poseVersion = ~uint64_t(0);
  std::unique_ptr<whzcore::CommandQueueManager> _commands;
  std::array<std::shared_ptr<void>, FrameSlotCount> _inFlight;
  int64_t _renderWaits = 0;
  int64_t _sharedImageImports = 0;
  uint32_t _nextSlot = 0;
};
PXR_NAMESPACE_CLOSE_SCOPE
