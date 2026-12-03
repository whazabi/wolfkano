#include "ShaderModule.h"

#include <iostream>
#include <stdexcept>

#include "Context.h"
#include "ShaderCompiler.h"
#include "Utils.h"

namespace whzcore {

ShaderModule::ShaderModule(const Context* ctx, slang::ISession& session,
                           const std::string& filePath, VkShaderStageFlagBits stages,
                           const std::string& entryPointName)
    : _context(ctx), _vkStageFlags(stages), _entryPoint(entryPointName) {
  Slang::ComPtr<slang::IBlob> diagnostic;
  auto module = session.loadModule(filePath.c_str(), diagnostic.writeRef());
  const std::string message =
      diagnostic ? static_cast<const char*>(diagnostic->getBufferPointer()) : "";
  if (!module)
    throw std::runtime_error("Slang load failed: " + filePath + " [" + entryPointName +
                             "]\n" + message);
  if (!message.empty()) std::cerr << message << std::endl;
  create(linkSlangEntryPoint(session, *module, entryPointName, filePath));
}

ShaderModule::ShaderModule(const Context* ctx, std::span<const uint32_t> spirv,
                           VkShaderStageFlagBits stages, const std::string& entryPointName)
    : _context(ctx), _vkStageFlags(stages), _entryPoint(entryPointName) {
  if (spirv.empty()) throw std::invalid_argument("Empty SPIR-V for " + entryPointName);
  create(spirv);
}

void ShaderModule::create(std::span<const uint32_t> spirv) {
  const VkShaderModuleCreateInfo createInfo = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = spirv.size_bytes(),
      .pCode = spirv.data(),
  };
  VK_CHECK(_context->vk().vkCreateShaderModule(_context->device(), &createInfo, nullptr,
                                               &_vkShaderModule));
  _context->setVkObjectName(_vkShaderModule, VK_OBJECT_TYPE_SHADER_MODULE,
                            "Shader Module: " + _entryPoint);
}

ShaderModule::~ShaderModule() {
  _context->vk().vkDestroyShaderModule(_context->device(), _vkShaderModule, nullptr);
}

}  // namespace whzcore
