#pragma once
#include <memory>
#include <string>

#include "core/Context.h"
#include "core/Pipeline.h"
namespace whzengine {
// Screen-space ambient occlusion as a horizon scan: visibility, bent normals and one bounce of
// indirect diffuse light. See shaders/ssao.slang.
class SSAOPass {
 public:
  // PushConstant in shaders/ssao.slang; the pipeline checks the size.
  struct Constants {
    glm::mat4 projection{1};
    glm::uvec2 resolution{0};
    uint32_t frameIdx = 0;
    float radius = 0;  // Search distance in scene units
  };
  void initPipeline(whzcore::Context& context, const std::string& shaderDirectory);
  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }

 private:
  std::shared_ptr<whzcore::Pipeline> _pipeline;
};
}  // namespace whzengine
