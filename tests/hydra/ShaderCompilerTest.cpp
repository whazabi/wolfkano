// M1 of materialx-implementation-plan.md: ShaderCompiler compiles Slang
// source text (as generated for MaterialX materials) without a Vulkan device,
// resolving #include against the engine shader directory.
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "core/ShaderCompiler.h"

namespace {
int failures = 0;
void Check(bool ok, const std::string& message) {
  if (!ok) {
    std::cerr << "FAIL: " << message << "\n";
    ++failures;
  }
}
bool IsSpirv(const std::vector<uint32_t>& words) {
  return words.size() > 5 && words[0] == 0x07230203u;
}

// Reads the material table the way generated G-buffer shaders will.
const char* kSource = R"(
#include "common.slang"
[shader("fragment")]
float4 fragmentMain(nointerpolation int materialIndex : MATERIAL) : SV_Target {
  MaterialHeader m = LoadMaterialHeader(materialIndex);
  return m.baseColor * MATERIAL_SCALE;
}
)";

std::string WithScale(float scale) {
  return "static const float MATERIAL_SCALE = " + std::to_string(scale) + ";\n" + kSource;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: ShaderCompilerTest ENGINE_SHADER_DIR\n";
    return 2;
  }
  const std::string shaders = argv[1];
  whzcore::ShaderCompiler compiler({shaders});

  // Include resolution and SPIR-V output.
  const auto a = compiler.compile("mtl_test", WithScale(1.f), "fragmentMain").spirv;
  Check(IsSpirv(a), "output is not SPIR-V");

  // The same module name with different source must not return the first
  // module from a session cache.
  const auto b = compiler.compile("mtl_test", WithScale(2.f), "fragmentMain").spirv;
  Check(IsSpirv(b) && a != b, "reused module name returned stale code");

  // Errors surface as exceptions with diagnostics, and the compiler stays usable.
  bool threw = false;
  try {
    compiler.compile("mtl_broken", "float4 fragmentMain( {", "fragmentMain");
  } catch (const std::runtime_error& e) {
    threw = std::string(e.what()).find("mtl_broken") != std::string::npos;
  }
  Check(threw, "syntax error did not throw a labelled error");
  Check(IsSpirv(compiler.compile("mtl_after", WithScale(3.f), "fragmentMain").spirv),
        "compiler unusable after an error");

  // One compiler per thread, as MaterialShaderCache will use them.
  std::vector<std::thread> threads;
  std::vector<int> ok(4, 0);
  for (int i = 0; i < 4; ++i)
    threads.emplace_back([&, i] {
      try {
        whzcore::ShaderCompiler local({shaders});
        ok[i] = IsSpirv(local.compile("mtl_thread", WithScale(float(i)), "fragmentMain").spirv);
      } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
      }
    });
  for (auto& t : threads) t.join();
  for (int i = 0; i < 4; ++i) Check(ok[i], "thread " + std::to_string(i) + " failed");

  if (failures) return 1;
  std::cout << "ShaderCompiler OK\n";
  return 0;
}
