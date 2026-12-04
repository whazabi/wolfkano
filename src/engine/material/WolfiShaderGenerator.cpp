#include "engine/material/WolfiShaderGenerator.h"

#include <MaterialXGenHw/HwConstants.h>
#include <MaterialXGenShader/GenContext.h>
#include <MaterialXGenShader/Shader.h>
#include <MaterialXGenShader/ShaderNodeImpl.h>
#include <MaterialXGenShader/ShaderStage.h>
#include <MaterialXGenShader/Syntax.h>
#include <MaterialXGenShader/TypeDesc.h>
#include <MaterialXGenShader/Util.h>

#include <MaterialXCore/Util.h>

#include <algorithm>
#include <string_view>
#include <tuple>

namespace mx = MaterialX;

namespace whzengine::material {

const std::string WolfiShaderGenerator::TARGET = "genwolfi";
const std::string WolfiShaderGenerator::VERSION = "1";

namespace {

// Implements a surface shader node with a function from
// material_surfaces.slang, named by the implementation's "function"
// attribute (wolfi_defs.mtlx). Inputs pass by name in a <function>_inputs
// struct, so the call does not depend on the order of the node definition's
// inputs, which inheritance between node definition versions reorders.
class WolfiSurfaceNode : public mx::ShaderNodeImpl {
 public:
  static mx::ShaderNodeImplPtr create() { return std::make_shared<WolfiSurfaceNode>(); }

  void initialize(const mx::InterfaceElement& element, mx::GenContext& context) override {
    ShaderNodeImpl::initialize(element, context);
    _function = element.getAttribute("function");
    if (_function.empty())
      throw mx::ExceptionShaderGenError("Implementation '" + element.getName() +
                                        "' names no function");
  }

  void emitFunctionCall(const mx::ShaderNode& node, mx::GenContext& context,
                        mx::ShaderStage& stage) const override {
    DEFINE_SHADER_STAGE(stage, mx::Stage::PIXEL) {
      const auto& generator = context.getShaderGenerator();
      const mx::ShaderOutput* output = node.getOutput();
      const std::string inputs = output->getVariable() + "_inputs";
      generator.emitLine(_function + "_inputs " + inputs, stage);
      for (const mx::ShaderInput* input : node.getInputs())
        generator.emitLine(
            inputs + "." + input->getName() + " = " + generator.getUpstreamResult(input, context),
            stage);
      generator.emitLineBegin(stage);
      generator.emitOutput(output, true, false, context, stage);
      generator.emitString(" = " + _function + "(" + inputs + ")", stage);
      generator.emitLineEnd(stage);
    }
  }

 private:
  std::string _function;
};

struct FieldType {
  uint32_t size;
  const char* load;  // material_prelude.slang
};

// Parameter block storage per MaterialX type; null for unsupported types.
const FieldType* FieldTypeOf(mx::TypeDesc type) {
  static const std::map<std::string, FieldType, std::less<>> types{
      {"float", {4, "wolfiLoadFloat"}},       {"integer", {4, "wolfiLoadInt"}},
      {"boolean", {4, "wolfiLoadBool"}},      {"string", {4, "wolfiLoadInt"}},
      {"vector2", {8, "wolfiLoadFloat2"}},    {"vector3", {12, "wolfiLoadFloat3"}},
      {"color3", {12, "wolfiLoadFloat3"}},    {"vector4", {16, "wolfiLoadFloat4"}},
      {"color4", {16, "wolfiLoadFloat4"}},    {"matrix33", {36, "wolfiLoadFloat3x3"}},
      {"matrix44", {64, "wolfiLoadFloat4x4"}}, {"filename", {8, "wolfiLoadTexture"}},
  };
  const auto it = types.find(type.getName());
  return it == types.end() ? nullptr : &it->second;
}

std::string_view StripToken(std::string_view name) {
  return !name.empty() && name.front() == '$' ? name.substr(1) : name;
}

// Converts expr with `components` floats to a value of type.
std::string Convert(const std::string& expr, unsigned components, mx::TypeDesc type) {
  const unsigned size = type.getSize();
  if (type == mx::Type::INTEGER) return "int(" + Convert(expr, components, mx::Type::FLOAT) + ")";
  if (type == mx::Type::BOOLEAN)
    return "(" + Convert(expr, components, mx::Type::FLOAT) + " != 0.0)";
  if (size == components) return expr;
  if (size < components) return expr + "." + std::string("xyzw").substr(0, size);
  std::string result = "float" + std::to_string(size) + "(" + expr;
  for (unsigned i = components; i < size; ++i) result += i == 3 ? ", 1.0" : ", 0.0";
  return result + ")";
}

}  // namespace

WolfiShaderGenerator::WolfiShaderGenerator(mx::TypeSystemPtr typeSystem)
    : SlangShaderGenerator(std::move(typeSystem)) {
  registerImplementation(
      {
          "IM_standard_surface_surfaceshader_" + TARGET,
          "IM_standard_surface_surfaceshader_100_" + TARGET,
          "IM_open_pbr_surface_surfaceshader_" + TARGET,
          "IM_gltf_pbr_surfaceshader_" + TARGET,
          "IM_UsdPreviewSurface_surfaceshader_" + TARGET,
          "IM_surface_unlit_" + TARGET,
          "IM_mix_surfaceshader_" + TARGET,
          // Closure graphs (WolfiClosure in material_surfaces.slang).
          "IM_surface_" + TARGET,
          "IM_oren_nayar_diffuse_bsdf_" + TARGET,
          "IM_burley_diffuse_bsdf_" + TARGET,
          "IM_translucent_bsdf_" + TARGET,
          "IM_subsurface_bsdf_" + TARGET,
          "IM_dielectric_bsdf_" + TARGET,
          "IM_generalized_schlick_bsdf_" + TARGET,
          "IM_conductor_bsdf_" + TARGET,
          "IM_sheen_bsdf_" + TARGET,
          "IM_chiang_hair_bsdf_" + TARGET,
          "IM_uniform_edf_" + TARGET,
          "IM_conical_edf_" + TARGET,
          "IM_generalized_schlick_edf_" + TARGET,
          "IM_absorption_vdf_" + TARGET,
          "IM_anisotropic_vdf_" + TARGET,
          "IM_layer_bsdf_" + TARGET,
          "IM_layer_vdf_" + TARGET,
          "IM_mix_bsdf_" + TARGET,
          "IM_mix_edf_" + TARGET,
          "IM_mix_vdf_" + TARGET,
          "IM_add_bsdf_" + TARGET,
          "IM_add_edf_" + TARGET,
          "IM_add_vdf_" + TARGET,
          "IM_multiply_bsdfC_" + TARGET,
          "IM_multiply_bsdfF_" + TARGET,
          "IM_multiply_edfC_" + TARGET,
          "IM_multiply_edfF_" + TARGET,
          "IM_multiply_vdfC_" + TARGET,
          "IM_multiply_vdfF_" + TARGET,
      },
      WolfiSurfaceNode::create);
  // BSDFs, EDFs and VDFs are WolfiClosure, lobes the surface node gathers.
  for (const mx::TypeDesc type : {mx::Type::BSDF, mx::Type::EDF, mx::Type::VDF})
    _syntax->registerTypeSyntax(
        type, std::make_shared<mx::AggregateTypeSyntax>(_syntax.get(), "WolfiClosure",
                                                        "wolfiEmptyClosure()", mx::EMPTY_STRING));
  // Surface shaders are WolfiSurface (material_prelude.slang), not MaterialX's
  // color/transparency pair.
  _syntax->registerTypeSyntax(
      mx::Type::SURFACESHADER,
      std::make_shared<mx::AggregateTypeSyntax>(_syntax.get(), "WolfiSurface",
                                                "wolfiEmptySurface()", mx::EMPTY_STRING));
  // Names the generated globals must not take: parameters of the generated
  // functions and globals of the shaders a material module includes.
  _syntax->registerReservedWords({
      "header", "v", "input", "output", "MVP", "BindlessImage2D", "BindlessSampler",
      "bindlessBuffers", "drawTransforms", "pickingIds", "frame", "texture", "textureLod",
      "textureGrad", "textureSize", "samplerIndex", "WolfiSurface", "WolfiVertexData",
      "GBufferSurface", "MaterialHeader", "FragmentInput", "FragmentOutput", "PickingOutput",
      "Vertex", "defaultGBufferSurface", "iorToF0", "packGBuffer", "unpackGBuffer",
      "shadeGBuffer", "wolfiLoadParams", "wolfiSetVertexData", "wolfiEvaluate", "WolfiClosure",
      "wolfiEmptyClosure",
  });
}

mx::ShaderPtr WolfiShaderGenerator::generate(const std::string& name, mx::ElementPtr element,
                                             mx::GenContext& context) const {
  mx::ShaderPtr shader = createShader(name, element, context);
  mx::ScopedFloatFormatting format(mx::Value::FloatFormatFixed);
  mx::ShaderStage& stage = shader->getStage(mx::Stage::PIXEL);
  emitPixelStage(shader->getGraph(), context, stage);
  replaceTokens(_tokenSubstitutions, stage);
  SlangSyntaxFromGlsl(stage);
  return shader;
}

void WolfiShaderGenerator::emitPixelStage(const mx::ShaderGraph& graph,
                                          mx::GenContext& context,
                                          mx::ShaderStage& stage) const {
  auto data = context.getUserData<WolfiGenData>(WolfiGenData::kName);
  if (!data) throw mx::ExceptionShaderGenError("genwolfi needs WolfiGenData");

  const mx::ShaderGraphOutputSocket* outputSocket = graph.getOutputSocket();
  if (outputSocket->getType() != mx::Type::SURFACESHADER || !outputSocket->getConnection())
    throw mx::ExceptionShaderGenError("genwolfi generates surface shaders only");
  for (const mx::ShaderNode* node : graph.getNodes()) {
    constexpr uint32_t closures = mx::ShaderNode::Classification::BSDF |
                                  mx::ShaderNode::Classification::EDF |
                                  mx::ShaderNode::Classification::VDF;
    // Closures with a Wolfi implementation build a WolfiClosure; the rest
    // (measured_edf) would emit MaterialX's closure code.
    if (node->hasClassification(closures) &&
        !dynamic_cast<const WolfiSurfaceNode*>(&node->getImplementation()))
      throw mx::ExceptionShaderGenError("Closure node '" + node->getName() +
                                        "' is not supported by genwolfi");
  }

  emitLine("// Generated by genwolfi " + VERSION + " (MaterialX " + mx::getVersionString() +
               ").",
           stage, false);
  emitLine("#include \"material_prelude.slang\"", stage, false);
  emitLine("#if WOLFI_PRELUDE_VERSION != " + std::to_string(kPreludeVersion), stage, false);
  emitLine("#error material_prelude.slang does not match genwolfi", stage, false);
  emitLine("#endif", stage, false);
  emitLineBreak(stage);
  emitTypeDefinitions(context, stage);
  emitConstants(context, stage);

  // Vertex data, filled from WolfiVertexData by wolfiSetVertexData.
  const mx::VariableBlock& vertexData = stage.getInputBlock(mx::HW::VERTEX_DATA);
  emitLine("struct " + vertexData.getName(), stage, false);
  emitScopeBegin(stage);
  emitLine("float4 SV_Position", stage);
  emitVariableDeclarations(vertexData, mx::EMPTY_STRING, mx::Syntax::SEMICOLON, context, stage,
                           false);
  emitScopeEnd(stage, true);
  emitLine("static " + vertexData.getName() + " " + vertexData.getInstance(), stage);
  emitLineBreak(stage);

  // Private uniforms keep the generator's values; wolfiSetVertexData sets
  // those Wolfi provides.
  const mx::VariableBlock& privateUniforms = stage.getUniformBlock(mx::HW::PRIVATE_UNIFORMS);
  for (size_t i = 0; i < privateUniforms.size(); ++i) {
    emitLineBegin(stage);
    emitVariableDeclaration(privateUniforms[i], "static", context, stage, true);
    emitLineEnd(stage);
  }

  // Published inputs: the parameter block, 4-byte aligned.
  data->fields.clear();
  data->values.clear();
  std::vector<const char*> loads;
  uint32_t offset = 0;
  const mx::VariableBlock& publicUniforms = stage.getUniformBlock(mx::HW::PUBLIC_UNIFORMS);
  for (size_t i = 0; i < publicUniforms.size(); ++i) {
    const mx::ShaderPort* port = publicUniforms[i];
    // An unconnected closure or shader input (a surface's edf) has no value
    // to load: it is empty.
    if (port->getType().isClosure()) {
      const mx::TypeSyntax& syntax = _syntax->getTypeSyntax(port->getType());
      emitLine("static " + syntax.getName() + " " + port->getVariable() + " = " +
                   syntax.getDefaultValue(false),
               stage);
      continue;
    }
    const FieldType* fieldType = FieldTypeOf(port->getType());
    if (!fieldType)
      throw mx::ExceptionShaderGenError("Input '" + port->getPath() + "' has unsupported type " +
                                        port->getType().getName());
    data->fields.push_back({port->getVariable(), port->getType().getName(), offset,
                            fieldType->size, port->getPath()});
    data->values.push_back(port->getValue());
    loads.push_back(fieldType->load);
    offset += fieldType->size;
    emitLineBegin(stage);
    emitVariableDeclaration(port, "static", context, stage, false);
    emitLineEnd(stage);
  }
  data->parameterBytes = offset;
  emitLineBreak(stage);

  emitLibraryInclude("stdlib/genslang/lib/mx_math.slang", context, stage);
  emitLineBreak(stage);
  // Wolfi stores texture coordinates with the origin at the top left, like
  // the images; MaterialX's are at the bottom left (WolfiVertexData).
  _tokenSubstitutions[mx::ShaderGenerator::T_FILE_TRANSFORM_UV] = "mx_transform_uv_vflip.glsl";
  _tokenSubstitutions[mx::HW::T_TEX_SAMPLER_SIGNATURE] = "SamplerTexture2D tex_sampler";
  emitFunctionDefinitions(graph, context, stage);

  emitLine("void wolfiLoadParams(MaterialHeader header)", stage, false);
  emitScopeBegin(stage);
  for (size_t i = 0; i < data->fields.size(); ++i)
    emitLine(data->fields[i].name + " = " + loads[i] + "(header.paramOffset + " +
                 std::to_string(data->fields[i].offset) + ")",
             stage);
  emitScopeEnd(stage);
  emitLineBreak(stage);

  emitLine("void wolfiSetVertexData(WolfiVertexData v)", stage, false);
  emitScopeBegin(stage);
  const std::string prefix = vertexData.getInstance() + ".";
  emitLine(prefix + "SV_Position = v.fragCoord", stage);
  data->primvars.clear();
  auto use = [&](PrimvarBinding binding) {
    if (std::find(data->primvars.begin(), data->primvars.end(), binding) == data->primvars.end())
      data->primvars.push_back(std::move(binding));
  };
  auto slotExpression = [](VertexSlot slot) -> std::pair<std::string, unsigned> {
    switch (slot) {
      case VertexSlot::Texcoord1:
        return {"v.texcoord1", 2};
      case VertexSlot::Color0:
        return {"v.color0", 4};
      default:
        return {"v.texcoord0", 2};
    }
  };
  for (size_t i = 0; i < vertexData.size(); ++i) {
    const mx::ShaderPort* port = vertexData[i];
    const std::string_view name = StripToken(port->getName());
    std::string source;
    unsigned components = 3;
    auto object = [&](const char* world) {
      data->warnings.push_back(std::string(name) + ": object space is approximated by world space");
      source = world;
    };
    if (name == "positionWorld") source = "v.position";
    else if (name == "normalWorld") source = "v.normal";
    else if (name == "tangentWorld") source = "v.tangent";
    else if (name == "bitangentWorld") source = "v.bitangent";
    else if (name == "positionObject") object("v.position");
    else if (name == "normalObject") object("v.normal");
    else if (name == "tangentObject") object("v.tangent");
    else if (name == "bitangentObject") object("v.bitangent");
    else if (name.starts_with("texcoord_") || name.starts_with("color_")) {
      const bool color = name.starts_with("color_");
      const std::string_view index = name.substr(name.find('_') + 1);
      VertexSlot slot = color ? VertexSlot::Color0
                              : (index == "1" ? VertexSlot::Texcoord1 : VertexSlot::Texcoord0);
      if (index != "0" && (color || index != "1"))
        data->warnings.push_back(std::string(name) + " is not provided; using set 0");
      use({"", slot});
      std::tie(source, components) = slotExpression(slot);
    } else if (const std::string geomprop = mx::HW::T_IN_GEOMPROP + "_";
               port->getName().starts_with(geomprop)) {
      const std::string primvar = port->getName().substr(geomprop.size());
      const auto it = data->primvarSlots.find(primvar);
      if (it != data->primvarSlots.end()) {
        use({primvar, it->second});
        std::tie(source, components) = slotExpression(it->second);
      } else {
        data->warnings.push_back("Primvar '" + primvar + "' is not provided; using zero");
      }
    } else {
      data->warnings.push_back("Vertex data '" + std::string(name) +
                               "' is not provided; using zero");
    }
    const std::string value = source.empty() ? _syntax->getDefaultValue(port->getType())
                                             : Convert(source, components, port->getType());
    emitLine(prefix + port->getVariable() + " = " + value, stage);
  }
  for (size_t i = 0; i < privateUniforms.size(); ++i) {
    const mx::ShaderPort* port = privateUniforms[i];
    if (port->getName() == mx::HW::T_VIEW_POSITION) {
      emitLine(port->getVariable() + " = v.viewPosition", stage);
    } else if (!port->getValue() &&
               (port->getType() == mx::Type::MATRIX44 || port->getType() == mx::Type::MATRIX33)) {
      // World and object space coincide (see above).
      emitLine(port->getVariable() + " = " +
                   _syntax->getValue(port->getType(),
                                     port->getType() == mx::Type::MATRIX44
                                         ? *mx::Value::createValue(mx::Matrix44::IDENTITY)
                                         : *mx::Value::createValue(mx::Matrix33::IDENTITY)),
               stage);
    }
  }
  emitScopeEnd(stage);
  emitLineBreak(stage);

  emitLine("WolfiSurface wolfiEvaluate()", stage, false);
  emitScopeBegin(stage);
  emitFunctionCalls(graph, context, stage);
  emitLine("return " + outputSocket->getConnection()->getVariable(), stage);
  emitScopeEnd(stage);
}

}  // namespace whzengine::material
