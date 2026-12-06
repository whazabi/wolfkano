#pragma once
#include <memory>
#include <span>
#include <vector>

#include "core/Context.h"
#include "core/Pipeline.h"
#include "core/ShaderCompiler.h"
namespace whzengine {
// ShadowDraw in shadowPass.slang: the light's view-projection, then the first
// command slot of the drawn range at byte 64; Slang pads the block to 80.
inline constexpr uint32_t kShadowPushConstantBytes = 80;
class DeferredShading {
 public:
  // The bindless layout the G-buffer (or shadow) pipeline and every material
  // pipeline bind to. Written out rather than reflected: material shaders must
  // fit it, and textureCapacity is a runtime value. Pipelines check their
  // shaders against it.
  static whzcore::PipelineLayoutDescriptor layout(uint32_t textureCapacity, bool shadow);
  void initPipeline(whzcore::Context& context, const std::string& shaderDirectory,
                    VkFormat depth, uint32_t textureCapacity, bool shadow = false);
  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }
  // A pipeline for a material shader, sharing pipeline()'s layout so its
  // descriptor sets and push constants stay bound across pipelines. G-buffer:
  // gbuffer.slang's vertex stage and the module's fragmentWithPicking.
  // Shadow: shadowPass.slang's vertexMasked and the module's fragmentShadow.
  // Throws if the fragment's reflected interface does not fit the layout.
  // Thread-safe.
  std::shared_ptr<whzcore::Pipeline> materialPipeline(
      const whzcore::CompiledEntryPoint& fragment, const std::string& name) const;

 private:
  const whzcore::Context* _context = nullptr;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<whzcore::ShaderModule> _vertexShader;
  bool _shadow = false;
  std::vector<VkFormat> _formats;
  VkFormat _depth = VK_FORMAT_UNDEFINED;
};
}  // namespace whzengine
