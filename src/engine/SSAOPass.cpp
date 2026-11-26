#include "SSAOPass.h"

namespace whzengine {
void SSAOPass::initPipeline(whzcore::Context& context, const std::string& directory,
                            VkFormat output, VkFormat depth) {
  constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
  const auto shader =
      context.createSlangShaderModule(directory + "/ssao.slang", compute, "main");
  _pipeline = context.createComputePipeline({
      .sets = {{0,
                {
                    {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute},
                    {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute},
                    {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute},
                    {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute},
                    {4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, compute},
                }}},
      .computeShader = shader,
      .pushConstants = {{compute, 0, 80}},
      .descriptorSetMode = whzcore::Pipeline::DescriptorSetMode::Recyclable,
  });
}
}  // namespace whzengine
