#include "ShaderModule.h"

#include <stdexcept>

#include "Context.h"
#include "Utils.h"

namespace whzcore {

ShaderModule::ShaderModule(const Context* ctx, std::span<const uint32_t> spirv,
                           ShaderInterface interface)
    : _context(ctx), _interface(std::move(interface)) {
  if (spirv.empty()) throw std::invalid_argument("Empty SPIR-V for " + entryPoint());
  if (entryPoint().empty()) throw std::invalid_argument("Shader interface requires an entry point");

  const VkShaderModuleCreateInfo createInfo = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = spirv.size_bytes(),
      .pCode = spirv.data(),
  };
  VK_CHECK(_context->vk().vkCreateShaderModule(_context->device(), &createInfo, nullptr,
                                               &_vkShaderModule));
  _context->setVkObjectName(_vkShaderModule, VK_OBJECT_TYPE_SHADER_MODULE,
                            "Shader Module: " + entryPoint());
}

ShaderModule::~ShaderModule() {
  _context->vk().vkDestroyShaderModule(_context->device(), _vkShaderModule, nullptr);
}

}  // namespace whzcore
