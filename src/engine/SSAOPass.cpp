#include "SSAOPass.h"

namespace whzengine {
void SSAOPass::initPipeline(whzcore::Context& context, const std::string& directory) {
  // The layout comes from the shader's reflection.
  _pipeline = whzcore::Pipeline::createCompute(context, {
      .computeShader = context.createShaderModule(directory + "/ssao.slang",
                                                  VK_SHADER_STAGE_COMPUTE_BIT, "main"),
  }, "SSAO");
  _pipeline->requirePushConstants<Constants>();
}
}  // namespace whzengine
