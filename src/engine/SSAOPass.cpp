#include "SSAOPass.h"

#include "OffscreenPass.h"

namespace whzengine {
void SSAOPass::initOffscreen(whzcore::Context& context, const std::string& directory,
                             VkFormat output, VkFormat depth) {
  _offscreen = std::make_shared<OffscreenPass>(context);
  using B = OffscreenPass::Binding;
  _offscreen->InitCompute(
      directory + "/ssao.slang",
      {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT},
       {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT},
       {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT},
       {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT},
       {4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT}}, 80);
}
}  // namespace whzengine
