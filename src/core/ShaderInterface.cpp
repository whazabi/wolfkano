#include "ShaderInterface.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <sstream>
#include <stdexcept>

#include "SlangInclude.h"

namespace whzcore {
namespace {

VkShaderStageFlagBits StageBit(SlangStage stage) {
  switch (stage) {
    case SLANG_STAGE_VERTEX: return VK_SHADER_STAGE_VERTEX_BIT;
    case SLANG_STAGE_HULL: return VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;
    case SLANG_STAGE_DOMAIN: return VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
    case SLANG_STAGE_GEOMETRY: return VK_SHADER_STAGE_GEOMETRY_BIT;
    case SLANG_STAGE_FRAGMENT: return VK_SHADER_STAGE_FRAGMENT_BIT;
    case SLANG_STAGE_COMPUTE: return VK_SHADER_STAGE_COMPUTE_BIT;
    case SLANG_STAGE_AMPLIFICATION: return VK_SHADER_STAGE_TASK_BIT_EXT;
    case SLANG_STAGE_MESH: return VK_SHADER_STAGE_MESH_BIT_EXT;
    case SLANG_STAGE_RAY_GENERATION: return VK_SHADER_STAGE_RAYGEN_BIT_KHR;
    case SLANG_STAGE_INTERSECTION: return VK_SHADER_STAGE_INTERSECTION_BIT_KHR;
    case SLANG_STAGE_ANY_HIT: return VK_SHADER_STAGE_ANY_HIT_BIT_KHR;
    case SLANG_STAGE_CLOSEST_HIT: return VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
    case SLANG_STAGE_MISS: return VK_SHADER_STAGE_MISS_BIT_KHR;
    case SLANG_STAGE_CALLABLE: return VK_SHADER_STAGE_CALLABLE_BIT_KHR;
    default: throw std::runtime_error("Unsupported Slang stage " + std::to_string(stage));
  }
}

// The descriptor type of a (non-array) parameter type, or MAX_ENUM if it has none.
VkDescriptorType DescriptorType(slang::TypeLayoutReflection* type) {
  switch (type->getKind()) {
    case slang::TypeReflection::Kind::ConstantBuffer:
      return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    case slang::TypeReflection::Kind::ShaderStorageBuffer:
      return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case slang::TypeReflection::Kind::SamplerState:
      return VK_DESCRIPTOR_TYPE_SAMPLER;
    case slang::TypeReflection::Kind::Resource: break;
    default: return VK_DESCRIPTOR_TYPE_MAX_ENUM;
  }
  const SlangResourceShape shape = type->getResourceShape();
  const bool writable = type->getResourceAccess() != SLANG_RESOURCE_ACCESS_READ;
  switch (shape & SLANG_RESOURCE_BASE_SHAPE_MASK) {
    case SLANG_STRUCTURED_BUFFER:
    case SLANG_BYTE_ADDRESS_BUFFER:
      return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case SLANG_TEXTURE_BUFFER:
      return writable ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER
                      : VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
    case SLANG_ACCELERATION_STRUCTURE:
      return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    case SLANG_TEXTURE_1D:
    case SLANG_TEXTURE_2D:
    case SLANG_TEXTURE_3D:
    case SLANG_TEXTURE_CUBE:
      if (shape & SLANG_TEXTURE_COMBINED_FLAG) return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      return writable ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    default: return VK_DESCRIPTOR_TYPE_MAX_ENUM;
  }
}

bool LocationUsed(slang::IMetadata* metadata, SlangParameterCategory category, unsigned space,
                  unsigned index) {
  bool used = true;  // Without metadata, assume every declared parameter is used.
  if (metadata && SLANG_FAILED(metadata->isParameterLocationUsed(category, space, index, used)))
    used = true;
  return used;
}

ShaderPushConstants PushConstants(slang::VariableLayoutReflection* parameter) {
  ShaderPushConstants block;
  block.name = parameter->getName() ? parameter->getName() : "";
  auto* element = parameter->getTypeLayout()->getElementTypeLayout();
  if (!element) return block;
  block.size = uint32_t(element->getSize(slang::ParameterCategory::Uniform));
  for (unsigned i = 0; i < element->getFieldCount(); ++i) {
    auto* field = element->getFieldByIndex(i);
    block.fields.push_back({field->getName() ? field->getName() : "",
                            uint32_t(field->getOffset(slang::ParameterCategory::Uniform)),
                            uint32_t(field->getTypeLayout()->getSize(
                                slang::ParameterCategory::Uniform))});
  }
  return block;
}

std::string DescribeBinding(const ShaderBinding& b) {
  return "'" + b.name + "' (set " + std::to_string(b.set) + ", binding " +
         std::to_string(b.binding) + ")";
}

[[noreturn]] void ThrowErrors(const std::string& what, const std::string& pipelineName,
                              const std::vector<std::string>& errors) {
  std::ostringstream message;
  message << what << " for pipeline '" << pipelineName << "':";
  for (const auto& error : errors) message << "\n  " << error;
  throw std::invalid_argument(message.str());
}

// --- Serialization: little-endian words and length-prefixed strings. ---
constexpr uint32_t kMagic = 0x46495357;  // "WSIF"
constexpr uint32_t kVersion = 1;

struct Writer {
  std::vector<uint8_t> data;
  void u32(uint32_t v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    data.insert(data.end(), p, p + 4);
  }
  void str(const std::string& s) {
    u32(uint32_t(s.size()));
    data.insert(data.end(), s.begin(), s.end());
  }
};

struct Reader {
  std::span<const uint8_t> data;
  size_t at = 0;
  void need(size_t n) const {
    if (data.size() - at < n) throw std::runtime_error("Truncated shader interface");
  }
  uint32_t u32() {
    need(4);
    uint32_t v;
    std::memcpy(&v, data.data() + at, 4);
    at += 4;
    return v;
  }
  std::string str() {
    const uint32_t n = u32();
    need(n);
    std::string s(reinterpret_cast<const char*>(data.data() + at), n);
    at += n;
    return s;
  }
};

}  // namespace

const ShaderBinding* ShaderInterface::find(std::string_view name) const {
  for (const auto& binding : bindings)
    if (binding.name == name) return &binding;
  return nullptr;
}

const VkDescriptorSetLayoutBinding* PipelineLayoutDescriptor::findBinding(
    uint32_t set, uint32_t binding) const {
  const auto setIt = std::ranges::find(sets, set, &DescriptorSetDescriptor::set);
  if (setIt == sets.end()) return nullptr;
  const auto bindingIt =
      std::ranges::find(setIt->bindings, binding, &VkDescriptorSetLayoutBinding::binding);
  return bindingIt == setIt->bindings.end() ? nullptr : &*bindingIt;
}

ShaderInterface reflectEntryPoint(slang::IComponentType& linked) {
  slang::ProgramLayout* layout = linked.getLayout();
  if (!layout || layout->getEntryPointCount() < 1)
    throw std::runtime_error("Slang program has no entry point layout");
  ShaderInterface shader;
  slang::EntryPointReflection* entry = layout->getEntryPointByIndex(0);
  shader.entryPoint = entry->getName() ? entry->getName() : "";
  shader.stage = StageBit(entry->getStage());

  Slang::ComPtr<slang::IMetadata> metadata;
  Slang::ComPtr<slang::IBlob> diagnostic;
  if (SLANG_FAILED(linked.getEntryPointMetadata(0, 0, metadata.writeRef(),
                                                diagnostic.writeRef())))
    metadata = nullptr;

  std::vector<std::string> errors;
  for (unsigned i = 0; i < layout->getParameterCount(); ++i) {
    slang::VariableLayoutReflection* parameter = layout->getParameterByIndex(i);
    const std::string name = parameter->getName() ? parameter->getName() : "";
    const auto category = parameter->getCategory();
    if (category == slang::ParameterCategory::SpecializationConstant ||
        SlangParameterCategory(category) == SLANG_PARAMETER_CATEGORY_NONE)
      continue;
    const unsigned space = unsigned(parameter->getBindingSpace(category));
    const unsigned index = unsigned(parameter->getOffset(category));
    if (category == slang::ParameterCategory::PushConstantBuffer) {
      if (shader.pushConstants) {
        errors.push_back("second push constant block '" + name + "'");
        continue;
      }
      // Usage comes from the SPIR-V (markPushConstantUse); assume it until then.
      shader.pushConstants = PushConstants(parameter);
      shader.pushConstants->used = true;
      continue;
    }
    if (category != slang::ParameterCategory::DescriptorTableSlot) {
      errors.push_back("parameter '" + name + "' has unsupported category " +
                       std::to_string(int(category)) +
                       " (only descriptors, push constants and specialization constants)");
      continue;
    }
    slang::TypeLayoutReflection* type = parameter->getTypeLayout();
    uint32_t count = 1;
    while (type->getKind() == slang::TypeReflection::Kind::Array) {
      const size_t elements = type->getElementCount();
      count = elements == SLANG_UNBOUNDED_SIZE ? 0 : count * uint32_t(elements);
      type = type->getElementTypeLayout();
    }
    const VkDescriptorType descriptor = DescriptorType(type);
    if (descriptor == VK_DESCRIPTOR_TYPE_MAX_ENUM) {
      errors.push_back("parameter '" + name + "' has a type with no descriptor mapping (" +
                       (type->getName() ? type->getName() : "?") + ")");
      continue;
    }
    shader.bindings.push_back(
        {name, space, index, descriptor, count,
         LocationUsed(metadata, SLANG_PARAMETER_CATEGORY_DESCRIPTOR_TABLE_SLOT, space, index)});
  }
  if (!errors.empty()) {
    std::ostringstream message;
    message << "Cannot reflect entry point '" << shader.entryPoint << "':";
    for (const auto& error : errors) message << "\n  " << error;
    throw std::runtime_error(message.str());
  }
  return shader;
}

void markPushConstantUse(ShaderInterface& shader, std::span<const uint32_t> spirv) {
  if (!shader.pushConstants) return;
  constexpr uint32_t kOpVariable = 59, kStorageClassPushConstant = 9;
  bool used = false;
  for (size_t i = 5; i < spirv.size();) {
    const uint32_t count = spirv[i] >> 16, opcode = spirv[i] & 0xffff;
    if (count == 0 || i + count > spirv.size())
      throw std::runtime_error("Malformed SPIR-V for " + shader.entryPoint);
    if (opcode == kOpVariable && count >= 4 && spirv[i + 3] == kStorageClassPushConstant)
      used = true;
    i += count;
  }
  shader.pushConstants->used = used;
}

std::vector<uint8_t> serialize(const ShaderInterface& shader) {
  Writer w;
  w.u32(kMagic);
  w.u32(kVersion);
  w.str(shader.entryPoint);
  w.u32(uint32_t(shader.stage));
  w.u32(uint32_t(shader.bindings.size()));
  for (const auto& b : shader.bindings) {
    w.str(b.name);
    w.u32(b.set);
    w.u32(b.binding);
    w.u32(uint32_t(b.type));
    w.u32(b.count);
    w.u32(b.used);
  }
  w.u32(shader.pushConstants ? 1 : 0);
  if (shader.pushConstants) {
    const auto& p = *shader.pushConstants;
    w.str(p.name);
    w.u32(p.size);
    w.u32(p.used);
    w.u32(uint32_t(p.fields.size()));
    for (const auto& f : p.fields) {
      w.str(f.name);
      w.u32(f.offset);
      w.u32(f.size);
    }
  }
  return std::move(w.data);
}

ShaderInterface deserializeShaderInterface(std::span<const uint8_t> data) {
  Reader r{data};
  if (r.u32() != kMagic || r.u32() != kVersion)
    throw std::runtime_error("Not a shader interface of this version");
  ShaderInterface shader;
  shader.entryPoint = r.str();
  shader.stage = VkShaderStageFlagBits(r.u32());
  shader.bindings.resize(r.u32());
  for (auto& b : shader.bindings) {
    b.name = r.str();
    b.set = r.u32();
    b.binding = r.u32();
    b.type = VkDescriptorType(r.u32());
    b.count = r.u32();
    b.used = r.u32() != 0;
  }
  if (r.u32()) {
    auto& p = shader.pushConstants.emplace();
    p.name = r.str();
    p.size = r.u32();
    p.used = r.u32() != 0;
    p.fields.resize(r.u32());
    for (auto& f : p.fields) {
      f.name = r.str();
      f.offset = r.u32();
      f.size = r.u32();
    }
  }
  if (r.at != data.size()) throw std::runtime_error("Trailing data after shader interface");
  return shader;
}

PipelineLayoutDescriptor buildLayout(std::span<const ShaderInterface* const> stages,
                                     const LayoutOptions& options,
                                     const std::string& pipelineName) {
  struct Slot {
    VkDescriptorSetLayoutBinding binding;
    const ShaderBinding* source;
  };
  std::map<uint32_t, std::map<uint32_t, Slot>> sets;
  std::vector<std::string> errors;
  std::vector<bool> capacityUsed(options.arrayCapacities.size(), false);
  VkPushConstantRange push{0, 0, 0};

  // Used bindings first: they must agree. Then, if kept, unused ones in the
  // slots still free, so a declaration no stage reads (e.g. the fullscreen
  // vertex stage's view of its fragment's sampler) never displaces one that
  // another stage uses.
  for (const bool used : {true, false}) {
    if (!used && !options.keepUnusedBindings) break;
    for (const ShaderInterface* stage : stages) {
      for (const auto& b : stage->bindings) {
        if (b.used != used) continue;
        auto& slots = sets[b.set];
        if (!used) {
          const auto taken = slots.find(b.binding);
          if (taken != slots.end() &&
              (taken->second.source->used || taken->second.source->name != b.name))
            continue;
        }
        uint32_t count = b.count;
        if (count == 0) {
          for (size_t i = 0; i < options.arrayCapacities.size(); ++i)
            if (options.arrayCapacities[i].first == b.name) {
              count = options.arrayCapacities[i].second;
              capacityUsed[i] = true;
            }
          if (count == 0) {
            errors.push_back("unbounded array " + DescribeBinding(b) + " needs a capacity");
            continue;
          }
        }
        auto [slot, inserted] = slots.try_emplace(
            b.binding,
            Slot{{b.binding, b.type, count, VkShaderStageFlags(stage->stage), nullptr}, &b});
        if (inserted) continue;
        auto& existing = slot->second;
        if (existing.source->name != b.name || existing.binding.descriptorType != b.type ||
            existing.binding.descriptorCount != count)
          errors.push_back(stage->entryPoint + " declares " + DescribeBinding(b) +
                           " differently from " + DescribeBinding(*existing.source));
        else
          existing.binding.stageFlags |= stage->stage;
      }
    }
  }
  // Push constants only for the stages that read them.
  for (const ShaderInterface* stage : stages) {
    if (stage->pushConstants && stage->pushConstants->used) {
      push.stageFlags |= stage->stage;
      push.size = std::max(push.size, stage->pushConstants->size);
    }
  }
  for (size_t i = 0; i < options.arrayCapacities.size(); ++i)
    if (!capacityUsed[i])
      errors.push_back("capacity given for '" + options.arrayCapacities[i].first +
                       "', which is no unbounded array of these stages");
  if (!errors.empty()) ThrowErrors("Cannot build layout", pipelineName, errors);

  PipelineLayoutDescriptor layout;
  if (!sets.empty()) {
    // Vulkan indexes set layouts by set number: fill gaps with empty sets.
    layout.sets.resize(sets.rbegin()->first + 1);
    for (uint32_t i = 0; i < layout.sets.size(); ++i) layout.sets[i].set = i;
    for (auto& [set, slots] : sets)
      for (auto& [binding, slot] : slots) layout.sets[set].bindings.push_back(slot.binding);
  }
  if (push.stageFlags) layout.pushConstants.push_back(push);
  return layout;
}

void checkLayout(std::span<const ShaderInterface* const> stages,
                 const PipelineLayoutDescriptor& layout, const std::string& pipelineName) {
  std::vector<std::string> errors;
  for (const ShaderInterface* stage : stages) {
    const std::string prefix = stage->entryPoint + ": ";
    for (const auto& b : stage->bindings) {
      if (!b.used) continue;
      const auto* found = layout.findBinding(b.set, b.binding);
      if (!found) {
        errors.push_back(prefix + DescribeBinding(b) + " is missing from the layout");
        continue;
      }
      if (found->descriptorType != b.type)
        errors.push_back(prefix + DescribeBinding(b) + " is descriptor type " +
                         std::to_string(b.type) + ", the layout has " +
                         std::to_string(found->descriptorType));
      if (found->descriptorCount < std::max(b.count, 1u))
        errors.push_back(prefix + DescribeBinding(b) + " has " + std::to_string(b.count) +
                         " elements, the layout " + std::to_string(found->descriptorCount));
      if (!(found->stageFlags & stage->stage))
        errors.push_back(prefix + DescribeBinding(b) +
                         " is not visible to this stage in the layout");
    }
    if (stage->pushConstants && stage->pushConstants->used) {
      const auto& block = *stage->pushConstants;
      auto covered = [&](uint32_t begin, uint32_t end) {
        for (const auto& range : layout.pushConstants)
          if ((range.stageFlags & stage->stage) && range.offset <= begin &&
              range.offset + range.size >= end)
            return true;
        return false;
      };
      bool ok = true;
      for (const auto& field : block.fields) ok = ok && covered(field.offset, field.offset + field.size);
      if (block.fields.empty()) ok = covered(0, block.size);
      if (!ok)
        errors.push_back(prefix + "push constant block '" + block.name + "' (" +
                         std::to_string(block.size) +
                         " bytes) is not covered by a push constant range for this stage");
    }
  }
  if (!errors.empty()) ThrowErrors("Shader interface does not match layout", pipelineName, errors);
}

}  // namespace whzcore
