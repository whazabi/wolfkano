#include "ShaderModule.h"

#include <iostream>
#include <stdexcept>

#include "Context.h"
#include "Utils.h"

namespace whzcore {

ShaderModule::ShaderModule(const Context* ctx, slang::ISession& session,
                           const std::string& filePath, VkShaderStageFlagBits stages,
                           const std::string& entryPointName)
    : _context(ctx), _vkStageFlags(stages), _entryPoint(entryPointName) {
  auto check = [&](SlangResult result, const char* operation,
                   const Slang::ComPtr<slang::IBlob>& diagnostic) {
    const std::string message =
        diagnostic ? static_cast<const char*>(diagnostic->getBufferPointer()) : "";
    if (SLANG_FAILED(result))
      throw std::runtime_error("Slang " + std::string(operation) + " failed: " +
                               filePath + " [" + entryPointName + "]\n" + message);
    if (!message.empty()) std::cerr << message << std::endl;
  };
  Slang::ComPtr<slang::IBlob> diagnostic;
  auto module = session.loadModule(filePath.c_str(), diagnostic.writeRef());
  check(module ? SLANG_OK : SLANG_FAIL, "load", diagnostic);
  Slang::ComPtr<slang::IEntryPoint> entryPoint;
  check(module->findEntryPointByName(entryPointName.c_str(), entryPoint.writeRef()),
        "entry point", {});
  slang::IComponentType* components[] = {module, entryPoint};
  Slang::ComPtr<slang::IComponentType> program, linked;
  auto result = session.createCompositeComponentType(components, 2, program.writeRef(),
                                                     diagnostic.writeRef());
  check(result, "compose", diagnostic);
  result = program->link(linked.writeRef(), diagnostic.writeRef());
  check(result, "link", diagnostic);
  Slang::ComPtr<slang::IBlob> spirvCode;
  result = linked->getEntryPointCode(0, 0, spirvCode.writeRef(), diagnostic.writeRef());
  check(result, "SPIR-V generation", diagnostic);

  const VkShaderModuleCreateInfo createInfo = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = spirvCode->getBufferSize(),
      .pCode = static_cast<const uint32_t*>(spirvCode->getBufferPointer()),
  };

  VK_CHECK(_context->vk().vkCreateShaderModule(_context->device(), &createInfo, nullptr,
                                               &_vkShaderModule));
  _context->setVkObjectName(_vkShaderModule, VK_OBJECT_TYPE_SHADER_MODULE,
                            "Shader Module: " + entryPointName);
}

ShaderModule::~ShaderModule() {
  _context->vk().vkDestroyShaderModule(_context->device(), _vkShaderModule, nullptr);
}

}  // namespace whzcore
