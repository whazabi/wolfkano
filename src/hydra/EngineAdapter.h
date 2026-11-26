#pragma once
#include <pxr/base/vt/dictionary.h>

#include "Session.h"
#include "core/CommandQueueManager.h"
#include "engine/Renderer.h"

PXR_NAMESPACE_OPEN_SCOPE
class HdWolfiRenderBuffer;
class HdWolfiSharedImage;
class HdWolfiEngineAdapter {
 public:
  HdWolfiEngineAdapter();
  const auto& Context() const { return _context; }
  struct PresentationImage {
    std::shared_ptr<HdWolfiSharedImage> shared;
    std::shared_ptr<whzcore::Texture> source;
  };
  void PresentShared(std::span<const PresentationImage> images,
                     const std::function<void()>& composite);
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

 private:
  void SubmitImmediate(const std::function<void(VkCommandBuffer)>& record);
  std::shared_ptr<whzcore::Context> _context;
  std::unique_ptr<whzengine::Renderer> _engine;
  whzengine::RenderScene _scene;
  std::map<std::shared_ptr<const HdWolfiMeshGeometry>,
           std::weak_ptr<const whzengine::RenderGeometry>,
           std::owner_less<std::shared_ptr<const HdWolfiMeshGeometry>>>
      _geometry;
  uint64_t _sceneVersion = ~uint64_t(0);
  uint64_t _meshVersion = ~uint64_t(0), _materialVersion = ~uint64_t(0),
           _subsetVersion = ~uint64_t(0), _lightVersion = ~uint64_t(0);
  std::unique_ptr<whzcore::CommandQueueManager> _commands;
  std::array<std::shared_ptr<void>, 2> _inFlight;
  std::unique_ptr<whzcore::CommandQueueManager> _presentationCommands;
  std::array<std::vector<PresentationImage>, 4> _presentationImages;
  size_t _presentationSlot = 0;
  int64_t _presentationWaits = 0;
  uint32_t _nextSlot = 0;
};
PXR_NAMESPACE_CLOSE_SCOPE
