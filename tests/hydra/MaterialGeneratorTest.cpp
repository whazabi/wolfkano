// M3 of materialx-implementation-plan.md: Wolfi's MaterialX code generation
// (genwolfi).
// - Generates G-buffer shaders for the MaterialX examples and Wolfi's own
//   fixtures and compiles them with the engine's shader compiler.
// - Shader keys: equivalent materials share one, other graph shapes do not.
// - Parameter blocks: values, texture bindings and primvars, and a GPU round
//   trip through each shader's own wolfiLoadParams.
#include <MaterialXFormat/XmlIo.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "core/Buffer.h"
#include "core/Context.h"
#include "core/Pipeline.h"
#include "core/ShaderCompiler.h"
#include "engine/DeferredShading.h"
#include "engine/MeshData.h"
#include "engine/SamplerTable.h"
#include "engine/material/MaterialGenerator.h"

namespace fs = std::filesystem;
namespace mx = MaterialX;
using namespace whzengine::material;

namespace {
int failures = 0;
void Fail(const std::string& message) {
  std::cerr << "FAIL: " << message << "\n";
  ++failures;
}

mx::DocumentPtr Read(const fs::path& file) {
  auto document = mx::createDocument();
  mx::readFromXmlFile(document, file.string());
  return document;
}

std::vector<fs::path> Materials(const fs::path& directory) {
  std::vector<fs::path> files;
  for (const auto& entry : fs::directory_iterator(directory))
    if (entry.path().extension() == ".mtlx") files.push_back(entry.path());
  std::sort(files.begin(), files.end());
  return files;
}

const ParameterField* Field(const MaterialInstance& instance, const std::string& name) {
  for (const auto& field : instance.shader->layout.fields)
    if (field.name == name) return &field;
  return nullptr;
}

template <typename T>
T Value(const MaterialInstance& instance, const std::string& name) {
  T value{};
  if (const ParameterField* field = Field(instance, name))
    std::memcpy(&value, instance.params.data() + field->offset, sizeof(T));
  else
    Fail("no parameter " + name);
  return value;
}

bool Uses(const MaterialInstance& instance, const PrimvarBinding& binding) {
  return std::find(instance.primvars.begin(), instance.primvars.end(), binding) !=
         instance.primvars.end();
}

// A compute entry point that stores every parameter wolfiLoadParams read
// back at its offset, in the CPU's layout.
std::string RoundTripSource(const MaterialShader& shader) {
  std::string body;
  for (const auto& field : shader.layout.fields) {
    const std::string at = "header.paramOffset + " + std::to_string(field.offset);
    const std::string& type = field.type;
    std::string store;
    if (type == "float") store = "roundTrip.Store(" + at + ", asuint(" + field.name + "))";
    else if (type == "integer" || type == "string")
      store = "roundTrip.Store(" + at + ", asuint(" + field.name + "))";
    else if (type == "boolean") store = "roundTrip.Store(" + at + ", " + field.name + " ? 1u : 0u)";
    else if (type == "vector2") store = "roundTrip.Store2(" + at + ", asuint(" + field.name + "))";
    else if (type == "vector3" || type == "color3")
      store = "roundTrip.Store3(" + at + ", asuint(" + field.name + "))";
    else if (type == "vector4" || type == "color4")
      store = "roundTrip.Store4(" + at + ", asuint(" + field.name + "))";
    else if (type == "filename")
      store = "roundTrip.Store2(" + at + ", uint2(asuint(" + field.name + ".image), asuint(" +
              field.name + ".sampler)))";
    else if (type == "matrix33" || type == "matrix44") {
      const int rows = type == "matrix33" ? 3 : 4;
      for (int row = 0; row < rows; ++row)
        store += std::string(row ? ";\n  " : "") + "roundTrip.Store" + std::to_string(rows) +
                 "(" + at + " + " + std::to_string(row * rows * 4) + ", asuint(" + field.name +
                 "[" + std::to_string(row) + "]))";
    }
    body += "  " + store + ";\n";
  }
  return shader.source + R"(
[[vk::binding(4, 3)]] RWByteAddressBuffer roundTrip;
[shader("compute")]
[numthreads(1, 1, 1)]
void roundTripMain() {
  const MaterialHeader header = LoadMaterialHeader(0);
  wolfiLoadParams(header);
)" + body + "}\n";
}
}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> args;
  bool validate = false;
  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--validate") validate = true;
    else args.emplace_back(argv[i]);
  }
  if (args.size() < 4) {
    std::cerr << "usage: MaterialGeneratorTest LIBRARY_ROOT SHADERS EXAMPLES FIXTURES "
                 "[DUMP_DIR] [--validate]\n";
    return 2;
  }
  const fs::path root = args[0], shaders = args[1], examples = args[2], fixtures = args[3];
  const fs::path dumpDir = args.size() > 4 ? fs::path(args[4]) : fs::path();
  if (!dumpDir.empty()) fs::create_directories(dumpDir);

  std::string error;
  const auto library = MaterialLibrary::Load(root, &error);
  if (!library) {
    std::cerr << "FAIL: " << error << "\n";
    return 1;
  }
  MaterialGenerator generator(library);
  whzcore::ShaderCompiler compiler({shaders.string()});

  std::map<std::string, MaterialInstance> instances;
  std::vector<fs::path> files = Materials(examples);
  for (const auto& file : Materials(fixtures)) files.push_back(file);
  for (const auto& file : Materials(fixtures / "keys")) files.push_back(file);
  for (const auto& file : files) {
    const std::string name = file.stem().string();
    const auto document = Read(file);
    for (const auto& material : document->getMaterialNodes()) {
      const std::string label = name + "/" + material->getName();
      MaterialInstance instance;
      try {
        instance = generator.Generate(material);
      } catch (const std::exception& e) {
        Fail(label + ": " + e.what());
        continue;
      }
      const std::string source = GBufferModuleSource(*instance.shader);
      if (!dumpDir.empty()) std::ofstream(dumpDir / (name + ".slang")) << source;
      try {
        // Each entry point must fit the layout it borrows at runtime
        // (DeferredShading::materialPipeline).
        for (const char* entry : {"fragmentMain", "fragmentWithPicking", "fragmentShadow"}) {
          const auto compiled = compiler.compile("material_" + name, source, entry);
          const whzcore::ShaderInterface* stages[] = {&compiled.interface};
          const bool shadow = std::string(entry) == "fragmentShadow";
          whzcore::checkLayout(stages, whzengine::DeferredShading::layout(1, shadow),
                               "material_" + name + " " + entry);
        }
      } catch (const std::exception& e) {
        Fail(label + ": compile failed: " + e.what());
        continue;
      }
      std::cout << "ok " << label << ": key " << std::hex << instance.shader->key << std::dec
                << ", " << instance.shader->layout.fields.size() << " parameters ("
                << instance.shader->layout.size << " bytes), " << instance.textures.size()
                << " textures, " << source.size() << " bytes of source\n";
      for (const auto& warning : instance.warnings) std::cout << "  warning: " << warning << "\n";
      instances[name] = std::move(instance);
    }
  }
  auto instance = [&](const std::string& name) -> const MaterialInstance* {
    const auto it = instances.find(name);
    if (it == instances.end()) Fail("no material " + name);
    return it == instances.end() ? nullptr : &it->second;
  };

  // Keys: values, names, node graph layout and input order do not matter;
  // connections do.
  {
    const auto *brass = instance("standard_surface_brass_tiled"),
               *equivalent = instance("brass_equivalent"), *reshaped = instance("brass_reshaped"),
               *unlit = instance("surface_unlit_textured"),
               *resampled = instance("unlit_resampled");
    if (brass && equivalent && reshaped && unlit && resampled) {
      if (equivalent->shader->key != brass->shader->key ||
          equivalent->shader->source != brass->shader->source)
        Fail("an equivalent brass material changed the shader");
      if (equivalent->params == brass->params) Fail("re-valued brass kept its parameters");
      if (reshaped->shader->key == brass->shader->key) Fail("a new connection kept the key");
      if (resampled->shader->key != unlit->shader->key)
        Fail("texture sampling or values changed the unlit shader");
      for (const char* open : {"open_pbr_carpaint", "open_pbr_velvet"})
        if (const auto* other = instance(open);
            other && other->shader->key != instance("open_pbr_aluminum_brushed")->shader->key)
          Fail(std::string(open) + ": constant OpenPBR materials should share a shader");
      if (brass->shader->key == instance("standard_surface_wood_tiled")->shader->key ||
          brass->shader->key == instance("usd_preview_surface_brass_tiled")->shader->key)
        Fail("different surface shaders share a key");

      // Values, textures and primvars of the unlit fixtures.
      using whzengine::SamplerAddress;
      using whzengine::SamplerFilter;
      using whzengine::SamplerIndex;
      if (Value<float>(*unlit, "emission") != 2.f || Value<float>(*unlit, "opacity") != .75f ||
          Value<float>(*resampled, "emission") != .5f)
        Fail("unlit parameter values");
      if (unlit->textures.size() != 1 || resampled->textures.size() != 1) {
        Fail("unlit texture bindings");
      } else {
        const TextureBinding& texture = unlit->textures[0];
        if (texture.file != "emission.png" || texture.colorspace != "srgb_texture" ||
            texture.sampler !=
                SamplerIndex(SamplerAddress::Clamp, SamplerAddress::Mirror, SamplerFilter::Nearest) ||
            resampled->textures[0].sampler !=
                SamplerIndex(SamplerAddress::Border, SamplerAddress::Repeat, SamplerFilter::Linear))
          Fail("unlit texture binding: " + texture.file + " " + texture.colorspace + " " +
               std::to_string(texture.sampler));
        int32_t stored[2];
        std::memcpy(stored, unlit->params.data() + texture.offset, sizeof(stored));
        if (stored[0] != -1 || stored[1] != int32_t(texture.sampler))
          Fail("unlit texture parameter should hold image -1 and its sampler");
      }
      if (!Uses(*unlit, {"", VertexSlot::Texcoord0}) || unlit->primvars.size() != 1)
        Fail("unlit should read texture coordinate set 0 only");
    }
    if (const auto* mix = instance("mix_surfaces")) {
      if (!Uses(*mix, {"st", VertexSlot::Texcoord0}) || !Uses(*mix, {"", VertexSlot::Color0}))
        Fail("mix should read primvar st and vertex color");
    }
    std::cout << "PASS: shader keys, parameter values, texture bindings and primvars\n";
  }

  // Layouts: every shader's wolfiLoadParams reads back the CPU's bytes.
  {
    auto context = std::make_shared<whzcore::Context>(
        nullptr,
        validate ? std::vector<std::string>{"VK_LAYER_KHRONOS_validation"}
                 : std::vector<std::string>{},
        std::vector<std::string>{},
        std::vector<std::string>{}, VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
    auto queue = context->createGraphicsCommandQueue(1, 1);
    constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
    for (const auto& [name, instance] : instances) {
      const MaterialShader& shader = *instance.shader;
      whzcore::CompiledEntryPoint compiled;
      try {
        compiled = compiler.compile("round_trip_" + name, RoundTripSource(shader), "roundTripMain");
      } catch (const std::exception& e) {
        Fail(name + ": round-trip shader: " + e.what());
        continue;
      }
      // Contiguous sets up to the material buffers (set 3), like the G-buffer layout.
      auto pipeline = whzcore::Pipeline::createCompute(*context, {
          .sets = {{0, {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, compute}}},
                   {1, {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, compute}}},
                   {2, {{0, VK_DESCRIPTOR_TYPE_SAMPLER, 1, compute}}},
                   {3,
                    {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5, compute},
                     {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, compute}}}},
          .computeShader = context->createShaderModule(compiled.spirv, std::move(compiled.interface)),
      });
      // One record: header, then the parameter block.
      whzengine::MaterialHeader header;
      header.paramOffset = sizeof(header);
      std::vector<std::byte> record(sizeof(header) + instance.params.size());
      std::memcpy(record.data(), &header, sizeof(header));
      std::memcpy(record.data() + sizeof(header), instance.params.data(), instance.params.size());
      auto materials = context->createPersistentBuffer(record.size(),
                                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
      materials->copyDataToBuffer(record.data(), record.size());
      materials->upload();
      auto result = context->createReadbackBuffer(record.size(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
      auto set = pipeline->allocateDescriptorSet(3);
      const std::array<VkDescriptorBufferInfo, 5> buffers{
          {{materials->vkBuffer(), 0, VK_WHOLE_SIZE}, {materials->vkBuffer(), 0, VK_WHOLE_SIZE},
           {materials->vkBuffer(), 0, VK_WHOLE_SIZE}, {materials->vkBuffer(), 0, VK_WHOLE_SIZE},
           {materials->vkBuffer(), 0, VK_WHOLE_SIZE}}};
      const VkDescriptorBufferInfo output{result->vkBuffer(), 0, VK_WHOLE_SIZE};
      const std::array writes{
          whzcore::Pipeline::bufferDescriptorWrite(set, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                                   buffers),
          whzcore::Pipeline::bufferDescriptorWrite(set, 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                                   std::span(&output, 1))};
      pipeline->updateDescriptorSets(writes);
      auto cmd = queue.getCmdBufferToBegin();
      pipeline->bind(cmd);
      pipeline->bindDescriptorSets(cmd, std::span(&set, 1), 3);
      context->vk().vkCmdDispatch(cmd, 1, 1, 1);
      VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      context->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                         VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr,
                                         0, nullptr);
      queue.endCmdBuffer(cmd);
      VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      info.commandBufferCount = 1;
      info.pCommandBuffers = &cmd;
      queue.submit(&info);
      queue.waitForCompletion();
      result->invalidate();
      const auto* bytes = static_cast<const std::byte*>(result->map()) + sizeof(header);
      for (const auto& field : shader.layout.fields)
        if (std::memcmp(bytes + field.offset, instance.params.data() + field.offset,
                        field.size) != 0)
          Fail(name + ": parameter " + field.name + " (" + field.type +
               ") did not round-trip");
      pipeline->freeDescriptorSet(set);
    }
    std::cout << "PASS: parameter layouts round-trip through wolfiLoadParams ("
              << instances.size() << " materials)\n";
  }
  if (failures) {
    std::cerr << failures << " failure(s)\n";
    return 1;
  }
  return 0;
}
