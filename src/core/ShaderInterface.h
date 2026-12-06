#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Utils.h"

namespace slang {
struct IComponentType;
}

namespace whzcore {

// What one entry point expects from its pipeline layout, read from Slang's
// reflection of the linked program. Plain data, so it can be cached next to
// SPIR-V and checked without Slang or a device.
struct ShaderBinding {
  std::string name;
  uint32_t set = 0;
  uint32_t binding = 0;
  VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
  uint32_t count = 1;  // Array elements; 0 for an unbounded array.
  bool used = false;   // Referenced by the entry point, not only declared.
};

struct ShaderField {
  std::string name;
  uint32_t offset = 0;
  uint32_t size = 0;
};

struct ShaderPushConstants {
  std::string name;
  uint32_t size = 0;
  std::vector<ShaderField> fields;
  bool used = false;
};

struct ShaderInterface {
  std::string entryPoint;
  VkShaderStageFlagBits stage = VK_SHADER_STAGE_ALL;
  std::vector<ShaderBinding> bindings;
  std::optional<ShaderPushConstants> pushConstants;

  // Null if the shader declares no parameter of that name.
  const ShaderBinding* find(std::string_view name) const;
};

// Reflects entry point 0 of a linked program. Throws std::runtime_error for
// parameters this engine has no descriptor mapping for, naming them.
ShaderInterface reflectEntryPoint(slang::IComponentType& linked);

// Sets pushConstants->used from the entry point's SPIR-V. Slang's metadata
// does not track push constant blocks, but Slang emits no PushConstant
// variable for a block the entry point never reads.
void markPushConstantUse(ShaderInterface& shader, std::span<const uint32_t> spirv);

std::vector<uint8_t> serialize(const ShaderInterface& shader);
// Throws std::runtime_error for truncated or foreign data.
ShaderInterface deserializeShaderInterface(std::span<const uint8_t> data);

// One descriptor set of a pipeline layout (Pipeline::SetDescriptor).
struct DescriptorSetDescriptor {
  uint32_t set;
  std::vector<VkDescriptorSetLayoutBinding> bindings;
};

struct PipelineLayoutDescriptor {
  std::vector<DescriptorSetDescriptor> sets;
  std::vector<VkPushConstantRange> pushConstants;

  const VkDescriptorSetLayoutBinding* findBinding(uint32_t set, uint32_t binding) const;
};

struct LayoutOptions {
  // Descriptor counts for unbounded arrays, by parameter name.
  std::vector<std::pair<std::string, uint32_t>> arrayCapacities;
  // Also lay out descriptors no stage references (in slots no used one
  // takes), e.g. when sibling pipelines share descriptor writes but not every
  // binding. Push constants always cover only the stages that read them.
  bool keepUnusedBindings = false;
};

// Builds a layout from the reflected stages. It combines binding visibility,
// fills gaps in set numbers, and produces one push constant range. Throws
// std::invalid_argument, naming the pipeline and parameters, when stages
// disagree about a binding or an unbounded array has no capacity.
PipelineLayoutDescriptor buildLayout(std::span<const ShaderInterface* const> stages,
                                     const LayoutOptions& options,
                                     const std::string& pipelineName);

// Throws std::invalid_argument listing every binding or push constant block a
// stage uses that layout does not provide compatibly. Stages must point to reflected interfaces.
void checkLayout(std::span<const ShaderInterface* const> stages,
                 const PipelineLayoutDescriptor& layout, const std::string& pipelineName);

}  // namespace whzcore
