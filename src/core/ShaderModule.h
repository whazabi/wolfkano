#pragma once

#include <glslang/Public/ShaderLang.h>
#include <slang-com-helper.h>
#include <slang-com-ptr.h>
#include <slang.h>

#include <string>

#include "Context.h"
#include "Utils.h"

namespace whzcore {

class Context;
namespace {
class CustomIncluder final : public glslang::TShader::Includer {
 public:
  explicit CustomIncluder(const std::string& shaderDir) : _shaderDirectory(shaderDir) {}
  ~CustomIncluder() = default;

  IncludeResult* includeSystem(const char* headerName, const char* includerName,
                               size_t inclusionDepth) override {
    // Until now no system include paths supported
    return nullptr;
  }

  IncludeResult* includeLocal(const char* headerName, const char* includerName,
                              size_t inclusionDepth) override;

  void releaseInclude(IncludeResult* result) override;

 private:
  std::string _shaderDirectory;
};
}  // namespace
class ShaderModule final {
 public:
  explicit ShaderModule(const Context* ctx, const std::string& filePath,
                        const std::string& entryPoint, VkShaderStageFlagBits stages,
                        const std::string& name);
  explicit ShaderModule(const Context* ctx, const std::vector<char>& data,
                        const std::string& entryPoint, VkShaderStageFlagBits stages,
                        const std::string& name);
  explicit ShaderModule(const Context* ctx, const std::string& filePath,
                        VkShaderStageFlagBits stages, const std::string& name);
  explicit ShaderModule(const Context* ctx, Slang::ComPtr<slang::ISession> slangSession,
                        const std::string& filePath, VkShaderStageFlagBits stages,
                        const std::string& name);

  ~ShaderModule();

  VkShaderModule vkShaderModule() const { return _vkShaderModule; }

  VkShaderStageFlagBits vkShaderStageFlags() const { return _vkStageFlags; }

  const std::string& entryPoint() const { return _entryPoint; }

 private:
  EShLanguage shaderStageFromFileName(const char* fileName);

  std::vector<char> glslToSpirV(const std::vector<char>& data, EShLanguage shaderStage,
                                const std::string& shaderDir, const char* entryPoint);

  void printShader(const std::vector<char>& data);
  void createShader(const std::string& filePath, const std::string& entryPoint,
                    const std::string& name);
  void createShader(Slang::ComPtr<slang::ISession> slangSession,
                    const std::string& filePath, const std::string& entryPoint,
                    const std::string& name);
  void createShader(const std::vector<char>& spirv, const std::string& entryPoint,
                    const std::string& name);

  const Context* _context = nullptr;
  VkShaderModule _vkShaderModule = VK_NULL_HANDLE;
  VkShaderStageFlagBits _vkStageFlags;
  std::string _entryPoint;
};
}  // namespace whzcore