#include "LightingPass.h"

#include "OffscreenPass.h"

namespace whzengine {
void LightingPass::initOffscreen(whzcore::Context& context, const std::string& directory,
                                 VkFormat output, VkFormat depth) {
  _offscreen = std::make_shared<OffscreenPass>(context);
  using B = OffscreenPass::Binding;
  std::vector<B> bindings;
  for (uint32_t i = 0; i < 6; ++i)
    bindings.push_back(
        {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT});
  bindings.push_back(
      {7, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT});
  _offscreen->Init(directory + "/fullscreen.vert", directory + "/lighting.frag", {output},
                   VK_FORMAT_UNDEFINED, bindings);
}
}  // namespace whzengine
