#include "MaterialNetwork.h"

#include <MaterialXFormat/XmlIo.h>
#include <pxr/base/arch/symbols.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/diagnostic.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/imaging/hd/dataSourceMaterialNetworkInterface.h>
#include <pxr/imaging/hd/materialSchema.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdMtlx/hdMtlx.h>

#include <chrono>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>
#include <vector>

#include "engine/material/MaterialLibrary.h"
#include "engine/material/MaterialSource.h"

PXR_NAMESPACE_OPEN_SCOPE

std::filesystem::path HdWolfiResourceDirectory() {
  std::string library;
  if (!ArchGetAddressInfo(reinterpret_cast<void*>(&HdWolfiResourceDirectory), &library,
                          nullptr, nullptr, nullptr))
    throw std::runtime_error("Cannot locate WOLFI resources");
  return std::filesystem::path(library).parent_path() / "resources";
}

std::filesystem::path HdWolfiMaterialLibraryRoot() {
  return HdWolfiResourceDirectory() / "materialx";
}

std::filesystem::path HdWolfiDumpDirectory() {
  const char* value = std::getenv("HD_WOLFI_DUMP_SHADERS");
  if (value && std::string(value).find_first_of("/\\") != std::string::npos) return value;
  return std::filesystem::temp_directory_path() / "hdwolfi-shaders";
}

std::filesystem::path HdWolfiCacheDirectory() {
  if (const char* value = std::getenv("HD_WOLFI_SHADER_CACHE")) {
    const std::string path(value);
    return path.empty() || path == "0" ? std::filesystem::path() : std::filesystem::path(path);
  }
  for (const char* base : {"XDG_CACHE_HOME", "LOCALAPPDATA"})
    if (const char* value = std::getenv(base); value && *value)
      return std::filesystem::path(value) / "hdwolfi";
  if (const char* home = std::getenv("HOME"); home && *home)
    return std::filesystem::path(home) / ".cache" / "hdwolfi";
  return {};
}

namespace {
namespace mx = MaterialX;

// The library MaterialX documents are built against, loaded once.
std::shared_ptr<const whzengine::material::MaterialLibrary> Library() {
  static std::once_flag once;
  static std::shared_ptr<const whzengine::material::MaterialLibrary> library;
  std::call_once(once, [] {
    std::string error;
    try {
      library = whzengine::material::MaterialLibrary::Load(HdWolfiMaterialLibraryRoot(), &error);
    } catch (const std::exception& e) {
      error = e.what();
    }
    if (!library)
      TF_WARN("HdWolfi: no MaterialX library (%s); materials draw with constants only",
              error.c_str());
  });
  return library;
}

// UsdPreviewSurface shading nodes and their MaterialX node definitions.
const std::map<TfToken, TfToken>& PreviewNodeDefs() {
  static const std::map<TfToken, TfToken> defs{
      {TfToken("UsdPreviewSurface"), TfToken("ND_UsdPreviewSurface_surfaceshader")},
      {TfToken("UsdUVTexture"), TfToken("ND_UsdUVTexture_23")},
      {TfToken("UsdTransform2d"), TfToken("ND_UsdTransform2d")},
      {TfToken("UsdPrimvarReader_float"), TfToken("ND_UsdPrimvarReader_float")},
      {TfToken("UsdPrimvarReader_float2"), TfToken("ND_UsdPrimvarReader_vector2")},
      {TfToken("UsdPrimvarReader_float3"), TfToken("ND_UsdPrimvarReader_vector3")},
      {TfToken("UsdPrimvarReader_float4"), TfToken("ND_UsdPrimvarReader_vector4")},
      {TfToken("UsdPrimvarReader_normal"), TfToken("ND_UsdPrimvarReader_vector3")},
      {TfToken("UsdPrimvarReader_point"), TfToken("ND_UsdPrimvarReader_vector3")},
      {TfToken("UsdPrimvarReader_vector"), TfToken("ND_UsdPrimvarReader_vector3")},
      {TfToken("UsdPrimvarReader_int"), TfToken("ND_UsdPrimvarReader_integer")},
      {TfToken("UsdPrimvarReader_string"), TfToken("ND_UsdPrimvarReader_string")},
      {TfToken("UsdPrimvarReader_matrix"), TfToken("ND_UsdPrimvarReader_matrix44")},
  };
  return defs;
}

// The surface node's inputs: authored values, else its node definition's
// defaults. Connected inputs read as their authored or default value.
class SurfaceInputs {
 public:
  SurfaceInputs(const HdMaterialNetworkInterface& network, const TfToken& node,
                const mx::NodeDefPtr& def)
      : _network(network), _node(node), _def(def) {}
  float Float(const char* name, float fallback) const {
    const VtValue value = _network.GetNodeParameterValue(_node, TfToken(name));
    if (value.IsHolding<float>()) return value.UncheckedGet<float>();
    if (value.IsHolding<double>()) return float(value.UncheckedGet<double>());
    if (value.IsHolding<int>()) return float(value.UncheckedGet<int>());
    if (const auto input = _def ? _def->getActiveInput(name) : nullptr)
      if (const auto v = input->getValue(); v && v->isA<float>()) return v->asA<float>();
    return fallback;
  }
  glm::vec3 Color(const char* name, glm::vec3 fallback) const {
    const VtValue value = _network.GetNodeParameterValue(_node, TfToken(name));
    if (value.IsHolding<GfVec3f>()) {
      const auto& v = value.UncheckedGet<GfVec3f>();
      return {v[0], v[1], v[2]};
    }
    if (const auto input = _def ? _def->getActiveInput(name) : nullptr)
      if (const auto v = input->getValue(); v && v->isA<mx::Color3>()) {
        const auto c = v->asA<mx::Color3>();
        return {c[0], c[1], c[2]};
      }
    return fallback;
  }

 private:
  const HdMaterialNetworkInterface& _network;
  TfToken _node;
  mx::NodeDefPtr _def;
};

// The constants the engine draws before (or instead of) the generated shader.
void StandIn(const std::string& type, const SurfaceInputs& in, HdWolfiMaterialData& data) {
  if (type == "ND_UsdPreviewSurface_surfaceshader") {
    data.diffuse = in.Color("diffuseColor", glm::vec3(.18f));
    data.emissive = in.Color("emissiveColor", glm::vec3(0));
    data.roughness = in.Float("roughness", .5f);
    data.metallic = in.Float("metallic", 0);
    data.opacity = in.Float("opacity", 1);
    data.opacityThreshold = in.Float("opacityThreshold", 0);
  } else if (type.rfind("ND_standard_surface", 0) == 0) {
    data.diffuse = in.Float("base", .8f) * in.Color("base_color", glm::vec3(1));
    data.emissive = in.Float("emission", 0) * in.Color("emission_color", glm::vec3(1));
    data.roughness = in.Float("specular_roughness", .2f);
    data.metallic = in.Float("metalness", 0);
  } else if (type.rfind("ND_open_pbr_surface", 0) == 0) {
    data.diffuse = in.Float("base_weight", 1) * in.Color("base_color", glm::vec3(.8f));
    data.roughness = in.Float("specular_roughness", .3f);
    data.metallic = in.Float("base_metalness", 0);
  } else if (type.rfind("ND_gltf_pbr", 0) == 0) {
    data.diffuse = in.Color("base_color", glm::vec3(1));
    data.emissive = in.Float("emissive_strength", 1) * in.Color("emissive", glm::vec3(0));
    data.roughness = in.Float("roughness", 1);
    data.metallic = in.Float("metallic", 1);
  } else if (type.rfind("ND_surface_unlit", 0) == 0) {
    data.diffuse = glm::vec3(0);
    data.emissive = in.Float("emission", 1) * in.Color("emission_color", glm::vec3(1));
  }
}

std::string StringValue(const VtValue& value) {
  if (value.IsHolding<TfToken>()) return value.UncheckedGet<TfToken>().GetString();
  if (value.IsHolding<std::string>()) return value.UncheckedGet<std::string>();
  return {};
}

// Prepares a network for hdMtlx, which writes asset paths as authored and
// drops UsdUVTexture's sourceColorSpace: replaces asset paths by resolved
// ones and returns the texture nodes to decode as sRGB. "auto" follows the
// UsdPreviewSurface convention of this renderer: sRGB for textures feeding
// the surface's color inputs, raw otherwise.
std::set<TfToken> PrepareNetwork(HdMaterialNetworkInterface& network, const TfToken& surface) {
  std::set<TfToken> colorTextures;
  for (const char* input : {"diffuseColor", "emissiveColor", "specularColor"})
    for (const auto& connection :
         network.GetNodeInputConnection(surface, TfToken(input)))
      colorTextures.insert(connection.upstreamNodeName);
  std::set<TfToken> srgb;
  for (const TfToken& node : network.GetNodeNames()) {
    for (const TfToken& name : network.GetAuthoredNodeParameterNames(node)) {
      const VtValue value = network.GetNodeParameterValue(node, name);
      // Inputs declared without a value: hdMtlx cannot write them.
      if (value.IsEmpty()) {
        network.DeleteNodeParameter(node, name);
        continue;
      }
      if (!value.IsHolding<SdfAssetPath>()) continue;
      const auto& asset = value.UncheckedGet<SdfAssetPath>();
      if (!asset.GetResolvedPath().empty())
        network.SetNodeParameterValue(node, name,
                                      VtValue(SdfAssetPath(asset.GetResolvedPath())));
    }
    if (network.GetNodeType(node) != TfToken("UsdUVTexture")) continue;
    // USD wrap modes in MaterialX terms (useMetadata: the image's own, which
    // the engine does not read).
    for (const char* wrap : {"wrapS", "wrapT"}) {
      const std::string mode = StringValue(network.GetNodeParameterValue(node, TfToken(wrap)));
      if (mode == "repeat" || mode == "useMetadata")
        network.SetNodeParameterValue(node, TfToken(wrap), VtValue(TfToken("periodic")));
    }
    std::string space =
        StringValue(network.GetNodeParameterValue(node, TfToken("sourceColorSpace")));
    if (space == "sRGB" || ((space.empty() || space == "auto") && colorTextures.contains(node)))
      srgb.insert(node);
    // Not an input of ND_UsdUVTexture_23; the caller sets the file's colorspace.
    network.DeleteNodeParameter(node, TfToken("sourceColorSpace"));
  }
  return srgb;
}

// hdMtlx writes every authored parameter, typed by its USD value type when it
// has one. Bistro-style networks author inputs the definition lacks
// (UsdPreviewSurface "specular", connected) or types that differ from it
// (float4 scale for a color4 input), and each such document then fails
// MaterialX validation with a warning. Drop undeclared parameters and
// connections, let hdMtlx take declared parameters' types from the
// definition, and convert connections whose types differ. Nodes without a
// definition are left alone.
void MatchDefinitions(HdMaterialNetworkInterface& network, const mx::DocumentPtr& definitions) {
  for (const TfToken& node : network.GetNodeNames()) {
    const mx::NodeDefPtr def = definitions->getNodeDef(network.GetNodeType(node).GetString());
    if (!def) continue;
    for (const TfToken& name : network.GetAuthoredNodeParameterNames(node)) {
      if (name.GetString().find(':') != std::string::npos) continue;  // colorSpace:, typeName:
      if (!def->getActiveInput(name.GetString())) {
        network.DeleteNodeParameter(node, name);
        continue;
      }
      auto data = network.GetNodeParameterData(node, name);
      if (data.typeName.IsEmpty()) continue;
      data.typeName = TfToken();
      network.SetNodeParameterData(node, name, data);
    }
    for (const TfToken& name : network.GetNodeInputConnectionNames(node)) {
      const mx::InputPtr input = def->getActiveInput(name.GetString());
      if (!input) {
        network.DeleteNodeInputConnection(node, name);
        continue;
      }
      // hdMtlx types a connected input after its upstream output: a texture's
      // color3 into UsdPreviewSurface's vector3 normal matches no definition.
      // Route such connections through the standard library's convert node.
      auto connections = network.GetNodeInputConnection(node, name);
      bool converted = false;
      for (auto& connection : connections) {
        const mx::NodeDefPtr upstream = definitions->getNodeDef(
            network.GetNodeType(connection.upstreamNodeName).GetString());
        const mx::OutputPtr output =
            upstream ? upstream->getActiveOutput(connection.upstreamOutputName.GetString())
                     : nullptr;
        if (!output || output->getType() == input->getType()) continue;
        const std::string convert = "ND_convert_" + output->getType() + "_" + input->getType();
        if (!definitions->getNodeDef(convert)) continue;
        const TfToken convertNode(connection.upstreamNodeName.GetString() + "_" +
                                  connection.upstreamOutputName.GetString() + "_to_" +
                                  input->getType());
        network.SetNodeType(convertNode, TfToken(convert));
        network.SetNodeInputConnection(convertNode, TfToken("in"), {connection});
        connection = {convertNode, TfToken("out")};
        converted = true;
      }
      if (converted) network.SetNodeInputConnection(node, name, connections);
    }
  }
}

std::string FileName(const SdfPath& path) {
  std::string name = path.GetString();
  for (char& c : name)
    if (c == '/' || c == ':' || c == '.') c = '_';
  return name;
}

// A USD value type in MaterialX terms: hdMtlx's table, tokens as it spells
// them.
std::string MtlxType(const TfToken& usdType) {
  static const std::map<TfToken, std::string> types{
      {TfToken("bool"), "boolean"},          {TfToken("int"), "integer"},
      {TfToken("intarray"), "integerarray"}, {TfToken("float"), "float"},
      {TfToken("floatarray"), "floatarray"}, {TfToken("color3f"), "color3"},
      {TfToken("color3fArray"), "color3array"}, {TfToken("color4f"), "color4"},
      {TfToken("color4fArray"), "color4array"}, {TfToken("float2"), "vector2"},
      {TfToken("float2Array"), "vector2array"}, {TfToken("float3"), "vector3"},
      {TfToken("float3Array"), "vector3array"}, {TfToken("float4"), "vector4"},
      {TfToken("float4Array"), "vector4array"}, {TfToken("matrix3d"), "matrix33"},
      {TfToken("matrix4d"), "matrix44"},     {TfToken("asset"), "filename"},
      {TfToken("string"), "string"},         {TfToken("stringArray"), "stringarray"}};
  const auto it = types.find(usdType);
  return it == types.end() ? std::string() : it->second;
}

// The MaterialX document of the surface node and the nodes upstream of it,
// with what HdMtlxCreateMtlxDocumentFromHdMaterialNetworkInterface writes,
// built in time linear in the network's size. hdMtlx walks every path from
// the terminal, without a visited set, so a node shared by k paths is added
// k times; and for each visit it asks a definition for its implementation in
// a document it has just changed, which makes MaterialX rebuild its cache
// over the whole imported library (about 1 ms). Blender exports networks of
// hundreds of shared nodes: Ellie's 49 materials, 8,107 nodes, cost hdMtlx
// 3.0 million visits, about an hour. Here each node is added once, to a
// document that references the definitions as its data library, so lookups
// never rebuild their cache. All nodes sit at the top level; the generator
// flattens node graphs anyway (NormalizeMaterial).
mx::DocumentPtr BuildDocument(HdMaterialNetworkInterface& network, const TfToken& surface,
                              const mx::DocumentPtr& definitions) {
  mx::DocumentPtr document = mx::createDocument();
  document->setDataLibrary(definitions);
  // hdMtlx's default: documents that do not say are MaterialX 1.38.
  const VtValue version = network.GetMaterialConfigValue(TfToken("mtlx:version"));
  document->setVersionString(version.IsHolding<std::string>()
                                 ? version.UncheckedGet<std::string>()
                                 : std::string("1.38"));

  // A node type's definition: the library's (under its current name), else
  // hdMtlx's (1.38 swizzles, definitions an asset registers with Sdr). The
  // latter's document is imported, once, so the node resolves to it.
  std::set<const mx::Document*> imported;
  auto nodeDef = [&](const TfToken& type) -> mx::NodeDefPtr {
    if (mx::NodeDefPtr def = definitions->getNodeDef(HdMtlxGetNodeDefName(type.GetString())))
      return def;
    mx::NodeDefPtr def = HdMtlxGetNodeDef(type);
    if (def && def->getDocument() && imported.insert(def->getDocument().get()).second)
      document->importLibrary(def->getDocument());
    return def;
  };
  auto category = [](const mx::NodeDefPtr& def) {
    return def->hasNamespace() ? def->getNamespace() + ":" + def->getNodeString()
                               : def->getNodeString();
  };
  auto addParameters = [&](const TfToken& node, const mx::NodeDefPtr& def,
                           const mx::NodePtr& element) {
    for (const TfToken& name : network.GetAuthoredNodeParameterNames(node)) {
      // colorSpace:<input> and typeName:<input> describe another parameter.
      if (SdfPath::StripPrefixNamespace(name.GetString(), SdfFieldKeys->ColorSpace).second ||
          SdfPath::StripPrefixNamespace(name.GetString(), "typeName").second)
        continue;
      const auto data = network.GetNodeParameterData(node, name);
      std::string type = MtlxType(data.typeName);
      if (data.typeName.IsEmpty())
        if (const mx::InputPtr input = def ? def->getActiveInput(name.GetString()) : nullptr)
          type = input->getType();
      const mx::InputPtr input =
          element->setInputValue(name.GetString(), HdMtlxConvertToString(data.value), type);
      if (!data.colorSpace.IsEmpty()) input->setColorSpace(data.colorSpace.GetString());
    }
  };

  // The nodes upstream of the surface, each once.
  std::vector<TfToken> order;
  std::set<TfToken> seen{surface};
  std::vector<TfToken> stack{surface};
  while (!stack.empty()) {
    const TfToken node = stack.back();
    stack.pop_back();
    for (const TfToken& name : network.GetNodeInputConnectionNames(node))
      for (const auto& connection : network.GetNodeInputConnection(node, name)) {
        const TfToken& upstream = connection.upstreamNodeName;
        if (network.GetNodeType(upstream).IsEmpty()) {
          TF_WARN("Could not find the connected Node '%s'", upstream.GetText());
          continue;
        }
        if (seen.insert(upstream).second) {
          order.push_back(upstream);
          stack.push_back(upstream);
        }
      }
  }

  struct Added {
    mx::NodePtr element;
    mx::NodeDefPtr def;
  };
  std::map<TfToken, Added> nodes;
  for (const TfToken& node : order) {
    const TfToken type = network.GetNodeType(node);
    mx::NodeDefPtr def = nodeDef(type);
    std::string defName = def ? def->getName() : std::string();
    if (!def) {
      // hdMtlx's stand-in, which keeps the rest of the network.
      TF_WARN("NodeDef not found for Node '%s'", type.GetText());
      def = definitions->getNodeDef("ND_surface");
      defName = type.GetString();
      if (!def) continue;
    }
    const mx::NodePtr element = document->addNode(
        category(def), HdMtlxCreateNameFromPath(SdfPath(node.GetString())), def->getType());
    if (element->getNodeDef()) element->setNodeDefString(defName);
    addParameters(node, def, element);
    nodes.emplace(node, Added{element, def});
  }

  // Connects element's inputs to the nodes upstream; for a multiple-output
  // node, to the output the connection names. Of several connections to one
  // input the last wins, as in hdMtlx.
  auto connect = [&](const TfToken& node, const mx::NodePtr& element) {
    for (const TfToken& name : network.GetNodeInputConnectionNames(node))
      for (const auto& connection : network.GetNodeInputConnection(node, name)) {
        const auto it = nodes.find(connection.upstreamNodeName);
        if (it == nodes.end()) continue;
        const auto& [upstream, upstreamDef] = it->second;
        mx::InputPtr input = element->getInput(name.GetString());
        if (upstream->isMultiOutputType()) {
          const mx::OutputPtr output =
              upstreamDef->getOutput(connection.upstreamOutputName.GetString());
          if (!output) continue;
          if (!input) input = element->addInput(name.GetString(), output->getType());
          input->setConnectedNode(upstream);
          input->setOutputString(output->getName());
        } else {
          if (!input) input = element->addInput(name.GetString(), upstream->getType());
          input->setConnectedNode(upstream);
        }
      }
  };
  for (const auto& [node, added] : nodes) connect(node, added.element);

  const TfToken surfaceType = network.GetNodeType(surface);
  const mx::NodeDefPtr surfaceDef = nodeDef(surfaceType);
  if (!surfaceDef)
    TF_WARN("Unsupported terminal node type '%s' cannot find the associated NodeDef.",
            surfaceType.GetText());
  const std::string shaderType =
      surfaceDef ? surfaceDef->getType() : mx::SURFACE_SHADER_TYPE_STRING;
  const mx::NodePtr shader =
      document->addNode(surfaceDef ? category(surfaceDef) : std::string(),
                        document->createValidChildName(HdMtlxGetMxTerminalName(shaderType)),
                        shaderType);
  document->addMaterialNode(
      document->createValidChildName(network.GetMaterialPrimPath().GetName()), shader);
  connect(surface, shader);
  addParameters(surface, surfaceDef, shader);
  try {
    document->upgradeVersion();
  } catch (const mx::Exception&) {
    // hdMtlx goes on with the document as authored.
  }
  return document;
}
}  // namespace

HdWolfiMaterialData HdWolfiConvertMaterial(const SdfPath& materialPath,
                                           const HdContainerDataSourceHandle& prim) {
  HdWolfiMaterialData data;
  static const TfTokenVector contexts{TfToken("mtlx")};
  const auto network = HdMaterialSchema::GetFromParent(prim).GetMaterialNetwork(contexts);
  if (!network) return data;
  HdDataSourceMaterialNetworkInterface interface(materialPath, network.GetContainer(), prim);
  const auto [hasSurface, terminal] =
      interface.GetTerminalConnection(HdMaterialTerminalTokens->surface);
  if (!hasSurface) return data;
  const TfToken surface = terminal.upstreamNodeName;
  const std::set<TfToken> srgbTextures = PrepareNetwork(interface, surface);
  for (const TfToken& node : interface.GetNodeNames()) {
    const auto& defs = PreviewNodeDefs();
    if (const auto it = defs.find(interface.GetNodeType(node)); it != defs.end())
      interface.SetNodeType(node, it->second);
  }
  const std::string type = interface.GetNodeType(surface).GetString();
  data.supported = true;
  const auto library = Library();
  if (library) MatchDefinitions(interface, library->Definitions());
  const mx::NodeDefPtr def = library ? library->Definitions()->getNodeDef(type) : nullptr;
  StandIn(type, SurfaceInputs(interface, surface, def), data);
  if (!library) return data;
  try {
    auto document = BuildDocument(interface, surface, library->Definitions());
    if (document->getMaterialNodes().empty())
      throw std::runtime_error("the document has no material node");
    // Nodes are named after their Hydra paths (HdMtlxCreateNameFromPath).
    std::set<std::string> srgbNames;
    for (const TfToken& node : srgbTextures)
      srgbNames.insert(HdMtlxCreateNameFromPath(SdfPath(node.GetString())));
    for (mx::ElementPtr element : document->traverseTree())
      if (const mx::NodePtr node = element->asA<mx::Node>();
          node && srgbNames.contains(node->getName()))
        if (const mx::InputPtr file = node->getInput("file"))
          file->setColorSpace("srgb_texture");
    if (std::getenv("HD_WOLFI_DUMP_SHADERS")) {
      const auto directory = HdWolfiDumpDirectory();
      std::filesystem::create_directories(directory);
      mx::XmlWriteOptions options;
      options.elementPredicate = [](mx::ConstElementPtr element) {
        return !element->hasSourceUri();  // Not the library's elements
      };
      mx::writeToXmlFile(document, (directory / (FileName(materialPath) + ".mtlx")).string(),
                         &options);
    }
    auto source = std::make_shared<whzengine::material::MaterialSource>();
    source->document = std::move(document);
    data.mtlx = std::move(source);
  } catch (const std::exception& e) {
    TF_WARN("HdWolfi material %s draws with constants: %s", materialPath.GetText(), e.what());
  }
  return data;
}

PXR_NAMESPACE_CLOSE_SCOPE
