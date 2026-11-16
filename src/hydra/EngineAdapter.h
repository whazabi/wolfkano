#pragma once
#include <pxr/imaging/hgi/hgi.h>

#include "Session.h"
#include "engine/Renderer.h"

PXR_NAMESPACE_OPEN_SCOPE
class HgiVulkan;
class HdWolfiEngineAdapter {
 public:
  explicit HdWolfiEngineAdapter(Hgi* hgi);
  ~HdWolfiEngineAdapter();
  void Sync(const HdWolfiSceneSnapshot& snapshot);
  void Render(whzengine::FrameRequest request,
              const std::array<HgiTextureHandle, 4>& outputs);
  std::vector<whzengine::PickHit> Pick(const glm::vec3& origin,
                                       const glm::vec3& direction,
                                       const std::set<std::string>& visible,
                                       const glm::mat4* region = nullptr) const;
  void GetStats(VtDictionary* stats) const;

 private:
  void SubmitImmediate(const std::function<void(VkCommandBuffer)>& record);
  HgiVulkan* _hgi;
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
  std::array<std::shared_ptr<bool>, 2> _complete;
  uint32_t _nextSlot = 0;
};
PXR_NAMESPACE_CLOSE_SCOPE
