#include "SSAOPass.h"

namespace whzengine {
void SSAOPass::initPipeline(whzcore::Context& context, const std::string& directory) {
  constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
  constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  const auto shader =
      context.createShaderModule(directory + "/ssao.slang", compute, "main");
  _pipeline = context.createComputePipeline({
      .sets = {{0,
                {
                    {0, sampled, 1, compute},  // G-buffer position
                    {1, sampled, 1, compute},  // G-buffer normal
                    {2, storage, 1, compute},  // Bent normal and visibility
                    {3, sampled, 1, compute},  // G-buffer specular (geometric normal XY)
                    {4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, compute},
                    {5, sampled, 1, compute},  // Direct radiance
                    {6, storage, 1, compute},  // Indirect diffuse radiance
                }}},
      .computeShader = shader,
      .pushConstants = {{compute, 0, constantsSize}},
      .descriptorSetMode = whzcore::Pipeline::DescriptorSetMode::Recyclable,
  });
}
}  // namespace whzengine
