#include "engine/material/MaterialLibrary.h"

#include <MaterialXFormat/Util.h>
#include <MaterialXGenShader/DefaultColorManagementSystem.h>
#include <MaterialXGenShader/ShaderGenerator.h>
#include <MaterialXGenShader/UnitSystem.h>

#include <exception>

namespace mx = MaterialX;

namespace whzengine::material {

std::shared_ptr<const MaterialLibrary> MaterialLibrary::Load(
    const std::filesystem::path& root, std::string* error) {
  auto fail = [&](std::string message) -> std::shared_ptr<const MaterialLibrary> {
    if (error) *error = std::move(message);
    return nullptr;
  };
  const auto standard = root / kStandardLibraryFolder;
  if (!std::filesystem::is_directory(standard / "targets"))
    return fail("MaterialX standard library not found at " + standard.string());

  auto library = std::make_shared<MaterialLibrary>();
  library->_root = root;
  const mx::FileSearchPath rootPath(root.string());
  mx::FilePathVec folders{mx::FilePath(kStandardLibraryFolder)};
  if (std::filesystem::is_directory(root / kWolfiLibraryFolder))
    folders.emplace_back(kWolfiLibraryFolder);
  try {
    auto document = mx::createDocument();
    // root is searched before MATERIALX_SEARCH_PATH, so the shipped
    // libraries win over any others in the environment.
    if (mx::loadLibraries(folders, rootPath, document).empty())
      return fail("No MaterialX libraries loaded from " + root.string());
    std::string message;
    if (!document->validate(&message))
      return fail("Invalid MaterialX libraries in " + root.string() + ": " + message);
    library->_definitions = document;
  } catch (const std::exception& e) {
    return fail(std::string("Failed to load MaterialX libraries: ") + e.what());
  }
  // Implementation files resolve relative to their .mtlx file; includes in
  // generated code ("libraries/stdlib/...") resolve against these roots.
  library->_sourceSearchPath.append(mx::FilePath(standard.string()));
  library->_sourceSearchPath.append(mx::FilePath(root.string()));
  return library;
}

void MaterialLibrary::Configure(mx::GenContext& context) const {
  auto& generator = context.getShaderGenerator();
  const auto& target = generator.getTarget();
  context.registerSourceCodeSearchPath(_sourceSearchPath);

  auto colors = mx::DefaultColorManagementSystem::create(target);
  colors->loadLibrary(_definitions);
  generator.setColorManagementSystem(colors);

  auto units = mx::UnitSystem::create(target);
  units->loadLibrary(_definitions);
  units->setUnitConverterRegistry(mx::UnitConverterRegistry::create());
  for (const char* type : {"distance", "angle"}) {
    if (auto def = _definitions->getUnitTypeDef(type))
      units->getUnitConverterRegistry()->addUnitConverter(
          def, mx::LinearUnitConverter::create(def));
  }
  generator.setUnitSystem(units);
  if (context.getOptions().targetDistanceUnit.empty())
    context.getOptions().targetDistanceUnit = "meter";

  generator.registerShaderMetadata(_definitions, context);
}

}  // namespace whzengine::material
