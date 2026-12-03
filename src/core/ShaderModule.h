#pragma once

#include <cstdint>
#include <span>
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
  // From SPIR-V compiled elsewhere, e.g. by ShaderCompiler on a worker thread.
  ShaderModule(const Context* ctx, std::span<const uint32_t> spirv,
               VkShaderStageFlagBits stages, const std::string& entryPointName);
  ~ShaderModule();

  VkShaderModule vkShaderModule() const { return _vkShaderModule; }
  VkShaderStageFlagBits vkShaderStageFlags() const { return _vkStageFlags; }
  const std::string& entryPoint() const { return _entryPoint; }

 private:
  friend class Context;
  void create(std::span<const uint32_t> spirv);

  const Context* _context = nullptr;
  VkShaderModule _vkShaderModule = VK_NULL_HANDLE;
  VkShaderStageFlagBits _vkStageFlags;
  std::string _entryPoint;
};

}  // namespace whzcore
