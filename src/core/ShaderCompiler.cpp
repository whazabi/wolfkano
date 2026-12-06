#include "ShaderCompiler.h"

#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace whzcore {
namespace {

void checkSlangResult(SlangResult result, const char* operation, const std::string& label,
                      const std::string& entryPoint, Slang::ComPtr<slang::IBlob>& diagnostic) {
  const char* message = diagnostic ? static_cast<const char*>(diagnostic->getBufferPointer()) : "";
  if (SLANG_FAILED(result))
    throw std::runtime_error("Slang " + std::string(operation) + " failed: " + label +
                             " [" + entryPoint + "]\n" + message);
  if (*message) std::cerr << message << std::endl;
  diagnostic = nullptr;
}

slang::IModule& checkSlangModule(slang::IModule* module, slang::IBlob* diagnostic,
                                 const std::string& label) {
  const char* message = diagnostic ? static_cast<const char*>(diagnostic->getBufferPointer()) : "";
  if (!module) throw std::runtime_error("Slang load failed: " + label + "\n" + message);
  if (*message) std::cerr << message << std::endl;
  return *module;
}

}  // namespace

slang::IModule& loadSlangModule(slang::ISession& session, const std::string& path) {
  Slang::ComPtr<slang::IBlob> diagnostic;
  auto* module = session.loadModule(path.c_str(), diagnostic.writeRef());
  return checkSlangModule(module, diagnostic, path);
}

slang::IModule& loadSlangModule(slang::ISession& session, const std::string& name,
                                const std::string& path, const std::string& source) {
  Slang::ComPtr<slang::IBlob> diagnostic;
  auto* module = session.loadModuleFromSourceString(name.c_str(), path.c_str(), source.c_str(),
                                                    diagnostic.writeRef());
  return checkSlangModule(module, diagnostic, name);
}

Slang::ComPtr<slang::ISession> createSlangSession(
    slang::IGlobalSession& global, const std::vector<std::string>& searchPaths) {
  slang::TargetDesc target{};
  target.format = SLANG_SPIRV;
  target.profile = global.findProfile("spirv_1_3");
  target.flags = SLANG_TARGET_FLAG_GENERATE_SPIRV_DIRECTLY;
  const slang::CompilerOptionEntry options[] = {
      {slang::CompilerOptionName::VulkanUseEntryPointName,
       {slang::CompilerOptionValueKind::Int, 1}},
      {slang::CompilerOptionName::Optimization,
       {slang::CompilerOptionValueKind::Int, SLANG_OPTIMIZATION_LEVEL_DEFAULT}},
  };
  std::vector<const char*> paths;
  for (const auto& path : searchPaths) paths.push_back(path.c_str());
  slang::SessionDesc desc{};
  desc.targets = &target;
  desc.targetCount = 1;
  desc.defaultMatrixLayoutMode = SLANG_MATRIX_LAYOUT_ROW_MAJOR;
  desc.searchPaths = paths.data();
  desc.searchPathCount = SlangInt(paths.size());
  desc.compilerOptionEntries = options;
  desc.compilerOptionEntryCount = std::size(options);
  Slang::ComPtr<slang::ISession> session;
  if (SLANG_FAILED(global.createSession(desc, session.writeRef())))
    throw std::runtime_error("Cannot create Slang session");
  return session;
}

std::string SlangBuildTag() {
  const char* tag = spGetBuildTagString();
  return tag ? tag : "";
}

Slang::ComPtr<slang::IComponentType> linkSlangProgram(slang::ISession& session,
                                                    slang::IModule& module,
                                                    const std::string& entryPointName,
                                                    const std::string& label) {
  Slang::ComPtr<slang::IBlob> diagnostic;
  auto check = [&](SlangResult result, const char* operation) {
    checkSlangResult(result, operation, label, entryPointName, diagnostic);
  };
  Slang::ComPtr<slang::IEntryPoint> entryPoint;
  check(module.findEntryPointByName(entryPointName.c_str(), entryPoint.writeRef()),
        "entry point");
  slang::IComponentType* components[] = {&module, entryPoint};
  Slang::ComPtr<slang::IComponentType> program, linked;
  check(session.createCompositeComponentType(components, 2, program.writeRef(),
                                             diagnostic.writeRef()),
        "compose");
  check(program->link(linked.writeRef(), diagnostic.writeRef()), "link");
  return linked;
}

CompiledEntryPoint linkSlangEntryPoint(slang::ISession& session, slang::IModule& module,
                                       const std::string& entryPointName, const std::string& label) {
  auto linked = linkSlangProgram(session, module, entryPointName, label);
  Slang::ComPtr<slang::IBlob> diagnostic;
  Slang::ComPtr<slang::IBlob> spirv;
  checkSlangResult(linked->getEntryPointCode(0, 0, spirv.writeRef(), diagnostic.writeRef()),
                   "SPIR-V generation", label, entryPointName, diagnostic);
  const auto* words = static_cast<const uint32_t*>(spirv->getBufferPointer());
  CompiledEntryPoint result;
  result.spirv.assign(words, words + spirv->getBufferSize() / sizeof(uint32_t));
  try {
    result.interface = reflectEntryPoint(*linked);
    markPushConstantUse(result.interface, result.spirv);
  } catch (const std::exception& e) {
    throw std::runtime_error(label + " [" + entryPointName + "]: " + e.what());
  }
  return result;
}

ShaderCompiler::ShaderCompiler(std::vector<std::string> searchPaths)
    : _searchPaths(std::move(searchPaths)) {
  if (SLANG_FAILED(slang::createGlobalSession(_global.writeRef())))
    throw std::runtime_error("Cannot initialize Slang");
}

CompiledEntryPoint ShaderCompiler::compile(const std::string& moduleName,
                                          const std::string& source,
                                          const std::string& entryPoint) {
  return std::move(compile(moduleName, source, std::vector<std::string>{entryPoint}).front());
}

std::vector<CompiledEntryPoint> ShaderCompiler::compile(
    const std::string& moduleName, const std::string& source,
    const std::vector<std::string>& entryPoints) {
  auto session = createSlangSession(*_global, _searchPaths);
  // Place the virtual file beside the first search path so relative
  // #include directives resolve as they would for a file there.
  const auto path = _searchPaths.empty()
                        ? std::filesystem::path(moduleName + ".slang")
                        : std::filesystem::path(_searchPaths.front()) / (moduleName + ".slang");
  auto& module = loadSlangModule(*session, moduleName, path.string(), source);
  std::vector<CompiledEntryPoint> compiled;
  compiled.reserve(entryPoints.size());
  for (const auto& entryPoint : entryPoints)
    compiled.push_back(linkSlangEntryPoint(*session, module, entryPoint, moduleName));
  return compiled;
}

}  // namespace whzcore
