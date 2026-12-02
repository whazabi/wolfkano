#pragma once

#include <string>

#include "SlangInclude.h"

namespace whzcore {

class Context;

class ShaderModule final {
 public:
  ShaderModule(const ShaderModule&) = delete;
  ShaderModule& operator=(const ShaderModule&) = delete;
  ShaderModule(const Context* ctx, slang::ISession& session, const std::string& filePath,
               VkShaderStageFlagBits stages, const std::string& entryPointName);
  ~ShaderModule();

  VkShaderModule vkShaderModule() const { return _vkShaderModule; }
  VkShaderStageFlagBits vkShaderStageFlags() const { return _vkStageFlags; }
  const std::string& entryPoint() const { return _entryPoint; }

 private:
  friend class Context;

  const Context* _context = nullptr;
  VkShaderModule _vkShaderModule = VK_NULL_HANDLE;
  VkShaderStageFlagBits _vkStageFlags;
  std::string _entryPoint;
};

}  // namespace whzcore
