#pragma once

#include <MaterialXCore/Document.h>
#include <MaterialXGenShader/GenContext.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "engine/material/MaterialLibrary.h"
#include "engine/material/WolfiShaderGenerator.h"

namespace whzengine::material {

// The parameter block of a generated shader: its published inputs, in the
// order wolfiLoadParams reads them. size is a multiple of 16 (record
// alignment, kMaterialRecordAlignment in MeshData.h).
struct MaterialLayout {
  std::vector<ParameterField> fields;
  uint32_t size = 0;
};

// A generated G-buffer material shader, shared by every material with the same
// graph shape: values live in the parameter block, so the source depends only
// on node types, connections and the attributes that change code (color
// spaces, units, primvar names).
struct MaterialShader {
  uint64_t key = 0;    // ShaderKey(source)
  std::string source;  // Material module body (WolfiShaderGenerator)
  MaterialLayout layout;
};

// A texture input: the planner writes the image's batch-local index at
// offset; the sampler-table index at offset + 4 is already in the block.
struct TextureBinding {
  uint32_t offset = 0;
  std::string file;        // Resolved file name
  std::string colorspace;  // The shader converts it: upload the texels unconverted
  uint32_t sampler = 0;    // SamplerIndex (SamplerIndex.h)
};

// One material: its shader and the values for its parameter block.
struct MaterialInstance {
  std::shared_ptr<const MaterialShader> shader;
  std::vector<std::byte> params;  // shader->layout.size bytes; texture images -1
  std::vector<TextureBinding> textures;
  std::vector<PrimvarBinding> primvars;
  std::vector<std::string> warnings;
  // The surface may be partly transparent: an opacity input (opacity,
  // geometry_opacity, glTF's alpha_mode) of it or of a mixed surface is
  // connected or not at its opaque default. Shadow maps evaluate the
  // opacity of masked materials and draw the others opaque.
  bool masked = false;
  // The surface may transmit light: a transmission input (transmission,
  // transmission_weight) of it or of a mixed surface is connected or above
  // zero. Transmissive materials are drawn after opaque lighting, over the lit
  // scene behind them.
  bool transmissive = false;
};

// Primvar names read from the vertex slots: common UV set and color names.
std::map<std::string, VertexSlot> DefaultPrimvarSlots();

struct GenerateOptions {
  std::map<std::string, VertexSlot> primvarSlots = DefaultPrimvarSlots();
};

// Stable 64-bit FNV-1a hash of generated source.
uint64_t ShaderKey(std::string_view source);

// A canonical copy of the graph behind element (a surfacematerial node or a
// surface shader node) in a new document over the library: only the nodes
// the surface shader depends on, flattened out of node graphs, named n0, n1,
// ... in a depth-first walk from the surface shader (n0) over inputs sorted by
// name. Copies of a material that differ only in names, layout into node
// graphs or values normalize to the same structure. Throws
// std::runtime_error for unresolvable connections.
MaterialX::DocumentPtr NormalizeMaterial(const MaterialX::ElementPtr& element,
                                         const MaterialLibrary& library);

// Generates Wolfi G-buffer shaders for MaterialX materials (genwolfi). Not
// thread-safe: give each thread its own generator; they can share the
// library.
class MaterialGenerator {
 public:
  explicit MaterialGenerator(std::shared_ptr<const MaterialLibrary> library,
                             GenerateOptions options = {});
  ~MaterialGenerator();
  MaterialGenerator(const MaterialGenerator&) = delete;
  MaterialGenerator& operator=(const MaterialGenerator&) = delete;

  // element: a surfacematerial node or a surface shader node. Throws
  // std::runtime_error when the material cannot be generated.
  MaterialInstance Generate(const MaterialX::ElementPtr& element);

 private:
  std::shared_ptr<const MaterialLibrary> _library;
  GenerateOptions _options;
  std::unique_ptr<MaterialX::GenContext> _context;
};

// The complete G-buffer fragment module of a generated shader: its source,
// then gbuffer_material.slang's entry points. Compile it with the engine
// shader directory on the include path; gbuffer.slang supplies the vertex
// stage.
std::string GBufferModuleSource(const MaterialShader& shader);

}  // namespace whzengine::material
