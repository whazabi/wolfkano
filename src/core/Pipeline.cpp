#include "Pipeline.h"

#include <algorithm>
#include <map>
#include <stdexcept>

#include "Buffer.h"
#include "Context.h"
#include "ShaderModule.h"
#include "Texture.h"

namespace whzcore {

static void checkPipelineCreation(VkResult result, const char* operation) {
  if (result != VK_SUCCESS)
    throw std::runtime_error(std::string(operation) + " failed with VkResult " +
                             std::to_string(result));
}

std::shared_ptr<Pipeline> Pipeline::createGraphics(
    const Context& context, const GraphicsPipelineDescriptor& desc, const std::string& name) {
  return std::make_shared<Pipeline>(context, desc, name);
}

std::shared_ptr<Pipeline> Pipeline::createCompute(
    const Context& context, const ComputePipelineDescriptor& desc, const std::string& name) {
  return std::make_shared<Pipeline>(context, desc, name);
}

// Delegating construction lets the destructor release handles if pipeline creation throws.
Pipeline::Pipeline(const Context& context, const GraphicsPipelineDescriptor& desc,
                   const std::string& name)
    : Pipeline(context, VK_PIPELINE_BIND_POINT_GRAPHICS, desc.sets, name) {
  createGraphicsPipeline(desc);
}

Pipeline::Pipeline(const Context& context, const ComputePipelineDescriptor& desc,
                   const std::string& name)
    : Pipeline(context, VK_PIPELINE_BIND_POINT_COMPUTE, desc.sets, name) {
  createComputePipeline(desc);
}

Pipeline::Pipeline(const Context& context, VkPipelineBindPoint bindPoint,
                   const std::vector<SetDescriptor>& sets, const std::string& name)
    : _context(&context),
      _name(name),
      _layout{.sets = sets},
      _bindPoint(bindPoint) {}

Pipeline::~Pipeline() {
  const auto device = _context->device();

  _context->vk().vkDestroyPipeline(device, _vkPipeline, nullptr);
  if (!_layoutOwner)
    _context->vk().vkDestroyPipelineLayout(device, _vkPipelineLayout, nullptr);
  for (auto pool : _descriptorPools)
    _context->vk().vkDestroyDescriptorPool(device, pool, nullptr);

  for (const auto& set : _descriptorSets) {
    _context->vk().vkDestroyDescriptorSetLayout(device, set.second.vkLayout, nullptr);
  }
}

void Pipeline::updatePushConstants(VkCommandBuffer cmdBuffer, VkShaderStageFlags flags,
                                   uint32_t size, const void* data) {
  _context->vk().vkCmdPushConstants(cmdBuffer, _vkPipelineLayout, flags, 0, size, data);
}

void Pipeline::updatePushConstants(VkCommandBuffer cmdBuffer, VkShaderStageFlags flags,
                                   uint32_t offset, uint32_t size, const void* data) {
  _context->vk().vkCmdPushConstants(cmdBuffer, _vkPipelineLayout, flags, offset, size, data);
}

void Pipeline::bind(VkCommandBuffer cmdBuffer) {
  _context->vk().vkCmdBindPipeline(cmdBuffer, _bindPoint, _vkPipeline);
}

VkDescriptorSet Pipeline::allocateDescriptorSet(uint32_t setIndex) {
  const std::lock_guard lock(_descriptorPoolMutex);
  auto [set, pool] = allocateOneDescriptorSet(setIndex);
  try {
    _descriptorSetOwners.emplace(set, DescriptorSetOwner{pool, setIndex});
  } catch (...) {
    VK_CHECK(_context->vk().vkFreeDescriptorSets(_context->device(), pool, 1, &set));
    throw;
  }
  return set;
}

void Pipeline::freeDescriptorSet(VkDescriptorSet set) {
  const std::lock_guard lock(_descriptorPoolMutex);
  const auto owner = _descriptorSetOwners.find(set);
  if (owner != _descriptorSetOwners.end()) {
    const auto freeResult =
        _context->vk().vkFreeDescriptorSets(_context->device(), owner->second.pool, 1, &set);
    if (freeResult == VK_SUCCESS)
      _descriptorSetOwners.erase(owner);
    else
      VK_CHECK(freeResult);
  }
}

void Pipeline::bindDescriptorSets(VkCommandBuffer cmdBuffer,
                                  std::span<const VkDescriptorSet> sets,
                                  uint32_t firstSet) {
  if (sets.empty()) return;
  _context->vk().vkCmdBindDescriptorSets(cmdBuffer, _bindPoint, _vkPipelineLayout,
                                         firstSet, static_cast<uint32_t>(sets.size()),
                                         sets.data(), 0, nullptr);
}

VkWriteDescriptorSet Pipeline::imageDescriptorWrite(
    VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
    std::span<const VkDescriptorImageInfo> images) {
  return {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
          .dstSet = set,
          .dstBinding = binding,
          .descriptorCount = static_cast<uint32_t>(images.size()),
          .descriptorType = type,
          .pImageInfo = images.data()};
}

VkWriteDescriptorSet Pipeline::bufferDescriptorWrite(
    VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
    std::span<const VkDescriptorBufferInfo> buffers) {
  return {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
          .dstSet = set,
          .dstBinding = binding,
          .descriptorCount = static_cast<uint32_t>(buffers.size()),
          .descriptorType = type,
          .pBufferInfo = buffers.data()};
}

void Pipeline::updateImageDescriptor(VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
                                     Texture& texture, VkSampler sampler,
                                     VkImageLayout layout) const {
  const VkDescriptorImageInfo info{sampler, texture.vkImageView(), layout};
  const auto write = imageDescriptorWrite(set, binding, type, std::span(&info, 1));
  updateDescriptorSets(std::span(&write, 1));
}

void Pipeline::updateBufferDescriptor(VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
                                      const Buffer& buffer) const {
  const VkDescriptorBufferInfo info{buffer.vkBuffer(), 0, buffer.size()};
  const auto write = bufferDescriptorWrite(set, binding, type, std::span(&info, 1));
  updateDescriptorSets(std::span(&write, 1));
}

const ShaderBinding& Pipeline::bindingFor(VkDescriptorSet set, std::string_view name) const {
  const ShaderBinding& b = binding(name);
  const std::lock_guard lock(_descriptorPoolMutex);
  const auto owner = _descriptorSetOwners.find(set);
  if (owner != _descriptorSetOwners.end() && owner->second.set != b.set)
    throw std::invalid_argument("Pipeline '" + _name + "': '" + b.name + "' is in set " +
                                std::to_string(b.set) + ", written to a set " +
                                std::to_string(owner->second.set) + " descriptor set");
  return b;
}

VkWriteDescriptorSet Pipeline::descriptorWrite(VkDescriptorSet set, std::string_view name,
                                               std::span<const VkDescriptorImageInfo> images,
                                               uint32_t firstElement) const {
  const ShaderBinding& b = bindingFor(set, name);
  auto write = imageDescriptorWrite(set, b.binding, b.type, images);
  write.dstArrayElement = firstElement;
  return write;
}

VkWriteDescriptorSet Pipeline::descriptorWrite(VkDescriptorSet set, std::string_view name,
                                               std::span<const VkDescriptorBufferInfo> buffers,
                                               uint32_t firstElement) const {
  const ShaderBinding& b = bindingFor(set, name);
  auto write = bufferDescriptorWrite(set, b.binding, b.type, buffers);
  write.dstArrayElement = firstElement;
  return write;
}

void Pipeline::updateImageDescriptor(VkDescriptorSet set, std::string_view name,
                                     Texture& texture, VkSampler sampler,
                                     VkImageLayout layout) const {
  const VkDescriptorImageInfo info{sampler, texture.vkImageView(), layout};
  const auto write = descriptorWrite(set, name, std::span(&info, 1));
  updateDescriptorSets(std::span(&write, 1));
}

void Pipeline::updateBufferDescriptor(VkDescriptorSet set, std::string_view name,
                                      const Buffer& buffer) const {
  const VkDescriptorBufferInfo info{buffer.vkBuffer(), 0, buffer.size()};
  const auto write = descriptorWrite(set, name, std::span(&info, 1));
  updateDescriptorSets(std::span(&write, 1));
}

void Pipeline::updateDescriptorSets(std::span<const VkWriteDescriptorSet> writes) const {
  if (writes.empty()) return;
  {
    // _bindings and _name are immutable, so errors are formatted under the lock.
    const std::lock_guard lock(_descriptorPoolMutex);
    for (const auto& write : writes) {
      const auto owner = _descriptorSetOwners.find(write.dstSet);
      if (owner == _descriptorSetOwners.end()) continue;  // Not allocated here.
      const uint32_t setIndex = owner->second.set;
      const auto* binding = layout().findBinding(setIndex, write.dstBinding);
      if (binding && binding->descriptorType == write.descriptorType &&
          write.dstArrayElement <= binding->descriptorCount &&
          write.descriptorCount <= binding->descriptorCount - write.dstArrayElement)
        continue;

      const auto parameter = std::find_if(_bindings.rbegin(), _bindings.rend(),
                                         [&](const ShaderBinding& b) {
                                           return b.set == setIndex && b.binding == write.dstBinding;
                                         });
      const auto name = parameter == _bindings.rend()
                            ? "binding " + std::to_string(write.dstBinding)
                            : "'" + parameter->name + "'";
      const auto where = "Pipeline '" + _name + "', set " + std::to_string(setIndex) + ": ";
      if (!binding)
        throw std::invalid_argument(where + "write to " + name + ", which the layout does not have");
      if (binding->descriptorType != write.descriptorType)
        throw std::invalid_argument(where + "write of descriptor type " +
                                    std::to_string(write.descriptorType) + " to " + name +
                                    ", which is type " + std::to_string(binding->descriptorType));
      throw std::invalid_argument(where + "write past the " +
                                  std::to_string(binding->descriptorCount) +
                                  " elements of " + name);
    }
  }
  _context->vk().vkUpdateDescriptorSets(_context->device(),
                                        static_cast<uint32_t>(writes.size()),
                                        writes.data(), 0, nullptr);
}

void Pipeline::bindVertexBuffer(VkCommandBuffer commandBuffer, VkBuffer vertexBuffer) {
  VkBuffer vertexBuffers[1] = {vertexBuffer};
  VkDeviceSize vertexOffset[1] = {0};
  _context->vk().vkCmdBindVertexBuffers(commandBuffer, 0, 1, vertexBuffers, vertexOffset);
}

void Pipeline::bindIndexBuffer(VkCommandBuffer commandBuffer, VkBuffer indexBuffer) {
  _context->vk().vkCmdBindIndexBuffer(commandBuffer, indexBuffer, 0,
                                      VK_INDEX_TYPE_UINT32);
}

void Pipeline::createGraphicsPipeline(const GraphicsPipelineDescriptor& desc) {
  const VkSpecializationInfo vertexSpecializationInfo{
      .mapEntryCount = static_cast<uint32_t>(desc.vertexSpecConstants.size()),
      .pMapEntries = desc.vertexSpecConstants.data(),
      .dataSize = !desc.vertexSpecConstants.empty()
                      ? desc.vertexSpecConstants.back().offset +
                            desc.vertexSpecConstants.back().size
                      : 0,
      .pData = desc.vertexSpecializationData,
  };

  const VkSpecializationInfo fragmentSpecializationInfo{
      .mapEntryCount = static_cast<uint32_t>(desc.fragmentSpecConstants.size()),
      .pMapEntries = desc.fragmentSpecConstants.data(),
      .dataSize = !desc.fragmentSpecConstants.empty()
                      ? desc.fragmentSpecConstants.back().offset +
                            desc.fragmentSpecConstants.back().size
                      : 0,
      .pData = desc.fragmentSpecializationData,
  };

  const auto vertShader = desc.vertexShader.lock();
  const auto fragShader = desc.fragmentShader.lock();
  if (!vertShader || !fragShader)
    throw std::invalid_argument("Graphics pipeline requires live vertex and fragment shader modules");

  const std::array<VkPipelineShaderStageCreateInfo, 2> shaderStages = {
      VkPipelineShaderStageCreateInfo{
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = vertShader->vkShaderStageFlags(),
          .module = vertShader->vkShaderModule(),
          .pName = vertShader->entryPoint().c_str(),
          .pSpecializationInfo =
              desc.vertexSpecConstants.empty() ? nullptr : &vertexSpecializationInfo,
      },
      VkPipelineShaderStageCreateInfo{
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = fragShader->vkShaderStageFlags(),
          .module = fragShader->vkShaderModule(),
          .pName = fragShader->entryPoint().c_str(),
          .pSpecializationInfo =
              desc.fragmentSpecConstants.empty() ? nullptr : &fragmentSpecializationInfo,
      },
  };

  const VkPipelineInputAssemblyStateCreateInfo inputAssembly = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
      .topology = desc.primTopology,
      .primitiveRestartEnable = VK_FALSE,
  };

  // viewport & scissor stuff
  const VkViewport viewport = desc.viewport.toVkViewPort();

  const VkRect2D scissor = {
      .offset =
          {
              .x = 0,
              .y = 0,
          },
      .extent = desc.viewport.toVkExtents(),
  };

  const VkPipelineViewportStateCreateInfo viewportState = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
      .viewportCount = 1,
      .pViewports = &viewport,
      .scissorCount = 1,
      .pScissors = &scissor,
  };

  // fixed function stuff
  const VkPipelineRasterizationStateCreateInfo rasterizer = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
      .depthClampEnable = VK_FALSE,
      .rasterizerDiscardEnable = VK_FALSE,
      .polygonMode = VK_POLYGON_MODE_FILL,
      .cullMode = VkCullModeFlags(desc.cullMode),
      .frontFace = desc.frontFace,
      .depthBiasEnable = VK_FALSE,
      .depthBiasConstantFactor = 0.0f,  // Optional
      .depthBiasClamp = 0.0f,           // Optional
      .depthBiasSlopeFactor = 0.0f,     // Optional
      .lineWidth = 1.0f,
  };

  const VkPipelineMultisampleStateCreateInfo multisampling = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
      .rasterizationSamples = desc.sampleCount,
      .sampleShadingEnable = VK_FALSE,
      .minSampleShading = 1.0f,           // Optional
      .pSampleMask = nullptr,             // Optional
      .alphaToCoverageEnable = VK_FALSE,  // Optional
      .alphaToOneEnable = VK_FALSE,       // Optional
  };

  std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachments;

  if (!desc.blendAttachmentStates.empty()) {
    ASSERT(desc.blendAttachmentStates.size() == desc.colorTextureFormats.size(),
           "Blend states need to be provided for all color textures");
    colorBlendAttachments = desc.blendAttachmentStates;
  } else {
    colorBlendAttachments = std::vector<VkPipelineColorBlendAttachmentState>(
        desc.colorTextureFormats.size(),
        {
            .blendEnable = desc.blendEnabled,
            .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,            // Optional
            .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,  // Optional
            .colorBlendOp = VK_BLEND_OP_ADD,                             // Optional
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,            // Optional
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_DST_ALPHA,            // Optional
            .alphaBlendOp = VK_BLEND_OP_ADD,                             // Optional
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
        });
  }

  const VkPipelineColorBlendStateCreateInfo colorBlending = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
      .logicOpEnable = VK_FALSE,
      .logicOp = VK_LOGIC_OP_COPY,  // Optional
      .attachmentCount = uint32_t(colorBlendAttachments.size()),
      .pAttachments = colorBlendAttachments.data(),
      .blendConstants = {0.0f, 0.0f, 0.0f, 0.0f},  // Optional
  };

  const VkPipelineDepthStencilStateCreateInfo depthStencilState = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
      .depthTestEnable = desc.depthTestEnabled,
      .depthWriteEnable = desc.depthWriteEnabled,
      .depthCompareOp = desc.depthCompareOp,
      .depthBoundsTestEnable = VK_FALSE,
      .stencilTestEnable = desc.stencilTestEnabled,
      .front = desc.stencilOp,
      .back = desc.stencilOp,
      .minDepthBounds = 0.0f,
      .maxDepthBounds = 1.0f,
  };

  const VkPipelineDynamicStateCreateInfo dynamicState = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
      .dynamicStateCount = static_cast<uint32_t>(desc.dynamicStates.size()),
      .pDynamicStates = desc.dynamicStates.data(),
  };

  // only used for dynamic rendering
  const VkPipelineRenderingCreateInfo pipelineRenderingCreateInfo = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
      .colorAttachmentCount = static_cast<uint32_t>(desc.colorTextureFormats.size()),
      .pColorAttachmentFormats = desc.colorTextureFormats.data(),
      .depthAttachmentFormat = desc.depthTextureFormat,
      .stencilAttachmentFormat = desc.stencilTextureFormat,
  };

  if (desc.layoutFrom &&
      (!desc.sets.empty() || !desc.pushConstants.empty()))
    throw std::invalid_argument("layoutFrom excludes sets and push constants: " + _name);
  const ShaderInterface* stages[] = {&vertShader->interface(), &fragShader->interface()};
  resolveLayout(stages, desc.pushConstants, desc.layoutOptions, desc.layoutFrom);

  const VkGraphicsPipelineCreateInfo pipelineInfo = {
      .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
      .pNext = &pipelineRenderingCreateInfo,
      .stageCount = uint32_t(shaderStages.size()),
      .pStages = shaderStages.data(),
      .pVertexInputState = &desc.vertexInputInfo,
      .pInputAssemblyState = &inputAssembly,
      .pViewportState = &viewportState,
      .pRasterizationState = &rasterizer,
      .pMultisampleState = &multisampling,
      .pDepthStencilState = &depthStencilState,  // Optional
      .pColorBlendState = &colorBlending,
      .pDynamicState = &dynamicState,
      .layout = _vkPipelineLayout,
      .basePipelineHandle = VK_NULL_HANDLE,  // Optional
      .basePipelineIndex = -1,               // Optional
  };

  const auto result = _context->vk().vkCreateGraphicsPipelines(
      _context->device(), _context->pipelineCache(), 1, &pipelineInfo, nullptr,
      &_vkPipeline);
  checkPipelineCreation(result, "vkCreateGraphicsPipelines");
  _context->setVkObjectName(_vkPipeline, VK_OBJECT_TYPE_PIPELINE, "Graphics pipeline: " + _name);
}

void Pipeline::createComputePipeline(const ComputePipelineDescriptor& desc) {
  const auto computeShader = desc.computeShader.lock();
  if (!computeShader)
    throw std::invalid_argument("Compute pipeline requires a live compute shader module");

  const ShaderInterface* stages[] = {&computeShader->interface()};
  resolveLayout(stages, desc.pushConstants, desc.layoutOptions);

  const VkComputePipelineCreateInfo pipelineInfo{
      .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
      .stage = {
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = computeShader->vkShaderStageFlags(),
          .module = computeShader->vkShaderModule(),
          .pName = computeShader->entryPoint().c_str(),
      },
      .layout = _vkPipelineLayout,
  };
  const auto result = _context->vk().vkCreateComputePipelines(
      _context->device(), _context->pipelineCache(), 1, &pipelineInfo, nullptr,
      &_vkPipeline);
  checkPipelineCreation(result, "vkCreateComputePipelines");
  _context->setVkObjectName(_vkPipeline, VK_OBJECT_TYPE_PIPELINE, "Compute pipeline: " + _name);
}

VkDescriptorPool Pipeline::createDescriptorPool() const {
  const uint32_t copies = _layout.sets.size() == 1 ? 512 : 16;
  std::map<VkDescriptorType, uint32_t> capacities;
  for (const auto& set : _layout.sets)
    for (const auto& binding : set.bindings)
      capacities[binding.descriptorType] += binding.descriptorCount * copies;

  std::vector<VkDescriptorPoolSize> poolSizes;
  for (const auto& [type, count] : capacities) poolSizes.push_back({type, count});

  const VkDescriptorPoolCreateInfo descriptorPoolInfo = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
      .maxSets = copies * static_cast<uint32_t>(_layout.sets.size()),
      .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
      .pPoolSizes = poolSizes.data(),
  };
  VkDescriptorPool pool = VK_NULL_HANDLE;
  const auto result = _context->vk().vkCreateDescriptorPool(
      _context->device(), &descriptorPoolInfo, nullptr, &pool);
  if (result != VK_SUCCESS)
    throw std::runtime_error("Cannot create descriptor pool: " + std::to_string(result));
  return pool;
}

std::pair<VkDescriptorSet, VkDescriptorPool> Pipeline::allocateOneDescriptorSet(
    uint32_t setIndex) {
  VkDescriptorSetAllocateInfo info{
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .descriptorSetCount = 1,
      .pSetLayouts = &_descriptorSets.at(setIndex).vkLayout,
  };
  VkDescriptorSet set = VK_NULL_HANDLE;
  auto allocateFrom = [&](VkDescriptorPool pool) {
    info.descriptorPool = pool;
    return _context->vk().vkAllocateDescriptorSets(_context->device(), &info, &set);
  };

  for (auto pool = _descriptorPools.rbegin(); pool != _descriptorPools.rend(); ++pool) {
    const auto result = allocateFrom(*pool);
    if (result == VK_SUCCESS) return {set, *pool};
    if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL)
      throw std::runtime_error("Cannot allocate descriptor set: " +
                               std::to_string(result));
  }

  const auto pool = createDescriptorPool();
  try {
    _descriptorPools.push_back(pool);
  } catch (...) {
    _context->vk().vkDestroyDescriptorPool(_context->device(), pool, nullptr);
    throw;
  }
  const auto result = allocateFrom(pool);
  if (result != VK_SUCCESS) {
    _descriptorPools.pop_back();
    _context->vk().vkDestroyDescriptorPool(_context->device(), pool, nullptr);
    throw std::runtime_error("Cannot allocate descriptor set: " + std::to_string(result));
  }
  return {set, pool};
}

void Pipeline::resolveLayout(
    std::span<const ShaderInterface* const> stages,
    const std::vector<VkPushConstantRange>& pushConstants, const LayoutOptions& options,
    const std::shared_ptr<const Pipeline>& layoutFrom) {
  for (const ShaderInterface* stage : stages) {
    for (const auto& b : stage->bindings) {
      const bool known = std::any_of(_bindings.begin(), _bindings.end(),
                                     [&](const ShaderBinding& e) { return e.name == b.name; });
      if (!known) _bindings.push_back(b);
    }
    if (stage->pushConstants) {
      _pushConstantSize = std::max(_pushConstantSize, stage->pushConstants->size);
      for (const auto& field : stage->pushConstants->fields)
        _pushConstantDataEnd = std::max(_pushConstantDataEnd, field.offset + field.size);
    }
  }

  const bool build = !layoutFrom && _layout.sets.empty() && pushConstants.empty();
  if (!build && (options.keepUnusedBindings || !options.arrayCapacities.empty()))
    throw std::invalid_argument(
        "Layout options apply only to layouts built from reflection: " + _name);
  if (build) {
    _layout = buildLayout(stages, options, _name);
  } else {
    _layoutOwner = layoutFrom;
    _layout.pushConstants = pushConstants;
    checkLayout(stages, layout(), _name);
  }

  if (_layoutOwner) {
    _vkPipelineLayout = _layoutOwner->vkPipelineLayout();
    _pushConstantStages = _layoutOwner->pushConstantStages();
  } else {
    for (const auto& range : _layout.pushConstants) _pushConstantStages |= range.stageFlags;
    createLayout();
  }
}

const PipelineLayoutDescriptor& Pipeline::layout() const {
  return _layoutOwner ? _layoutOwner->layout() : _layout;
}

const ShaderBinding& Pipeline::binding(std::string_view name) const {
  for (const auto& b : _bindings)
    if (b.name == name) return b;
  throw std::out_of_range("Pipeline '" + _name + "' has no shader parameter '" +
                          std::string(name) + "'");
}

void Pipeline::requirePushConstantSize(size_t size) const {
  if (size < _pushConstantDataEnd || size > _pushConstantSize)
    throw std::logic_error("Pipeline '" + _name + "': C++ push constants are " +
                           std::to_string(size) + " bytes, the shader block has " +
                           std::to_string(_pushConstantDataEnd) + " bytes of fields in " +
                           std::to_string(_pushConstantSize));
}

void Pipeline::createLayout() {
  // Vulkan indexes this array by set number, independent of declaration order.
  std::vector<VkDescriptorSetLayout> layouts(_layout.sets.size(), VK_NULL_HANDLE);
  for (const auto& set : _layout.sets) {
    if (set.set >= layouts.size() || layouts[set.set] != VK_NULL_HANDLE)
      throw std::invalid_argument("Pipeline descriptor set numbers must be unique and contiguous");
    auto& layout = _descriptorSets.try_emplace(set.set).first->second.vkLayout;

    const VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = static_cast<uint32_t>(set.bindings.size()),
        .pBindings = !set.bindings.empty() ? set.bindings.data() : nullptr,
    };

    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    const auto result =
        _context->vk().vkCreateDescriptorSetLayout(_context->device(), &dslci, nullptr, &setLayout);
    checkPipelineCreation(result, "vkCreateDescriptorSetLayout");
    layout = setLayout;
    layouts[set.set] = setLayout;
    _context->setVkObjectName(layout, VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT,
                              "Descriptor set " + std::to_string(set.set) + " layout: " + _name);
  }

  const VkPipelineLayoutCreateInfo info{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .setLayoutCount = static_cast<uint32_t>(layouts.size()),
      .pSetLayouts = layouts.data(),
      .pushConstantRangeCount = static_cast<uint32_t>(_layout.pushConstants.size()),
      .pPushConstantRanges = _layout.pushConstants.data(),
  };
  VkPipelineLayout layout = VK_NULL_HANDLE;
  const auto result =
      _context->vk().vkCreatePipelineLayout(_context->device(), &info, nullptr, &layout);
  checkPipelineCreation(result, "vkCreatePipelineLayout");
  _vkPipelineLayout = layout;
  _context->setVkObjectName(_vkPipelineLayout, VK_OBJECT_TYPE_PIPELINE_LAYOUT,
                            "Pipeline layout: " + _name);
}

}  // namespace whzcore
