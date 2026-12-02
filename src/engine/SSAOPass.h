#pragma once
#include <memory>
#include <string>

#include "core/Context.h"
namespace whzengine {
// Screen-space ambient occlusion as a horizon scan: visibility, bent normals and one bounce of
// indirect diffuse light. See shaders/ssao.slang.
class SSAOPass {
 public:
  // Push constants: projection, resolution, frame index and search radius.
  static constexpr uint32_t constantsSize = 80;
  void initPipeline(whzcore::Context& context, const std::string& shaderDirectory);
  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }

 private:
  std::shared_ptr<whzcore::Pipeline> _pipeline;
};
}  // namespace whzengine
