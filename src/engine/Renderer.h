#pragma once
#include "RenderScene.h"

namespace whzengine {
struct RendererCreateInfo {
  std::shared_ptr<whzcore::Context> context;
  std::string shaderDirectory;
  uint32_t frameSlots = 2;
  // Called only by Sync on the host thread; returns after completion.
  std::function<void(const std::function<void(VkCommandBuffer)>&)> submitImmediate;
};
struct FrameResult {
  std::array<VkImageLayout, 4> layouts;
  std::shared_ptr<void> lifetime;
};
class Renderer {
 public:
  explicit Renderer(RendererCreateInfo info);
  ~Renderer();
  // Host thread only. Revisions govern incremental updates; image decoding may
  // invoke the provider on workers. submitImmediate must finish before returning.
  void Sync(const RenderScene& scene, const ImageProvider& images);
  // The caller owns command recording/submission and borrowed output images.
  // Keep FrameResult::lifetime until GPU completion and finish a slot before reuse.
  FrameResult Record(VkCommandBuffer command, const FrameRequest& frame, uint32_t slot);
  std::vector<PickHit> Pick(const glm::vec3& origin, const glm::vec3& direction,
                            const std::set<std::string>& visible,
                            const glm::mat4* region = nullptr) const;
  std::map<std::string, double> GetStats() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};
}  // namespace whzengine
