#pragma once

#include <cstdint>
#include <span>
#include <string>

#include "ShaderInterface.h"

namespace whzcore {

class Context;

class ShaderModule final {
 public:
  ShaderModule(const ShaderModule&) = delete;
  ShaderModule& operator=(const ShaderModule&) = delete;
  ShaderModule(const Context* ctx, std::span<const uint32_t> spirv, ShaderInterface interface);
  ~ShaderModule();

  VkShaderModule vkShaderModule() const { return _vkShaderModule; }
  VkShaderStageFlagBits vkShaderStageFlags() const { return _interface.stage; }
  const std::string& entryPoint() const { return _interface.entryPoint; }
  const ShaderInterface& interface() const { return _interface; }

 private:
  const Context* _context = nullptr;
  VkShaderModule _vkShaderModule = VK_NULL_HANDLE;
  ShaderInterface _interface;
};

}  // namespace whzcore
