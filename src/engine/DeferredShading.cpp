#include "DeferredShading.h"

#include "OffscreenPass.h"

namespace whzengine {
void DeferredShading::initOffscreen(whzcore::Context& context,
                                    const std::string& directory, VkFormat output,
                                    VkFormat depth) {
  _offscreen = std::make_shared<OffscreenPass>(context);
  using B = OffscreenPass::Binding;
  std::vector<B> bindings;
  for (uint32_t i = 0; i < 6; ++i)
    bindings.push_back(
        {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT});
  bindings.push_back({6, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT});
  bindings.push_back({7, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT});
  _offscreen->Init(directory + "/gbuffer.slang", directory + "/gbuffer.slang",
                   {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT,
                    VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT,
                    VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32_SFLOAT,
                    VK_FORMAT_R32_SINT, VK_FORMAT_R32_SINT},
                   depth, bindings, 96, true);
}
}  // namespace whzengine
