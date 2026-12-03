#pragma once

#include <MaterialXGenShader/GenUserData.h>
#include <MaterialXGenSlang/SlangShaderGenerator.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace whzengine::material {

// Vertex data a material can read (WolfiVertexData in material_prelude.slang).
enum class VertexSlot { Texcoord0, Texcoord1, Color0 };

// A primvar a generated shader reads, and the slot that provides it. primvar
// is empty for texcoord and geomcolor nodes, which name the slot directly.
struct PrimvarBinding {
  std::string primvar;
  VertexSlot slot;
  bool operator==(const PrimvarBinding&) const = default;
};

// A field of a material's parameter block: one published input of the
// material's graph. MaterialX type names; filenames are SamplerTexture2D
// (image index, sampler index).
struct ParameterField {
  std::string name;  // Variable in the generated code
  std::string type;
  uint32_t offset = 0;
  uint32_t size = 0;
  std::string path;  // Input in the normalized document, e.g. "n3/file"
};

// Per-generation exchange between MaterialGenerator and the generator: the
// primvar table in, the parameter layout, vertex data and warnings out.
class WolfiGenData : public MaterialX::GenUserData {
 public:
  static constexpr const char* kName = "wolfi";
  std::map<std::string, VertexSlot> primvarSlots;
  std::vector<ParameterField> fields;
  std::vector<MaterialX::ValuePtr> values;  // Per field; null for the type's default
  uint32_t parameterBytes = 0;
  std::vector<PrimvarBinding> primvars;
  std::vector<std::string> warnings;
};

// MaterialX's Slang generator retargeted to Wolfi's G-buffer (target
// genwolfi, inheriting genslang). It generates only the pixel stage's pattern
// graph: the surface shader nodes are Wolfi's (material_surfaces.slang) and
// fill a WolfiSurface instead of evaluating closures, and there is no lighting.
// The output is a material module body for material_prelude.slang: every
// published input is a static global that wolfiLoadParams reads from the
// material record, so values never appear in the source.
// Push a WolfiGenData under WolfiGenData::kName before generating.
class WolfiShaderGenerator : public MaterialX::SlangShaderGenerator {
 public:
  static const std::string TARGET;
  // Part of every generated shader, and so of its key: bump it whenever the
  // generated code changes for the same input.
  static const std::string VERSION;
  // material_prelude.slang's WOLFI_PRELUDE_VERSION this generator expects.
  static constexpr int kPreludeVersion = 2;

  explicit WolfiShaderGenerator(MaterialX::TypeSystemPtr typeSystem);
  static MaterialX::ShaderGeneratorPtr create() {
    return std::make_shared<WolfiShaderGenerator>(MaterialX::TypeSystem::create());
  }

  const std::string& getTarget() const override { return TARGET; }
  const std::string& getVersion() const override { return VERSION; }
  MaterialX::ShaderPtr generate(const std::string& name, MaterialX::ElementPtr element,
                                MaterialX::GenContext& context) const override;

 protected:
  bool requiresLighting(const MaterialX::ShaderGraph&) const override { return false; }
  void emitPixelStage(const MaterialX::ShaderGraph& graph, MaterialX::GenContext& context,
                      MaterialX::ShaderStage& stage) const override;
};

}  // namespace whzengine::material
