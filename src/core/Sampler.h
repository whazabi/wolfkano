#pragma once

#include <string>

#include "Context.h"
#include "Utils.h"

namespace whzcore {

class Sampler final {
 public:
  explicit Sampler(const Context& ctx, VkFilter minFilter, VkFilter magFilter,
                   VkSamplerAddressMode addressModeU, VkSamplerAddressMode addressModeV,
                   VkSamplerAddressMode addressModeW, float maxLod,
                   const std::string& name = "");
  explicit Sampler(const Context& ctx, VkFilter minFilter, VkFilter magFilter,
                   VkSamplerAddressMode addressModeU, VkSamplerAddressMode addressModeV,
                   VkSamplerAddressMode addressModeW, float maxLod, bool compareEnable,
                   VkCompareOp compareOp, const std::string& name = "");

  ~Sampler();

  VkSampler vkSampler() const { return _vkSampler; }

 private:
  const VolkDeviceTable* _dispatch = nullptr;
  VkDevice _device = VK_NULL_HANDLE;
  VkSampler _vkSampler = VK_NULL_HANDLE;
};

}  // namespace whzcore