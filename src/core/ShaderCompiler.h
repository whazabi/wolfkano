#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "SlangInclude.h"

namespace whzcore {

// Creates a session with the options every engine shader is compiled with
// (SPIR-V 1.3 emitted directly, row-major matrices, entry-point names kept).
// Shared by Context::createShaderModule and ShaderCompiler so file-based and
// generated shaders cannot drift apart.
Slang::ComPtr<slang::ISession> createSlangSession(
    slang::IGlobalSession& global, const std::vector<std::string>& searchPaths);

// Composes module + entry point, links, and returns SPIR-V words. Throws
// std::runtime_error with Slang's diagnostics; label names the shader in it.
std::vector<uint32_t> linkSlangEntryPoint(slang::ISession& session, slang::IModule& module,
                                          const std::string& entryPoint,
                                          const std::string& label);

// The Slang build's tag (version), for caches of compiled code.
std::string SlangBuildTag();

// Compiles Slang source text (e.g. generated MaterialX material shaders) to
// SPIR-V. Needs no Vulkan device; pass the words to
// Context::createShaderModule. Owns its own global session because Slang
// global sessions are not thread-safe: give every compile thread its own
// ShaderCompiler instead of sharing one or Context's.
class ShaderCompiler final {
 public:
  // searchPaths resolve #include and import in the compiled source, usually
  // the engine shader directory.
  explicit ShaderCompiler(std::vector<std::string> searchPaths);
  ShaderCompiler(const ShaderCompiler&) = delete;
  ShaderCompiler& operator=(const ShaderCompiler&) = delete;

  // Each call uses a fresh session, so module names never collide with
  // earlier compiles and nothing accumulates across materials. moduleName
  // only labels diagnostics and the virtual file path.
  std::vector<uint32_t> compile(const std::string& moduleName, const std::string& source,
                                const std::string& entryPoint);
  // Several entry points of one module, parsed and checked once; the SPIR-V
  // of each, in entryPoints order.
  std::vector<std::vector<uint32_t>> compile(const std::string& moduleName,
                                             const std::string& source,
                                             const std::vector<std::string>& entryPoints);

 private:
  Slang::ComPtr<slang::IGlobalSession> _global;
  std::vector<std::string> _searchPaths;
};

}  // namespace whzcore
