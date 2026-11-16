#include "ShaderModule.h"

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/SPIRV/GlslangToSpv.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "Context.h"
#include "Utils.h"

namespace whzcore {

namespace {
glslang::TShader::Includer::IncludeResult* CustomIncluder::includeLocal(
    const char* headerName, const char* includerName, size_t inclusionDepth) {
  std::string fullPath = _shaderDirectory + "/" + headerName;
  std::ifstream fileStream(fullPath, std::ios::in);
  if (!fileStream.is_open()) {
    std::string errMsg = "Failed to open include file: ";
    errMsg.append(headerName);
    return nullptr;
  }

  std::stringstream fileContent;
  fileContent << fileStream.rdbuf();
  fileStream.close();

  char* content = new char[fileContent.str().length() + 1];
  strncpy(content, fileContent.str().c_str(), fileContent.str().length());
  content[fileContent.str().length()] = '\0';

  return new IncludeResult(headerName, content, fileContent.str().length(), nullptr);
}

void CustomIncluder::releaseInclude(IncludeResult* result) {
  if (result) {
    delete[] result->headerData;
    delete result;
  }
}

}  // namespace

ShaderModule::ShaderModule(const Context* ctx, const std::string& filePath,
                           const std::string& entryPoint, VkShaderStageFlagBits stages,
                           const std::string& name)
    : _context(ctx), _entryPoint(entryPoint), _vkStageFlags(stages) {
  createShader(filePath, _entryPoint, name);
}

ShaderModule::ShaderModule(const Context* ctx, const std::vector<char>& data,
                           const std::string& entryPoint, VkShaderStageFlagBits stages,
                           const std::string& name)
    : _context(ctx), _entryPoint(entryPoint), _vkStageFlags(stages) {
  createShader(data, _entryPoint, name);
}

ShaderModule::ShaderModule(const Context* ctx, const std::string& filePath,
                           VkShaderStageFlagBits stages, const std::string& name)
    : ShaderModule(ctx, filePath, "main", stages, name) {}

ShaderModule::ShaderModule(const Context* ctx,
                           Slang::ComPtr<slang::ISession> slangSession,
                           const std::string& filePath, VkShaderStageFlagBits stages,
                           const std::string& entryPoint)
    : _context(ctx), _entryPoint(entryPoint), _vkStageFlags(stages) {
  createShader(slangSession, filePath, _entryPoint, entryPoint);
}

ShaderModule::~ShaderModule() {
  _context->vk().vkDestroyShaderModule(_context->device(), _vkShaderModule, nullptr);
}

static constexpr uint32_t MAX_RESOURCES_COUNT = 1000;

EShLanguage ShaderModule::shaderStageFromFileName(const char* fileName) {
  if (utils::endsWith(fileName, ".vert")) {
    return EShLangVertex;
  } else if (utils::endsWith(fileName, ".frag")) {
    return EShLangFragment;
  } else if (utils::endsWith(fileName, ".comp")) {
    return EShLangCompute;
  } else {
    ASSERT(false, "Add new clause for GLSL stage");
  }

  return EShLangVertex;
}

std::string removeUnnecessaryLines(const std::string& str) {
  std::istringstream iss(str);
  std::ostringstream oss;
  std::string line;

  while (std::getline(iss, line)) {
    if (line != "#extension GL_GOOGLE_include_directive : require" &&
        line.substr(0, 5) != "#line") {
      oss << line << '\n';
    }
  }
  return oss.str();
}

std::vector<char> ShaderModule::glslToSpirV(const std::vector<char>& data,
                                            EShLanguage shaderStage,
                                            const std::string& shaderDir,
                                            const char* entryPoint) {
  static bool glslangInitialized = false;

  if (!glslangInitialized) {
    glslang::InitializeProcess();
    glslangInitialized = true;
  }

  glslang::TShader tshader(shaderStage);
  const char* glslCStr = data.data();
  tshader.setStrings(&glslCStr, 1);

  glslang::EshTargetClientVersion clientVersion = glslang::EShTargetVulkan_1_1;
  glslang::EShTargetLanguageVersion languageVersion = glslang::EShTargetSpv_1_3;

  tshader.setEnvInput(glslang::EShSourceGlsl, shaderStage, glslang::EShClientVulkan, 460);
  tshader.setEnvClient(glslang::EShClientVulkan, clientVersion);
  tshader.setEnvTarget(glslang::EShTargetSpv, languageVersion);
  tshader.setEntryPoint(entryPoint);
  tshader.setSourceEntryPoint(entryPoint);

  const TBuiltInResource* resources = GetDefaultResources();
  const EShMessages messages = static_cast<EShMessages>(
      EShMsgDefault | EShMsgSpvRules | EShMsgVulkanRules | EShMsgDebugInfo);
  CustomIncluder includer(shaderDir);
  std::string preprocessGLSL;
  if (!tshader.preprocess(resources, 460, ENoProfile, false, false, messages,
                          &preprocessGLSL, includer)) {
    std::cout << "Preprocessing failed for shader: " << std::endl;
    printShader(data);
    std::cout << "\n" << tshader.getInfoLog() << std::endl;
    std::cout << tshader.getInfoDebugLog() << std::endl;
    ASSERT(false, "Error occured");
    return std::vector<char>();
  }

  preprocessGLSL = removeUnnecessaryLines(preprocessGLSL);

  const char* preprocessGLSLStr = preprocessGLSL.c_str();
  tshader.setStrings(&preprocessGLSLStr, 1);

  if (!tshader.parse(resources, 460, false, messages)) {
    std::cout << "Parsing failed for shader: " << std::endl;
    printShader(data);
    std::cout << std::endl << tshader.getInfoLog() << std::endl;
    std::cout << tshader.getInfoDebugLog() << std::endl;
    ASSERT(false, "Parse failed");
    return std::vector<char>();
  }

  glslang::SpvOptions spvOptions;

#ifdef _DEBUG
  tshader.setDebugInfo(true);
  spvOptions.generateDebugInfo = true;
  spvOptions.disableOptimizer = true;
  spvOptions.optimizeSize = false;
  spvOptions.stripDebugInfo = false;
#else
  spvOptions.optimizeSize = true;
  spvOptions.optimizeSize = true;
  spvOptions.stripDebugInfo = true;
#endif
  glslang::TProgram program;
  program.addShader(&tshader);
  if (!program.link(messages)) {
    std::cout << "Linking failed for shader: " << std::endl;
    std::cout << program.getInfoLog() << std::endl;
    std::cout << program.getInfoDebugLog() << std::endl;
    ASSERT(false, "Linking failed");
  }

  std::vector<uint32_t> sprivData;
  spv::SpvBuildLogger spvLogger;
  glslang::GlslangToSpv(*program.getIntermediate(shaderStage), sprivData, &spvLogger,
                        &spvOptions);
  std::vector<char> byteCode;
  byteCode.resize(sprivData.size() * (sizeof(uint32_t) / sizeof(char)));
  std::memcpy(byteCode.data(), sprivData.data(), byteCode.size());

  return byteCode;
}

void ShaderModule::printShader(const std::vector<char>& data) {
  uint32_t numLines = std::count(data.begin(), data.end(), '\n');
  const uint32_t maxNumSpaces = static_cast<uint32_t>(std::log10(numLines)) + 1;

  uint32_t currentLine = 1;
  std::cout << currentLine;
  const auto numSpaces = maxNumSpaces - static_cast<uint32_t>(std::log10(numLines) - 1);
  for (uint32_t i = 0; i < numSpaces; ++i) {
    std::cout << ' ';
  }
  for (char c : data) {
    std::cout << c;
    if (c == '\n') {
      ++currentLine;
      std::cout << currentLine;

      const auto numSpaces =
          maxNumSpaces - static_cast<uint32_t>(std::log10(numLines) - 1);
      for (uint32_t i = 0; i < numSpaces; ++i) {
        std::cout << ' ';
      }
    }
  }
}

void ShaderModule::createShader(const std::string& filePath,
                                const std::string& entryPoint, const std::string& name) {
  std::vector<char> spirv;
  const bool isBinary = utils::endsWith(filePath.c_str(), ".spv");
  std::vector<char> fileData = utils::readFile(filePath, isBinary);
  std::filesystem::path file(filePath);
  if (isBinary) {
    spirv = std::move(fileData);
  } else {
    spirv = glslToSpirV(fileData, shaderStageFromFileName(filePath.c_str()),
                        file.parent_path().string(), entryPoint.c_str());
  }

  createShader(spirv, entryPoint, name);
}

void ShaderModule::createShader(Slang::ComPtr<slang::ISession> slangSession,
                                const std::string& filePath,
                                const std::string& entryPointName,
                                const std::string& name) {
  slang::IModule* module = nullptr;
  {
    Slang::ComPtr<slang::IBlob> diagnosticBlob;
    module = slangSession->loadModule(filePath.c_str(), diagnosticBlob.writeRef());
    if (diagnosticBlob != nullptr) {
      std::cerr << static_cast<const char*>(diagnosticBlob->getBufferPointer())
                << std::endl;
    }
    if (!module) ASSERT(false, "Failed to load module");
  }

  Slang::ComPtr<slang::IEntryPoint> entryPoint;
  module->findEntryPointByName(entryPointName.c_str(), entryPoint.writeRef());

  std::vector<slang::IComponentType*> componentTypes;
  componentTypes.push_back(module);
  componentTypes.push_back(entryPoint);

  Slang::ComPtr<slang::IComponentType> program;
  {
    Slang::ComPtr<slang::IBlob> diagnosticBlob;
    SlangResult result = slangSession->createCompositeComponentType(
        componentTypes.data(), componentTypes.size(), program.writeRef(),
        diagnosticBlob.writeRef());
    if (diagnosticBlob != nullptr) {
      std::cerr << static_cast<const char*>(diagnosticBlob->getBufferPointer())
                << std::endl;
    }
    if (SLANG_FAILED(result)) ASSERT(false, "Failed to create composite component type");
  }

  Slang::ComPtr<slang::IBlob> spirvCode;
  {
    Slang::ComPtr<slang::IBlob> diagnosticBlob;
    SlangResult result =
        program->getEntryPointCode(0, 0, spirvCode.writeRef(), diagnosticBlob.writeRef());
    if (diagnosticBlob != nullptr) {
      std::cerr << static_cast<const char*>(diagnosticBlob->getBufferPointer())
                << std::endl;
    }
    if (SLANG_FAILED(result)) ASSERT(false, "Failed to get entry point code");
  }

  const VkShaderModuleCreateInfo createInfo = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = spirvCode->getBufferSize(),
      .pCode = static_cast<const uint32_t*>(spirvCode->getBufferPointer()),
  };

  VK_CHECK(_context->vk().vkCreateShaderModule(_context->device(), &createInfo, nullptr,
                                               &_vkShaderModule));
  _context->setVkObjectName(_vkShaderModule, VK_OBJECT_TYPE_SHADER_MODULE,
                            "Shader Module: " + name);
}

void ShaderModule::createShader(const std::vector<char>& spirv,
                                const std::string& entryPoint, const std::string& name) {
  const VkShaderModuleCreateInfo createInfo = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = spirv.size(),
      .pCode = reinterpret_cast<const uint32_t*>(spirv.data()),
  };

  VK_CHECK(_context->vk().vkCreateShaderModule(_context->device(), &createInfo, nullptr,
                                               &_vkShaderModule));
  _context->setVkObjectName(_vkShaderModule, VK_OBJECT_TYPE_SHADER_MODULE,
                            "Shader Module: " + name);
}

}  // namespace whzcore
