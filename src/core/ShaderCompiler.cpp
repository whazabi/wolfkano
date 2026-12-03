#include "ShaderCompiler.h"

#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace whzcore {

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

std::vector<uint32_t> linkSlangEntryPoint(slang::ISession& session, slang::IModule& module,
                                          const std::string& entryPointName,
                                          const std::string& label) {
  Slang::ComPtr<slang::IBlob> diagnostic;
  auto check = [&](SlangResult result, const char* operation) {
    const std::string message =
        diagnostic ? static_cast<const char*>(diagnostic->getBufferPointer()) : "";
    diagnostic = nullptr;
    if (SLANG_FAILED(result))
      throw std::runtime_error("Slang " + std::string(operation) + " failed: " + label +
                               " [" + entryPointName + "]\n" + message);
    if (!message.empty()) std::cerr << message << std::endl;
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
  Slang::ComPtr<slang::IBlob> spirv;
  check(linked->getEntryPointCode(0, 0, spirv.writeRef(), diagnostic.writeRef()),
        "SPIR-V generation");
  const auto* words = static_cast<const uint32_t*>(spirv->getBufferPointer());
  return {words, words + spirv->getBufferSize() / sizeof(uint32_t)};
}

ShaderCompiler::ShaderCompiler(std::vector<std::string> searchPaths)
    : _searchPaths(std::move(searchPaths)) {
  if (SLANG_FAILED(slang::createGlobalSession(_global.writeRef())))
    throw std::runtime_error("Cannot initialize Slang");
}

std::vector<uint32_t> ShaderCompiler::compile(const std::string& moduleName,
                                              const std::string& source,
                                              const std::string& entryPoint) {
  return std::move(compile(moduleName, source, std::vector<std::string>{entryPoint}).front());
}

std::vector<std::vector<uint32_t>> ShaderCompiler::compile(
    const std::string& moduleName, const std::string& source,
    const std::vector<std::string>& entryPoints) {
  auto session = createSlangSession(*_global, _searchPaths);
  // Place the virtual file beside the first search path so relative
  // #include directives resolve as they would for a file there.
  const auto path = _searchPaths.empty()
                        ? std::filesystem::path(moduleName + ".slang")
                        : std::filesystem::path(_searchPaths.front()) / (moduleName + ".slang");
  Slang::ComPtr<slang::IBlob> diagnostic;
  slang::IModule* module = session->loadModuleFromSourceString(
      moduleName.c_str(), path.string().c_str(), source.c_str(), diagnostic.writeRef());
  if (!module)
    throw std::runtime_error(
        "Slang load failed: " + moduleName + "\n" +
        (diagnostic ? static_cast<const char*>(diagnostic->getBufferPointer()) : ""));
  if (diagnostic) std::cerr << static_cast<const char*>(diagnostic->getBufferPointer());
  std::vector<std::vector<uint32_t>> spirv;
  for (const auto& entryPoint : entryPoints)
    spirv.push_back(linkSlangEntryPoint(*session, *module, entryPoint, moduleName));
  return spirv;
}

}  // namespace whzcore
