#include "BrdfLut.h"

namespace whzengine {
void BrdfLut::init(whzcore::Context& context, const std::string& shaderDirectory) {
  _context = &context;
  constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
  const auto shader =
      context.createShaderModule(shaderDirectory + "/brdf_lut.slang", compute, "main");
  _pipeline = context.createComputePipeline({
      .sets = {{0, {{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute}}}},
      .computeShader = shader,
  });
  _texture =
      context.createTexture(VK_IMAGE_TYPE_2D, format, 0,
                            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                            {size, size, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  _sampler = context.createSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR,
                                   VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                   VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                   VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0, "BRDF LUT");
  _set = _pipeline->allocateDescriptorSet(0);
  _pipeline->updateImageDescriptor(_set, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, *_texture,
                                   VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
}

void BrdfLut::record(VkCommandBuffer cmd) {
  _texture->transitionImageLayout(cmd, VK_IMAGE_LAYOUT_GENERAL);
  _pipeline->bind(cmd);
  _pipeline->bindDescriptorSets(cmd, std::span(&_set, 1));
  _context->vk().vkCmdDispatch(cmd, (size + 7) / 8, (size + 7) / 8, 1);
  _texture->transitionImageLayout(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}
}  // namespace whzengine
