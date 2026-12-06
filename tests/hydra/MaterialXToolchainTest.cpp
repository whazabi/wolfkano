// M0 of materialx-implementation-plan.md: checks that the MaterialX toolchain
// works end to end before any renderer code depends on it. It loads the
// staged libraries, generates stock MaterialX Slang shaders for the example
// materials, and compiles both stages to SPIR-V with the Slang runtime the
// engine uses. CPU only: no Vulkan device is needed.
#include <slang-com-ptr.h>
#include <slang.h>

#include <MaterialXFormat/XmlIo.h>
#include <MaterialXGenShader/GenContext.h>
#include <MaterialXGenShader/Shader.h>
#include <MaterialXGenShader/Util.h>
#include <MaterialXGenSlang/SlangShaderGenerator.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "engine/material/MaterialLibrary.h"

namespace fs = std::filesystem;
namespace mx = MaterialX;
using whzengine::material::MaterialLibrary;

namespace {
int failures = 0;
void Fail(const std::string& message) {
  std::cerr << "FAIL: " << message << "\n";
  ++failures;
}

// Compiles one generated stage the way Context::createShaderModule does
// (SPIR-V 1.3, emitted directly), from source text instead of a file.
bool CompileStage(slang::IGlobalSession& global, const std::string& name,
                  const std::string& source, const char* entry, std::string* log) {
  slang::TargetDesc target{};
  target.format = SLANG_SPIRV;
  target.profile = global.findProfile("spirv_1_3");
  target.flags = SLANG_TARGET_FLAG_GENERATE_SPIRV_DIRECTLY;
  slang::SessionDesc desc{};
  desc.targets = &target;
  desc.targetCount = 1;
  Slang::ComPtr<slang::ISession> session;
  if (SLANG_FAILED(global.createSession(desc, session.writeRef()))) {
    *log = "cannot create Slang session";
    return false;
  }
  Slang::ComPtr<slang::IBlob> diagnostics;
  auto append = [&] {
    if (diagnostics) *log += static_cast<const char*>(diagnostics->getBufferPointer());
  };
  slang::IModule* module = session->loadModuleFromSourceString(
      name.c_str(), (name + ".slang").c_str(), source.c_str(), diagnostics.writeRef());
  append();
  if (!module) return false;
  Slang::ComPtr<slang::IEntryPoint> entryPoint;
  if (SLANG_FAILED(module->findEntryPointByName(entry, entryPoint.writeRef()))) {
    *log += std::string("no entry point ") + entry;
    return false;
  }
  slang::IComponentType* parts[] = {module, entryPoint};
  Slang::ComPtr<slang::IComponentType> program, linked;
  Slang::ComPtr<slang::IBlob> code;
  if (SLANG_FAILED(session->createCompositeComponentType(parts, 2, program.writeRef(),
                                                         diagnostics.writeRef())) ||
      SLANG_FAILED(program->link(linked.writeRef(), diagnostics.writeRef())) ||
      SLANG_FAILED(linked->getEntryPointCode(0, 0, code.writeRef(), diagnostics.writeRef()))) {
    append();
    return false;
  }
  return code && code->getBufferSize() > 0;
}

void CheckDefinitions(const MaterialLibrary& library) {
  const auto& defs = library.Definitions();
  for (const char* nodeDef :
       {"ND_standard_surface_surfaceshader", "ND_open_pbr_surface_surfaceshader",
        "ND_gltf_pbr_surfaceshader", "ND_UsdPreviewSurface_surfaceshader",
        "ND_UsdUVTexture_23", "ND_UsdPrimvarReader_vector2",
        "ND_surface_unlit", "ND_mix_surfaceshader", "ND_image_color3"}) {
    if (!defs->getNodeDef(nodeDef)) Fail(std::string("missing node definition ") + nodeDef);
  }
  for (const char* target : {"genglsl", "genslang", "genwolfi"}) {
    if (!defs->getTargetDef(target)) Fail(std::string("missing target ") + target);
  }
  const auto genwolfi = defs->getTargetDef("genwolfi");
  if (genwolfi && genwolfi->getInheritString() != "genslang")
    Fail("genwolfi must inherit genslang");
  if (!defs->getImplementation("IM_image_color3_genslang"))
    Fail("missing genslang implementation of ND_image_color3");
}

void CheckExample(const MaterialLibrary& library, slang::IGlobalSession& global,
                  const fs::path& file, const fs::path& dumpDir) {
  const std::string name = file.stem().string();
  auto document = mx::createDocument();
  try {
    mx::readFromXmlFile(document, file.string());
  } catch (const std::exception& e) {
    return Fail(name + ": cannot read: " + e.what());
  }
  document->setDataLibrary(library.Definitions());
  std::string message;
  if (!document->validate(&message)) return Fail(name + ": invalid: " + message);

  const auto elements = mx::findRenderableElements(document);
  if (elements.empty()) return Fail(name + ": no renderable element");

  mx::GenContext context(mx::SlangShaderGenerator::create());
  library.Configure(context);
  context.getOptions().hwSpecularEnvironmentMethod = mx::SPECULAR_ENVIRONMENT_FIS;
  for (const auto& element : elements) {
    const std::string label = name + "/" + element->getName();
    mx::ShaderPtr shader;
    try {
      shader = context.getShaderGenerator().generate(element->getName(), element, context);
    } catch (const std::exception& e) {
      Fail(label + ": generation failed: " + e.what());
      continue;
    }
    struct Stage {
      const std::string& id;
      const char* entry;
      const char* suffix;
    };
    for (const Stage& stage : {Stage{mx::Stage::VERTEX, "vertexMain", "vert"},
                               Stage{mx::Stage::PIXEL, "fragmentMain", "frag"}}) {
      const std::string& source = shader->getSourceCode(stage.id);
      const std::string module = name + "_" + stage.suffix;
      if (!dumpDir.empty()) std::ofstream(dumpDir / (module + ".slang")) << source;
      std::string log;
      if (!CompileStage(global, module, source, stage.entry, &log))
        Fail(label + " " + stage.suffix + ": Slang compile failed:\n" + log);
      else
        std::cout << "ok " << label << " " << stage.suffix << " (" << source.size()
                  << " bytes)\n";
    }
  }
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: MaterialXToolchainTest LIBRARY_ROOT EXAMPLES_DIR [DUMP_DIR]\n";
    return 2;
  }
  const fs::path root = argv[1], examples = argv[2];
  const fs::path dumpDir = argc > 3 ? fs::path(argv[3]) : fs::path();
  if (!dumpDir.empty()) fs::create_directories(dumpDir);

  std::string error;
  const auto library = MaterialLibrary::Load(root, &error);
  if (!library) {
    std::cerr << "FAIL: " << error << "\n";
    return 1;
  }
  CheckDefinitions(*library);

  Slang::ComPtr<slang::IGlobalSession> global;
  if (SLANG_FAILED(slang::createGlobalSession(global.writeRef()))) {
    std::cerr << "FAIL: cannot initialize Slang\n";
    return 1;
  }
  std::vector<fs::path> files;
  for (const auto& entry : fs::directory_iterator(examples))
    if (entry.path().extension() == ".mtlx") files.push_back(entry.path());
  std::sort(files.begin(), files.end());
  if (files.empty()) Fail("no examples in " + examples.string());
  for (const auto& file : files) CheckExample(*library, *global, file, dumpDir);

  if (failures) {
    std::cerr << failures << " failure(s)\n";
    return 1;
  }
  std::cout << "MaterialX toolchain OK: " << files.size() << " examples\n";
  return 0;
}
