#pragma once
#include <memory>
#include <string>

#include "core/Context.h"
#include "core/Pipeline.h"
namespace whzengine {
// Two fullscreen passes over one descriptor layout (see shaders/lighting.slang):
// the direct pass writes HDR direct radiance, the composite pass the final color.
class LightingPass {
 public:
  static constexpr VkFormat radianceFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
  void initPipeline(whzcore::Context& context, const std::string& shaderDirectory,
                    VkFormat output, VkFormat depth);
  // Composite pass. Its descriptor sets also serve the direct pass.
  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }
  std::shared_ptr<whzcore::Pipeline> directPipeline() const { return _direct; }

 private:
  std::shared_ptr<whzcore::Pipeline> _pipeline, _direct;
};
}  // namespace whzengine
