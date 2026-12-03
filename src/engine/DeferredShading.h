#pragma once
#include <memory>
#include <span>
#include <vector>

#include "core/Context.h"
namespace whzengine {
class DeferredShading {
 public:
  void initPipeline(whzcore::Context& context, const std::string& shaderDirectory,
                    VkFormat depth, uint32_t textureCapacity, bool shadow = false);
  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }
  // A G-buffer pipeline for a material shader: gbuffer.slang's vertex stage
  // and the given fragmentWithPicking SPIR-V, sharing pipeline()'s layout so
  // its descriptor sets and push constants stay bound across pipelines.
  // Thread-safe; G-buffer pipelines only.
  std::shared_ptr<whzcore::Pipeline> materialPipeline(std::span<const uint32_t> fragment,
                                                      const std::string& name) const;

 private:
  const whzcore::Context* _context = nullptr;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<whzcore::ShaderModule> _vertexShader;
  std::vector<VkFormat> _formats;
  VkFormat _depth = VK_FORMAT_UNDEFINED;
};
}  // namespace whzengine
