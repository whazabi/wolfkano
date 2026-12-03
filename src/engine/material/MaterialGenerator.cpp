#include "engine/material/MaterialGenerator.h"

#include <MaterialXCore/Exception.h>
#include <MaterialXGenShader/GenContext.h>
#include <MaterialXGenShader/Shader.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <stdexcept>

#include "engine/SamplerIndex.h"

namespace mx = MaterialX;

namespace whzengine::material {

std::map<std::string, VertexSlot> DefaultPrimvarSlots() {
  std::map<std::string, VertexSlot> slots;
  for (const char* name : {"st", "st0", "st_0", "uv", "uv0", "UV", "UV0", "UVMap", "UVW", "map1",
                           "texcoord", "texcoord0", "texcoord_0"})
    slots[name] = VertexSlot::Texcoord0;
  for (const char* name : {"st1", "st_1", "uv1", "UV1", "map2", "texcoord1", "texcoord_1"})
    slots[name] = VertexSlot::Texcoord1;
  for (const char* name : {"displayColor", "color", "Cd", "Col", "color0", "color_0"})
    slots[name] = VertexSlot::Color0;
  return slots;
}

uint64_t ShaderKey(std::string_view source) {
  uint64_t hash = 0xcbf29ce484222325ull;
  for (const char c : source) {
    hash ^= static_cast<unsigned char>(c);
    hash *= 0x100000001b3ull;
  }
  return hash;
}

namespace {

constexpr int kMaxDepth = 512;

// What an input reads: a node's output, or the element holding its value.
struct Source {
  mx::NodePtr node;
  std::string output;
  mx::ValueElementPtr value;
};

std::runtime_error Error(const std::string& message) {
  return std::runtime_error("MaterialX material: " + message);
}

Source FollowOutput(const mx::OutputPtr& output, int depth);

// Follows interface names and node graph outputs to the node or value an
// input reads.
Source Resolve(const mx::InputPtr& input, int depth) {
  if (depth > kMaxDepth) throw Error("connection cycle at " + input->getNamePath());
  if (input->hasInterfaceName()) {
    const mx::InputPtr outer = input->getInterfaceInput();
    if (!outer) throw Error("unresolved interface name at " + input->getNamePath());
    return Resolve(outer, depth + 1);
  }
  if (input->hasNodeGraphString() || (input->hasOutputString() && !input->hasNodeName())) {
    const mx::OutputPtr output = input->getConnectedOutput();
    if (!output) throw Error("unresolved node graph output at " + input->getNamePath());
    return FollowOutput(output, depth + 1);
  }
  if (input->hasNodeName()) {
    const mx::NodePtr node = input->getConnectedNode();
    if (!node) throw Error("unresolved node '" + input->getNodeName() + "' at " +
                           input->getNamePath());
    return {node, input->getOutputString(), nullptr};
  }
  return {nullptr, {}, input};
}

Source FollowOutput(const mx::OutputPtr& output, int depth) {
  if (depth > kMaxDepth) throw Error("connection cycle at " + output->getNamePath());
  if (output->hasNodeName()) {
    const mx::NodePtr node = output->getConnectedNode();
    if (!node) throw Error("unresolved node '" + output->getNodeName() + "' at " +
                           output->getNamePath());
    return {node, output->getOutputString(), nullptr};
  }
  if (output->hasNodeGraphString()) {
    const mx::OutputPtr upstream = output->getConnectedOutput();
    if (!upstream || upstream == output)
      throw Error("unresolved node graph output at " + output->getNamePath());
    return FollowOutput(upstream, depth + 1);
  }
  return {nullptr, {}, output};
}

mx::NodePtr SurfaceShader(const mx::ElementPtr& element) {
  mx::NodePtr node = element ? element->asA<mx::Node>() : nullptr;
  if (!node) throw Error("expected a material or surface shader node");
  if (node->getType() == mx::MATERIAL_TYPE_STRING) {
    const mx::InputPtr input = node->getInput(mx::SURFACE_SHADER_TYPE_STRING);
    if (!input) throw Error(node->getName() + " has no surface shader");
    node = Resolve(input, 0).node;
    if (!node) throw Error(element->getName() + " has no surface shader");
  }
  if (node->getType() != mx::SURFACE_SHADER_TYPE_STRING)
    throw Error(node->getName() + " is not a surface shader");
  return node;
}

class Normalizer {
 public:
  explicit Normalizer(mx::DocumentPtr document) : _document(std::move(document)) {}

  std::string Visit(const mx::NodePtr& node, int depth = 0) {
    if (depth > kMaxDepth) throw Error("connection cycle at " + node->getNamePath());
    if (const auto it = _names.find(node.get()); it != _names.end()) return it->second;
    const std::string name = "n" + std::to_string(_names.size());
    _names.emplace(node.get(), name);
    const mx::NodePtr copy = _document->addNode(node->getCategory(), name, node->getType());
    // Only attributes that select the implementation; the rest is UI.
    for (const std::string& attribute :
         {mx::InterfaceElement::NODE_DEF_ATTRIBUTE, mx::InterfaceElement::VERSION_ATTRIBUTE})
      if (node->hasAttribute(attribute)) copy->setAttribute(attribute, node->getAttribute(attribute));

    std::vector<mx::InputPtr> inputs = node->getInputs();
    std::sort(inputs.begin(), inputs.end(),
              [](const auto& a, const auto& b) { return a->getName() < b->getName(); });
    for (const mx::InputPtr& input : inputs) {
      const Source source = Resolve(input, 0);
      if (source.node) {
        const std::string upstream = Visit(source.node, depth + 1);
        const mx::InputPtr in = copy->addInput(input->getName(), input->getType());
        in->setNodeName(upstream);
        if (!source.output.empty()) in->setOutputString(source.output);
        continue;
      }
      if (!source.value || !source.value->hasValueString()) continue;
      const std::string& type = input->getType();
      const mx::InputPtr in = copy->addInput(input->getName(), type);
      in->setValueString(type == mx::FILENAME_TYPE_STRING
                             ? source.value->getResolvedValueString()
                             : source.value->getValueString());
      if (type == "color3" || type == "color4" || type == mx::FILENAME_TYPE_STRING) {
        const std::string& colorspace = source.value->getActiveColorSpace();
        if (!colorspace.empty()) in->setColorSpace(colorspace);
      }
      if (source.value->hasUnit()) in->setUnit(source.value->getUnit());
      if (source.value->hasUnitType()) in->setUnitType(source.value->getUnitType());
    }
    return name;
  }

 private:
  mx::DocumentPtr _document;
  std::map<const mx::Element*, std::string> _names;
};

SamplerAddress AddressMode(const std::string& mode) {
  if (mode == "clamp") return SamplerAddress::Clamp;
  if (mode == "mirror") return SamplerAddress::Mirror;
  if (mode == "constant" || mode == "black") return SamplerAddress::Border;
  return SamplerAddress::Repeat;  // periodic, repeat, useMetadata
}

// The sampler of the texture node owning a filename input: image's address
// modes and filter type, UsdUVTexture's wrap modes; repeat and linear
// otherwise (tiledimage).
uint32_t TextureSampler(const mx::NodePtr& node) {
  auto value = [&](const char* name) -> std::string {
    if (const mx::InputPtr input = node->getInput(name); input && input->hasValueString())
      return input->getValueString();
    if (const mx::NodeDefPtr def = node->getNodeDef())
      if (const mx::InputPtr input = def->getActiveInput(name)) return input->getValueString();
    return {};
  };
  std::string u = value("uaddressmode"), v = value("vaddressmode");
  if (u.empty()) u = value("wrapS");
  if (v.empty()) v = value("wrapT");
  const SamplerFilter filter =
      value("filtertype") == "closest" ? SamplerFilter::Nearest : SamplerFilter::Linear;
  return SamplerIndex(AddressMode(u), AddressMode(v), filter);
}

template <typename T>
void Store(std::vector<std::byte>& bytes, uint32_t offset, const T& value) {
  std::memcpy(bytes.data() + offset, &value, sizeof(T));
}

// Writes a parameter value as material_prelude.slang's wolfiLoad* read it.
void StoreValue(std::vector<std::byte>& bytes, const ParameterField& field,
                const mx::ValuePtr& value) {
  if (!value) return;  // Zero, the type's default
  const std::string& type = field.type;
  auto floats = [&](const float* data, size_t count) {
    std::memcpy(bytes.data() + field.offset, data, count * sizeof(float));
  };
  if (type == "float" && value->isA<float>()) {
    Store(bytes, field.offset, value->asA<float>());
  } else if (type == "integer" && value->isA<int>()) {
    Store(bytes, field.offset, int32_t(value->asA<int>()));
  } else if (type == "boolean" && value->isA<bool>()) {
    Store(bytes, field.offset, uint32_t(value->asA<bool>() ? 1 : 0));
  } else if (type == "vector2" && value->isA<mx::Vector2>()) {
    floats(value->asA<mx::Vector2>().data(), 2);
  } else if (type == "vector3" && value->isA<mx::Vector3>()) {
    floats(value->asA<mx::Vector3>().data(), 3);
  } else if (type == "color3" && value->isA<mx::Color3>()) {
    floats(value->asA<mx::Color3>().data(), 3);
  } else if (type == "vector4" && value->isA<mx::Vector4>()) {
    floats(value->asA<mx::Vector4>().data(), 4);
  } else if (type == "color4" && value->isA<mx::Color4>()) {
    floats(value->asA<mx::Color4>().data(), 4);
  } else if (type == "matrix33" && value->isA<mx::Matrix33>()) {
    const mx::Matrix33 m = value->asA<mx::Matrix33>();
    for (size_t row = 0; row < 3; ++row)
      std::memcpy(bytes.data() + field.offset + row * 12, &m[row][0], 12);
  } else if (type == "matrix44" && value->isA<mx::Matrix44>()) {
    const mx::Matrix44 m = value->asA<mx::Matrix44>();
    for (size_t row = 0; row < 4; ++row)
      std::memcpy(bytes.data() + field.offset + row * 16, &m[row][0], 16);
  }
}

}  // namespace

mx::DocumentPtr NormalizeMaterial(const mx::ElementPtr& element, const MaterialLibrary& library) {
  const mx::NodePtr shader = SurfaceShader(element);
  mx::DocumentPtr document = mx::createDocument();
  document->setDataLibrary(library.Definitions());
  Normalizer(document).Visit(shader);
  return document;
}

MaterialGenerator::MaterialGenerator(std::shared_ptr<const MaterialLibrary> library,
                                     GenerateOptions options)
    : _library(std::move(library)), _options(std::move(options)) {
  _context = std::make_unique<mx::GenContext>(WolfiShaderGenerator::create());
  _library->Configure(*_context);
  mx::GenOptions& generation = _context->getOptions();
  // Every input becomes a parameter, so values never reach the source.
  generation.shaderInterfaceType = mx::SHADER_INTERFACE_COMPLETE;
  generation.hwSpecularEnvironmentMethod = mx::SPECULAR_ENVIRONMENT_NONE;
  generation.hwMaxActiveLightSources = 0;
  // Lighting is linear Rec. 709; textures are converted in the shader.
  generation.targetColorSpaceOverride = "lin_rec709";
}

MaterialGenerator::~MaterialGenerator() = default;

MaterialInstance MaterialGenerator::Generate(const mx::ElementPtr& element) {
  const mx::DocumentPtr document = NormalizeMaterial(element, *_library);
  const mx::NodePtr terminal = document->getNode("n0");

  auto data = std::make_shared<WolfiGenData>();
  data->primvarSlots = _options.primvarSlots;
  _context->clearUserData();
  _context->pushUserData(WolfiGenData::kName, data);
  mx::ShaderPtr generated;
  try {
    generated = _context->getShaderGenerator().generate("wolfi", terminal, *_context);
  } catch (const std::exception& e) {
    _context->clearUserData();
    throw Error(element->getNamePath() + ": " + e.what());
  }
  _context->clearUserData();

  auto shader = std::make_shared<MaterialShader>();
  shader->source = generated->getSourceCode(mx::Stage::PIXEL);
  shader->key = ShaderKey(shader->source);
  shader->layout.fields = data->fields;
  shader->layout.size = (data->parameterBytes + 15) / 16 * 16;

  MaterialInstance instance;
  instance.params.assign(shader->layout.size, std::byte{0});
  for (size_t i = 0; i < data->fields.size(); ++i) {
    const ParameterField& field = data->fields[i];
    if (field.type != mx::FILENAME_TYPE_STRING) {
      StoreValue(instance.params, field, data->values[i]);
      continue;
    }
    TextureBinding texture;
    texture.offset = field.offset;
    if (const mx::ValuePtr& value = data->values[i]) texture.file = value->getValueString();
    mx::NodePtr node;
    if (const auto input = document->getDescendant(field.path)) {
      if (const auto typed = input->asA<mx::Input>()) texture.colorspace = typed->getColorSpace();
      node = input->getParent() ? input->getParent()->asA<mx::Node>() : nullptr;
    }
    texture.sampler = node ? TextureSampler(node) : SamplerIndex(SamplerAddress::Repeat,
                                                                SamplerAddress::Repeat);
    Store(instance.params, field.offset, int32_t(-1));
    Store(instance.params, field.offset + 4, int32_t(texture.sampler));
    instance.textures.push_back(std::move(texture));
  }
  instance.primvars = std::move(data->primvars);
  instance.warnings = std::move(data->warnings);
  instance.shader = std::move(shader);
  return instance;
}

std::string GBufferModuleSource(const MaterialShader& shader) {
  return shader.source + "\n#include \"gbuffer_material.slang\"\n";
}

}  // namespace whzengine::material
