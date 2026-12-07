// Runtime reflection of the engine shaders (core/ShaderInterface.h): the
// layouts pipelines build from it, the deferred layout material shaders are
// checked against, the checks themselves, and C++ structs the shaders read.
// Needs no device. --dump prints every reflected interface.
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/ShaderCompiler.h"
#include "core/ShaderInterface.h"
#include "engine/DeferredShading.h"
#include "engine/FrameData.h"
#include "engine/MeshData.h"
#include "engine/SSAOPass.h"
#include "engine/SkinningPass.h"
#include "engine/TAAPass.h"

namespace {
using whzcore::ShaderInterface;
int failures = 0;
void Check(bool ok, const std::string& message) {
  if (!ok) {
    std::cerr << "FAIL: " << message << "\n";
    ++failures;
  }
}
template <class F>
bool Throws(F&& f, const std::string& expected) {
  try {
    f();
  } catch (const std::invalid_argument& e) {
    if (std::string(e.what()).find(expected) != std::string::npos) return true;
    std::cerr << "unexpected message: " << e.what() << "\n";
  }
  return false;
}

struct Compiler {
  Slang::ComPtr<slang::IGlobalSession> global;
  Slang::ComPtr<slang::ISession> session;
  std::string directory;
  explicit Compiler(const std::string& dir) : directory(dir) {
    if (SLANG_FAILED(slang::createGlobalSession(global.writeRef())))
      throw std::runtime_error("Cannot initialize Slang");
    session = whzcore::createSlangSession(*global, {dir});
  }
  slang::IModule* load(const std::string& file) {
    return &whzcore::loadSlangModule(*session, directory + "/" + file);
  }
  ShaderInterface reflect(const std::string& file, const std::string& entry) {
    return whzcore::linkSlangEntryPoint(*session, *load(file), entry, file).interface;
  }
  // The linked program, for type layouts ShaderInterface does not keep.
  Slang::ComPtr<slang::IComponentType> link(const std::string& file, const std::string& entry) {
    return whzcore::linkSlangProgram(*session, *load(file), entry, file);
  }
};

const char* TypeName(VkDescriptorType type) {
  switch (type) {
    case VK_DESCRIPTOR_TYPE_SAMPLER: return "sampler";
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: return "combined";
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE: return "sampled";
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: return "storage-image";
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: return "uniform";
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: return "storage-buffer";
    default: return "other";
  }
}

void Dump(const std::string& file, const ShaderInterface& shader) {
  std::cout << file << " " << shader.entryPoint << " stage " << shader.stage << "\n";
  for (const auto& b : shader.bindings)
    std::cout << "  " << (b.used ? "used  " : "unused") << " (" << b.set << "," << b.binding
              << ") " << TypeName(b.type) << " x" << b.count << " " << b.name << "\n";
  if (shader.pushConstants) {
    const auto& p = *shader.pushConstants;
    std::cout << "  push " << p.name << " " << p.size << " bytes" << (p.used ? "" : " (unused)")
              << ":";
    for (const auto& f : p.fields) std::cout << " " << f.name << "@" << f.offset;
    std::cout << "\n";
  }
}

const whzcore::ShaderBinding* Find(const ShaderInterface& s, const char* name) {
  const auto* b = s.find(name);
  Check(b != nullptr, s.entryPoint + " lacks " + name);
  return b;
}

// A reflected struct against a C++ struct: size and every listed field's
// offset and size. List every field: a C++ field the shader lacks fails.
struct Field {
  const char* name;
  size_t offset, size;
};
#define FIELD(Type, member) Field{#member, offsetof(Type, member), sizeof(Type::member)}
void CheckFields(const std::string& label, uint32_t size,
                 const std::vector<whzcore::ShaderField>& reflected, size_t cppSize,
                 const std::vector<Field>& fields) {
  Check(size == cppSize, label + ": " + std::to_string(size) + " bytes, C++ " +
                             std::to_string(cppSize));
  for (const auto& f : fields) {
    const auto it = std::find_if(reflected.begin(), reflected.end(),
                                 [&](const auto& b) { return b.name == f.name; });
    if (it == reflected.end()) {
      Check(false, label + " has no field " + f.name);
      continue;
    }
    Check(it->offset == f.offset && it->size == f.size,
          label + "." + f.name + " at " + std::to_string(it->offset) + "+" +
              std::to_string(it->size) + ", C++ " + std::to_string(f.offset) + "+" +
              std::to_string(f.size));
  }
}
void CheckFields(const ShaderInterface& shader, size_t size, const std::vector<Field>& fields) {
  const std::string label = shader.entryPoint + " push constants";
  if (!shader.pushConstants) return Check(false, label + " missing");
  CheckFields(label, shader.pushConstants->size, shader.pushConstants->fields, size, fields);
}
// The fields of a reflected struct type layout (uniform data offsets).
std::vector<whzcore::ShaderField> Fields(slang::TypeLayoutReflection* type) {
  std::vector<whzcore::ShaderField> fields;
  for (unsigned i = 0; i < type->getFieldCount(); ++i) {
    auto* f = type->getFieldByIndex(i);
    fields.push_back({f->getName(), uint32_t(f->getOffset(slang::ParameterCategory::Uniform)),
                      uint32_t(f->getTypeLayout()->getSize(slang::ParameterCategory::Uniform))});
  }
  return fields;
}
slang::TypeLayoutReflection* FieldType(slang::TypeLayoutReflection* type, const char* name) {
  for (unsigned i = 0; i < type->getFieldCount(); ++i)
    if (std::strcmp(type->getFieldByIndex(i)->getName(), name) == 0)
      return type->getFieldByIndex(i)->getTypeLayout();
  throw std::runtime_error(std::string("no field ") + name);
}
void CheckStruct(const std::string& label, slang::TypeLayoutReflection* type, size_t cppSize,
                 const std::vector<Field>& fields) {
  CheckFields(label, uint32_t(type->getSize(slang::ParameterCategory::Uniform)), Fields(type),
              cppSize, fields);
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: ShaderReflectionTest ENGINE_SHADER_DIR [--dump]\n";
    return 2;
  }
  const bool dump = argc > 2 && std::strcmp(argv[2], "--dump") == 0;
  Compiler compiler(argv[1]);
  std::map<std::string, ShaderInterface> shaders;
  const std::vector<std::pair<std::string, std::string>> entries = {
      {"brdf_lut.slang", "main"},
      {"hierarchicaldepthgen.slang", "main"},
      {"shadow_nearest.slang", "main"},
      {"ssao.slang", "main"},
      {"fullscreen.slang", "vertexMain"},
      {"taa.slang", "fragmentMain"},
      {"skinning.slang", "main"},
      {"culling.slang", "main"},
      {"environment.slang", "equirectToCube"},
      {"environment.slang", "prefilterGGX"},
      {"lighting.slang", "fragmentMain"},
      {"lighting.slang", "fragmentDirect"},
      {"display.slang", "fragmentMain"},
      {"lines.slang", "vertexMain"},
      {"lines.slang", "fragmentMain"},
      {"selection.slang", "markMain"},
      {"selection.slang", "outlineMain"},
      {"gbuffer.slang", "vertexMain"},
      {"gbuffer.slang", "fragmentWithPicking"},
      {"shadowPass.slang", "vertexMain"},
      {"shadowPass.slang", "vertexMasked"},
      {"shadowPass.slang", "fragmentMain"},
  };
  for (const auto& [file, entry] : entries) {
    try {
      auto shader = compiler.reflect(file, entry);
      if (dump) Dump(file, shader);
      // Round trip through the SPIR-V cache format.
      const auto bytes = whzcore::serialize(shader);
      Check(whzcore::serialize(whzcore::deserializeShaderInterface(bytes)) == bytes,
            file + " " + entry + ": serialization round trip");
      shaders[file + ":" + entry] = std::move(shader);
    } catch (const std::exception& e) {
      Check(false, file + " " + entry + ": " + e.what());
    }
  }
  if (failures) return 1;
  auto at = [&](const char* key) -> const ShaderInterface& { return shaders.at(key); };

  // Descriptor type mapping.
  if (const auto* b = Find(at("ssao.slang:main"), "gBufferDepth"))
    Check(b->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && b->used, "Sampler2D mapping");
  if (const auto* b = Find(at("ssao.slang:main"), "outputHorizon"))
    Check(b->type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, "RWTexture2D mapping");
  if (const auto* b = Find(at("ssao.slang:main"), "frame"))
    Check(b->type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && b->binding == 4,
          "ConstantBuffer mapping and FRAME_BINDING");
  if (const auto* b = Find(at("gbuffer.slang:fragmentWithPicking"), "bindlessBuffers"))
    Check(b->type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER && b->count == 5,
          "ByteAddressBuffer[5] mapping");
  if (const auto* b = Find(at("gbuffer.slang:fragmentWithPicking"), "BindlessImage2D"))
    Check(b->type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE && b->count == 0,
          "unbounded Texture2D[] mapping");
  if (const auto* b = Find(at("gbuffer.slang:fragmentWithPicking"), "BindlessSampler"))
    Check(b->type == VK_DESCRIPTOR_TYPE_SAMPLER && b->count == 32, "SamplerState[32] mapping");
  if (const auto* b = Find(at("gbuffer.slang:vertexMain"), "pickingIds"))
    Check(!b->used, "the vertex stage does not use pickingIds");

  // Layouts the passes build from reflection.
  struct Built {
    std::vector<const char*> stages;
    whzcore::LayoutOptions options;
  };
  const std::vector<Built> built = {
      {{"brdf_lut.slang:main"}, {}},
      {{"hierarchicaldepthgen.slang:main"}, {}},
      {{"shadow_nearest.slang:main"}, {}},
      {{"ssao.slang:main"}, {}},
      {{"fullscreen.slang:vertexMain", "taa.slang:fragmentMain"}, {}},
      {{"skinning.slang:main"}, {}},
      {{"culling.slang:main"}, {}},
      {{"environment.slang:equirectToCube"}, {}},
      {{"environment.slang:prefilterGGX"}, {}},
      {{"fullscreen.slang:vertexMain", "lighting.slang:fragmentMain"}, {{}, true}},
      {{"fullscreen.slang:vertexMain", "lighting.slang:fragmentDirect"}, {{}, true}},
      {{"fullscreen.slang:vertexMain", "display.slang:fragmentMain"}, {}},
      {{"lines.slang:vertexMain", "lines.slang:fragmentMain"}, {}},
      {{"fullscreen.slang:vertexMain", "selection.slang:markMain"}, {}},
      {{"fullscreen.slang:vertexMain", "selection.slang:outlineMain"}, {}},
  };
  for (const auto& b : built) {
    std::vector<const ShaderInterface*> stages;
    std::string name;
    for (const char* key : b.stages) {
      stages.push_back(&at(key));
      name += std::string(name.empty() ? "" : "+") + key;
    }
    try {
      const auto layout = whzcore::buildLayout(stages, b.options, name);
      whzcore::checkLayout(stages, layout, name);  // A built layout fits its stages.
    } catch (const std::exception& e) {
      Check(false, e.what());
    }
  }
  {
    // Lighting keeps every declared binding: both pipelines share writes.
    const ShaderInterface* stages[] = {&at("lighting.slang:fragmentDirect")};
    const auto layout = whzcore::buildLayout(stages, {{}, true}, "lighting direct");
    Check(layout.sets.size() == 1 && layout.sets[0].bindings.size() == 19,
          "lighting keeps all 19 bindings, got " +
              std::to_string(layout.sets.empty() ? 0 : layout.sets[0].bindings.size()));
  }

  // The deferred layout fits the G-buffer and shadow stages; material shaders
  // are checked against it in MaterialGeneratorTest and at pipeline creation.
  for (bool shadow : {false, true}) {
    const auto layout = whzengine::DeferredShading::layout(1024, shadow);
    const std::vector<const char*> keys =
        shadow ? std::vector<const char*>{"shadowPass.slang:vertexMain",
                                          "shadowPass.slang:vertexMasked",
                                          "shadowPass.slang:fragmentMain"}
               : std::vector<const char*>{"gbuffer.slang:vertexMain",
                                          "gbuffer.slang:fragmentWithPicking"};
    for (const char* key : keys) {
      const ShaderInterface* stages[] = {&at(key)};
      try {
        whzcore::checkLayout(stages, layout, key);
      } catch (const std::exception& e) {
        Check(false, e.what());
      }
    }
  }

  // checkLayout and buildLayout report mismatches by parameter name.
  {
    const ShaderInterface* ssao[] = {&at("ssao.slang:main")};
    const auto good = whzcore::buildLayout(ssao, {}, "ssao");
    auto edit = [&](auto&& change) {
      auto layout = good;
      change(layout);
      return layout;
    };
    // Parameters by name, so these cases follow the shader's binding numbers.
    const auto& radiance = *at("ssao.slang:main").find("directRadiance");
    const auto& frame = *at("ssao.slang:main").find("frame");
    auto slot = [](const whzcore::ShaderBinding& b) {
      return "'" + b.name + "' (set " + std::to_string(b.set) + ", binding " +
             std::to_string(b.binding) + ")";
    };
    auto binding = [](whzcore::PipelineLayoutDescriptor& l,
                      const whzcore::ShaderBinding& b) -> auto& {
      for (auto& x : l.sets.at(b.set).bindings)
        if (x.binding == b.binding) return x;
      throw std::logic_error("no binding " + b.name);
    };
    Check(Throws([&] {
            whzcore::checkLayout(ssao, edit([&](auto& l) {
              std::erase_if(l.sets.at(radiance.set).bindings,
                            [&](auto& b) { return b.binding == radiance.binding; });
            }), "missing");
          }, slot(radiance) + " is missing"),
          "missing binding is reported");
    Check(Throws([&] {
            whzcore::checkLayout(ssao, edit([&](auto& l) {
              binding(l, radiance).descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            }), "type");
          }, slot(radiance) + " is descriptor type"),
          "wrong descriptor type is reported");
    Check(Throws([&] {
            whzcore::checkLayout(ssao, edit([&](auto& l) {
              binding(l, frame).stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
            }), "stage");
          }, slot(frame) + " is not visible"),
          "missing stage is reported");
    Check(Throws([&] {
            whzcore::checkLayout(ssao, edit([&](auto& l) { l.pushConstants.at(0).size = 16; }),
                                 "push");
          }, "push constant block 'pushConstant'"),
          "too small push constant range is reported");
    const ShaderInterface* gbuffer[] = {&at("gbuffer.slang:fragmentWithPicking")};
    Check(Throws([&] { whzcore::buildLayout(gbuffer, {}, "bindless"); },
                 "unbounded array 'BindlessImage2D'"),
          "unbounded array without capacity is reported");
    Check(Throws([&] { whzcore::buildLayout(ssao, {{{"typo", 8}}}, "capacity"); },
                 "capacity given for 'typo'"),
          "capacity for an unknown parameter is reported");
  }

  // C++ push constant structs against the shader blocks.
  CheckFields(at("ssao.slang:main"), sizeof(whzengine::SSAOPass::Constants),
              {FIELD(whzengine::SSAOPass::Constants, projection),
               FIELD(whzengine::SSAOPass::Constants, resolution),
               FIELD(whzengine::SSAOPass::Constants, frameIdx),
               FIELD(whzengine::SSAOPass::Constants, radius)});
  CheckFields(at("taa.slang:fragmentMain"), sizeof(whzengine::TAAPass::Constants),
              {FIELD(whzengine::TAAPass::Constants, reprojection),
               FIELD(whzengine::TAAPass::Constants, invResolution),
               FIELD(whzengine::TAAPass::Constants, historyWeight),
               FIELD(whzengine::TAAPass::Constants, clearDepth),
               FIELD(whzengine::TAAPass::Constants, stillWeight)});
  CheckFields(at("skinning.slang:main"), sizeof(whzengine::SkinningPass::Constants),
              {FIELD(whzengine::SkinningPass::Constants, count),
               FIELD(whzengine::SkinningPass::Constants, restAttributesOffset),
               FIELD(whzengine::SkinningPass::Constants, attributesOffset)});

  // C++ structs the shaders read from buffers.
  try {
    using whzengine::detail::FrameData;
    auto ssao = compiler.link("ssao.slang", "main");
    slang::ProgramLayout* layout = ssao->getLayout();
    slang::TypeLayoutReflection* frame = nullptr;
    for (unsigned i = 0; i < layout->getParameterCount(); ++i)
      if (std::strcmp(layout->getParameterByIndex(i)->getName(), "frame") == 0)
        frame = layout->getParameterByIndex(i)->getTypeLayout()->getElementTypeLayout();
    if (!frame) throw std::runtime_error("ssao.slang has no frame");
    CheckStruct("Frame", frame, sizeof(FrameData),
                {FIELD(FrameData, view), FIELD(FrameData, camera), FIELD(FrameData, settings),
                 FIELD(FrameData, ambientCount), FIELD(FrameData, lights),
                 FIELD(FrameData, inverseViewRotationProjection), FIELD(FrameData, dome),
                 FIELD(FrameData, noise), FIELD(FrameData, viewRotationProjection)});
    CheckStruct("Frame.lights[]", FieldType(frame, "lights")->getElementTypeLayout(),
                sizeof(FrameData::Light),
                {FIELD(FrameData::Light, position), FIELD(FrameData::Light, direction),
                 FIELD(FrameData::Light, color), FIELD(FrameData::Light, cone),
                 FIELD(FrameData::Light, shadow), FIELD(FrameData::Light, shadowVp)});
    CheckStruct("Frame.dome", FieldType(frame, "dome"), sizeof(FrameData::Dome),
                {FIELD(FrameData::Dome, rotation), FIELD(FrameData::Dome, scaleMips),
                 FIELD(FrameData::Dome, flags), FIELD(FrameData::Dome, irradiance)});

    // Storage buffer records: read through ByteAddressBuffer.Load<T> or a
    // StructuredBuffer, both with std430 rules on Vulkan.
    auto gbuffer = compiler.link("gbuffer.slang", "vertexMain");
    slang::ProgramLayout* g = gbuffer->getLayout();
    auto record = [&](const char* name) {
      auto* type = g->findTypeByName(name);
      if (!type) throw std::runtime_error(std::string("no type ") + name);
      return g->getTypeLayout(type, slang::LayoutRules::DefaultStructuredBuffer);
    };
    using whzengine::MaterialHeader;
    CheckStruct("MaterialHeader", record("MaterialHeader"), sizeof(MaterialHeader),
                {FIELD(MaterialHeader, baseColor), FIELD(MaterialHeader, emission),
                 FIELD(MaterialHeader, roughness), FIELD(MaterialHeader, flags),
                 FIELD(MaterialHeader, shaderKey), FIELD(MaterialHeader, paramOffset),
                 FIELD(MaterialHeader, reserved)});
    using whzengine::DrawTransform;
    CheckStruct("DrawTransform", record("DrawTransform"), sizeof(DrawTransform),
                {FIELD(DrawTransform, model), FIELD(DrawTransform, normal),
                 FIELD(DrawTransform, handedness)});
    using whzengine::DefaultMaterialParams;
    CheckStruct("DefaultMaterialParams", record("DefaultMaterialParams"),
                sizeof(DefaultMaterialParams),
                {FIELD(DefaultMaterialParams, textures), FIELD(DefaultMaterialParams, samplers)});
  } catch (const std::exception& e) {
    Check(false, std::string("struct layouts: ") + e.what());
  }

  if (failures) return 1;
  std::cout << "ShaderReflection OK (" << shaders.size() << " entry points)\n";
  return 0;
}
