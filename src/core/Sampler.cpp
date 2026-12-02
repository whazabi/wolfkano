#include "Sampler.h"

namespace whzcore {

Sampler::Sampler(const Context& ctx, VkFilter minFilter, VkFilter magFilter,
                 VkSamplerAddressMode addressModeU, VkSamplerAddressMode addressModeV,
                 VkSamplerAddressMode addressModeW, float maxLod, const std::string& name)
    : _dispatch(&ctx.vk()), _device(ctx.device()) {
  const VkSamplerCreateInfo samplerInfo = {
      .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
      .magFilter = magFilter,
      .minFilter = minFilter,
      .mipmapMode =
          maxLod > 0 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
      .addressModeU = addressModeU,
      .addressModeV = addressModeV,
      .addressModeW = addressModeW,
      .mipLodBias = 0,
      .anisotropyEnable = VK_FALSE,
      .minLod = 0,
      .maxLod = maxLod,
  };
  VK_CHECK(_dispatch->vkCreateSampler(_device, &samplerInfo, nullptr, &_vkSampler));
  ctx.setVkObjectName(_vkSampler, VK_OBJECT_TYPE_SAMPLER, "Sampler: " + name);
}

Sampler::Sampler(const Context& ctx, VkFilter minFilter, VkFilter magFilter,
                 VkSamplerAddressMode addressModeU, VkSamplerAddressMode addressModeV,
                 VkSamplerAddressMode addressModeW, float maxLod, bool compareEnable,
                 VkCompareOp compareOp, const std::string& name)
    : _dispatch(&ctx.vk()), _device(ctx.device()) {
  const VkSamplerCreateInfo samplerInfo = {
      .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
      .magFilter = magFilter,
      .minFilter = minFilter,
      .mipmapMode =
          maxLod > 0 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
      .addressModeU = addressModeU,
      .addressModeV = addressModeV,
      .addressModeW = addressModeW,
      .mipLodBias = 0,
      .anisotropyEnable = VK_FALSE,
      .compareEnable = compareEnable,
      .compareOp = compareOp,
      .minLod = 0,
      .maxLod = maxLod,
  };
  VK_CHECK(_dispatch->vkCreateSampler(_device, &samplerInfo, nullptr, &_vkSampler));
  ctx.setVkObjectName(_vkSampler, VK_OBJECT_TYPE_SAMPLER, "Sampler: " + name);
}

Sampler::~Sampler() { _dispatch->vkDestroySampler(_device, _vkSampler, nullptr); }

}  // namespace whzcore