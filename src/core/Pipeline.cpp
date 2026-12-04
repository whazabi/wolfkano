#include "Pipeline.h"

#include <map>
#include <stdexcept>

#include "Buffer.h"
#include "Context.h"
#include "Sampler.h"
#include "Texture.h"

namespace whzcore {

static constexpr int MAX_DESCRIPTOR_SETS = 4096 * 3;

static void checkPipelineCreation(VkResult result, const char* operation) {
  if (result != VK_SUCCESS)
    throw std::runtime_error(std::string(operation) + " failed with VkResult " +
                             std::to_string(result));
}

// Delegating construction lets the destructor release handles if pipeline creation throws.
Pipeline::Pipeline(const Context& context, const GraphicsPipelineDescriptor& desc,
                   const std::string& name)
    : Pipeline(context, VK_PIPELINE_BIND_POINT_GRAPHICS, desc.descriptorSetMode, desc.sets, name) {
  createGraphicsPipeline(desc);
}

Pipeline::Pipeline(const Context& context, const ComputePipelineDescriptor& desc,
                   const std::string& name)
    : Pipeline(context, VK_PIPELINE_BIND_POINT_COMPUTE, desc.descriptorSetMode, desc.sets, name) {
  createComputePipeline(desc);
}

Pipeline::Pipeline(const Context& context, VkPipelineBindPoint bindPoint, DescriptorSetMode mode,
                   const std::vector<SetDescriptor>& sets, const std::string& name)
    : _context(&context),
      _name(name),
      _setDescriptors(sets),
      _bindPoint(bindPoint),
      _descriptorSetMode(mode) {}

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

  updateDescriptorSets();
}

void Pipeline::allocateDescriptors(const std::vector<SetAndCount>& setAndCount) {
  const std::lock_guard lock(_descriptorPoolMutex);
  for (const auto& set : setAndCount) {
    auto& slots = _descriptorSets.at(set.set).vkSets;
    slots.reserve(slots.size() + set.count);
    for (size_t i = 0; i < set.count; ++i) {
      auto descSet = allocateOneDescriptorSet(set.set).first;
      slots.push_back(descSet);
      _context->setVkObjectName(descSet, VK_OBJECT_TYPE_DESCRIPTOR_SET,
                                "DescriptorSet: " + set.name + " " + std::to_string(i));
    }
  }
}

VkDescriptorSet Pipeline::allocateDescriptorSet(uint32_t setIndex) {
  const std::lock_guard lock(_descriptorPoolMutex);
  auto [set, pool] = allocateOneDescriptorSet(setIndex);
  try {
    _descriptorSetOwners.emplace(set, pool);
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
        _context->vk().vkFreeDescriptorSets(_context->device(), owner->second, 1, &set);
    if (freeResult == VK_SUCCESS)
      _descriptorSetOwners.erase(owner);
    else
      VK_CHECK(freeResult);
  }
}

void Pipeline::bindDescriptorSets(VkCommandBuffer cmdBuffer,
                                  const std::vector<SetAndBindIndex>& sets) {
  for (const auto& set : sets) {
    _context->vk().vkCmdBindDescriptorSets(
        cmdBuffer, _bindPoint, _vkPipelineLayout, set.set, 1u,
        &_descriptorSets[set.set].vkSets[set.bindIdx], 0, nullptr);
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

void Pipeline::updateSamplersDescriptorSets(uint32_t set, uint32_t idx,
                                            const std::vector<SetBindings>& bindings) {
  ASSERT(!bindings.empty(), "bindings are empty");
  std::vector<std::vector<VkDescriptorImageInfo>> samplerInfo(bindings.size());
  std::vector<VkWriteDescriptorSet> writeDescSets;
  writeDescSets.reserve(bindings.size());

  for (size_t idx = 0; auto& binding : bindings) {
    samplerInfo[idx].reserve(binding.samplers.size());
    for (const auto& sampler : binding.samplers) {
      samplerInfo[idx].emplace_back(VkDescriptorImageInfo{
          .sampler = sampler->vkSampler(),
      });
    }

    const VkWriteDescriptorSet writeDescSet = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = _descriptorSets[set].vkSets[idx],
        .dstBinding = binding.binding,
        .dstArrayElement = 0,
        .descriptorCount = static_cast<uint32_t>(samplerInfo[idx].size()),
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
        .pImageInfo = samplerInfo[idx].data(),
        .pBufferInfo = nullptr,
    };

    writeDescSets.emplace_back(std::move(writeDescSet));
    ++idx;
  }

  vkUpdateDescriptorSets(_context->device(), writeDescSets.size(), writeDescSets.data(),
                         0, nullptr);
}

void Pipeline::updateTexturesDescriptorSets(uint32_t set, uint32_t idx,
                                            const std::vector<SetBindings>& bindings) {
  ASSERT(!bindings.empty(), "bindings are empty");
  std::vector<std::vector<VkDescriptorImageInfo>> imageInfo(bindings.size());

  std::vector<VkWriteDescriptorSet> writeDescSets;
  writeDescSets.reserve(bindings.size());

  for (size_t idx = 0; auto& binding : bindings) {
    imageInfo[idx].reserve(binding.textures.size());
    for (const auto& texture : binding.textures) {
      imageInfo[idx].emplace_back(VkDescriptorImageInfo{
          .imageView = texture->vkImageView(),
          .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
      });
    }
    const VkWriteDescriptorSet writeDescSet = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = _descriptorSets[set].vkSets[idx],
        .dstBinding = binding.binding,
        .dstArrayElement = 0,
        .descriptorCount = static_cast<uint32_t>(imageInfo[idx].size()),
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .pImageInfo = imageInfo[idx].data(),
        .pBufferInfo = nullptr,
    };
    writeDescSets.emplace_back(std::move(writeDescSet));
    ++idx;
  }

  vkUpdateDescriptorSets(_context->device(), writeDescSets.size(), writeDescSets.data(),
                         0, nullptr);
}

void Pipeline::updateBuffersDescriptorSets(uint32_t set, uint32_t idx,
                                           VkDescriptorType type,
                                           const std::vector<SetBindings>& bindings) {
  ASSERT(!bindings.empty(), "bindings are empty");
  std::vector<VkDescriptorBufferInfo> bufferInfo;
  bufferInfo.reserve(bindings.size());
  std::vector<VkWriteDescriptorSet> writeDescSets;
  writeDescSets.reserve(bindings.size());

  for (auto& binding : bindings) {
    bufferInfo.emplace_back(VkDescriptorBufferInfo{
        .buffer = binding.buffer->vkBuffer(), .offset = 0, .range = binding.bufferBytes});

    const VkWriteDescriptorSet writeDescSet = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = _descriptorSets[set].vkSets[idx],
        .dstBinding = binding.binding,
        .dstArrayElement = 0,
        .descriptorCount = 1,
        .descriptorType = type,
        .pImageInfo = nullptr,
        .pBufferInfo = &bufferInfo.back(),
    };
    writeDescSets.emplace_back(writeDescSet);
  }

  vkUpdateDescriptorSets(_context->device(), writeDescSets.size(), writeDescSets.data(),
                         0, nullptr);
}

void Pipeline::updateDescriptorSets() {
  if (!_writeDescSets.empty()) {
    std::unique_lock<std::mutex> lock(_mutex);
    vkUpdateDescriptorSets(_context->device(), _writeDescSets.size(),
                           _writeDescSets.data(), 0, nullptr);
    _writeDescSets.clear();
    _bufferInfo.clear();
    _bufferViewInfo.clear();
    _imageInfo.clear();
    _accelerationStructureInfo.clear();
  }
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

void Pipeline::updateDescriptorSets(std::span<const VkWriteDescriptorSet> writes) const {
  if (writes.empty()) return;
  _context->vk().vkUpdateDescriptorSets(_context->device(),
                                        static_cast<uint32_t>(writes.size()),
                                        writes.data(), 0, nullptr);
}

void Pipeline::bindResource(uint32_t set, uint32_t binding, uint32_t idx,
                            std::shared_ptr<Buffer> buffer, uint32_t offset,
                            uint32_t size, VkDescriptorType type, VkFormat format) {
  _bufferInfo.emplace_back(std::vector<VkDescriptorBufferInfo>{VkDescriptorBufferInfo{
      .buffer = buffer->vkBuffer(), .offset = offset, .range = size}});

  if (type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER ||
      type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER) {
    ASSERT(format != VK_FORMAT_UNDEFINED, "format must be specified");
    _bufferViewInfo.emplace_back(buffer->requestBufferView(format));
  }

  ASSERT(_descriptorSets[set].vkSets[idx] != VK_NULL_HANDLE,
         "Descriptor set must be allocated before binding");

  const VkWriteDescriptorSet writeDescSet = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = _descriptorSets[set].vkSets[idx],
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = 1,
      .descriptorType = type,
      .pImageInfo = nullptr,
      .pBufferInfo = (type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER ||
                      type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER)
                         ? VK_NULL_HANDLE
                         : _bufferInfo.back().data(),
      .pTexelBufferView = (type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER ||
                           type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER)
                              ? &_bufferViewInfo.back()
                              : VK_NULL_HANDLE,
  };

  _writeDescSets.emplace_back(std::move(writeDescSet));
}

void Pipeline::bindResource(uint32_t set, uint32_t binding, uint32_t index,
                            std::span<std::shared_ptr<Texture>> textures,
                            std::shared_ptr<Sampler> sampler, uint32_t dstArrayElement) {
  if (textures.size() == 0) {
    return;
  }

  std::unique_lock<std::mutex> mlock(_mutex);

  _imageInfo.push_back(std::vector<VkDescriptorImageInfo>());
  _imageInfo.back().reserve(textures.size());
  for (const auto& texture : textures) {
    if (texture) {
      _imageInfo.back().emplace_back(VkDescriptorImageInfo{
          .sampler = sampler ? sampler->vkSampler() : VK_NULL_HANDLE,
          .imageView = texture->vkImageView(),
          .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
      });
    }
  }

  if (_imageInfo.back().size() == 0) {
    return;
  }

  ASSERT(_descriptorSets[set].vkSets[index] != VK_NULL_HANDLE,
         "Did you allocate the descriptor set before binding to it?");

  const VkWriteDescriptorSet writeDescSet = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = _descriptorSets[set].vkSets[index],
      .dstBinding = binding,
      .dstArrayElement = dstArrayElement,
      .descriptorCount = static_cast<uint32_t>(_imageInfo.back().size()),
      .descriptorType = sampler ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
      .pImageInfo = _imageInfo.back().data(),
      .pBufferInfo = nullptr,
  };

  _writeDescSets.emplace_back(std::move(writeDescSet));
}

void Pipeline::bindResource(uint32_t set, uint32_t binding, uint32_t index,
                            std::span<std::shared_ptr<Sampler>> samplers) {
  _imageInfo.push_back(std::vector<VkDescriptorImageInfo>());
  _imageInfo.back().reserve(samplers.size());
  for (const auto& sampler : samplers) {
    _imageInfo.back().emplace_back(VkDescriptorImageInfo{
        .sampler = sampler->vkSampler(),
    });
  }

  ASSERT(_descriptorSets[set].vkSets[index] != VK_NULL_HANDLE,
         "Did you allocate the descriptor set before binding to it?");

  const VkWriteDescriptorSet writeDescSet = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = _descriptorSets[set].vkSets[index],
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = static_cast<uint32_t>(_imageInfo.back().size()),
      .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
      .pImageInfo = _imageInfo.back().data(),
      .pBufferInfo = nullptr,
  };

  _writeDescSets.emplace_back(writeDescSet);
}

void Pipeline::bindResource(uint32_t set, uint32_t binding, uint32_t index,
                            std::vector<std::shared_ptr<Buffer>> buffers,
                            VkDescriptorType type) {
  std::vector<VkDescriptorBufferInfo> bufferInfos;

  for (auto& buffer : buffers) {
    bufferInfos.emplace_back(VkDescriptorBufferInfo{
        .buffer = buffer->vkBuffer(),
        .offset = 0,
        .range = buffer->size(),
    });
  }

  _bufferInfo.emplace_back(bufferInfos);

  ASSERT(_descriptorSets[set].vkSets[index] != VK_NULL_HANDLE,
         "Did you allocate the descriptor set before binding to it?");

  const VkWriteDescriptorSet writeDescSet = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = _descriptorSets[set].vkSets[index],
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = uint32_t(bufferInfos.size()),
      .descriptorType = type,
      .pImageInfo = nullptr,
      .pBufferInfo = _bufferInfo.back().data(),
  };

  _writeDescSets.emplace_back(std::move(writeDescSet));
}

void Pipeline::bindResource(uint32_t set, uint32_t binding, uint32_t index,
                            std::shared_ptr<Texture> texture, VkDescriptorType type) {
  _imageInfo.push_back(std::vector<VkDescriptorImageInfo>());
  _imageInfo.back().push_back(VkDescriptorImageInfo{
      .imageView = texture->vkImageView(),
      .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
  });

  ASSERT(_descriptorSets[set].vkSets[index] != VK_NULL_HANDLE,
         "Did you allocate the descriptor set before binding to it?");

  const VkWriteDescriptorSet writeDescSet = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = _descriptorSets[set].vkSets[index],
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = static_cast<uint32_t>(_imageInfo.back().size()),
      .descriptorType = type,
      .pImageInfo = _imageInfo.back().data(),
      .pBufferInfo = nullptr,
  };

  _writeDescSets.emplace_back(writeDescSet);
}

void Pipeline::bindResource(uint32_t set, uint32_t binding, uint32_t index,
                            std::span<std::shared_ptr<VkImageView>> imageViews,
                            VkDescriptorType type) {
  _imageInfo.push_back(std::vector<VkDescriptorImageInfo>());
  _imageInfo.back().reserve(imageViews.size());
  for (const auto& imview : imageViews) {
    _imageInfo.back().emplace_back(VkDescriptorImageInfo{
        .imageView = *imview,
        .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
    });
  }

  ASSERT(_descriptorSets[set].vkSets[index] != VK_NULL_HANDLE,
         "Did you allocate the descriptor set before binding to it?");

  const VkWriteDescriptorSet writeDescSet = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = _descriptorSets[set].vkSets[index],
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = static_cast<uint32_t>(_imageInfo.back().size()),
      .descriptorType = type,
      .pImageInfo = _imageInfo.back().data(),
      .pBufferInfo = nullptr,
  };

  _writeDescSets.emplace_back(writeDescSet);
}

void Pipeline::bindResource(uint32_t set, uint32_t binding, uint32_t index,
                            std::shared_ptr<Texture> texture,
                            std::shared_ptr<Sampler> sampler, VkDescriptorType type) {
  _imageInfo.push_back(std::vector<VkDescriptorImageInfo>());
  _imageInfo.back().push_back(VkDescriptorImageInfo{
      .sampler = sampler->vkSampler(),
      .imageView = texture->vkImageView(),
      .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
  });

  ASSERT(_descriptorSets[set].vkSets[index] != VK_NULL_HANDLE,
         "Did you allocate the descriptor set before binding to it?");

  const VkWriteDescriptorSet writeDescSet = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = _descriptorSets[set].vkSets[index],
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = static_cast<uint32_t>(_imageInfo.back().size()),
      .descriptorType = type,
      .pImageInfo = _imageInfo.back().data(),
      .pBufferInfo = nullptr,
  };

  _writeDescSets.emplace_back(writeDescSet);
}

void Pipeline::bindResource(uint32_t set, uint32_t binding, uint32_t index,
                            VkAccelerationStructureKHR* accelStructHandle) {
  _accelerationStructureInfo.push_back(VkWriteDescriptorSetAccelerationStructureKHR{
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
      .accelerationStructureCount = 1,
      .pAccelerationStructures = accelStructHandle,
  });

  ASSERT(_descriptorSets[set].vkSets[index] != VK_NULL_HANDLE,
         "Did you allocate the descriptor set before binding to it?");

  const VkWriteDescriptorSet writeDescSet = {
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .pNext = &_accelerationStructureInfo.back(),
      .dstSet = _descriptorSets[set].vkSets[index],
      .dstBinding = binding,
      .dstArrayElement = 0,
      .descriptorCount = 1u,
      .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
  };

  _writeDescSets.emplace_back(writeDescSet);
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

  if (desc.layoutFrom) {
    if (!desc.sets.empty() || !desc.pushConstants.empty())
      throw std::invalid_argument("layoutFrom excludes sets and push constants: " + _name);
    _layoutOwner = desc.layoutFrom;
    _vkPipelineLayout = desc.layoutFrom->vkPipelineLayout();
  } else {
    createLayout(desc.pushConstants);
  }

  const VkGraphicsPipelineCreateInfo pipelineInfo = {
      .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
      .pNext = desc.renderPass == VK_NULL_HANDLE ? &pipelineRenderingCreateInfo : nullptr,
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
      .renderPass = desc.renderPass,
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

  createLayout(desc.pushConstants);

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
  std::vector<VkDescriptorPoolSize> poolSizes;
  uint32_t maxSets = MAX_DESCRIPTOR_SETS;
  VkDescriptorPoolCreateFlags flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
  if (_descriptorSetMode == DescriptorSetMode::Recyclable) {
    const uint32_t copies = _setDescriptors.size() == 1 ? 512 : 16;
    maxSets = copies * static_cast<uint32_t>(_setDescriptors.size());
    std::map<VkDescriptorType, uint32_t> capacities;
    for (const auto& set : _setDescriptors)
      for (const auto& binding : set.bindings)
        capacities[binding.descriptorType] += binding.descriptorCount * copies;
    for (const auto& [type, count] : capacities) poolSizes.push_back({type, count});
  } else {
    flags |= VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    for (const auto& set : _setDescriptors)
      for (const auto& binding : set.bindings)
        poolSizes.push_back({binding.descriptorType, MAX_DESCRIPTOR_SETS});
  }

  const VkDescriptorPoolCreateInfo descriptorPoolInfo = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .flags = flags,
      .maxSets = maxSets,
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
    if (_descriptorSetMode != DescriptorSetMode::Recyclable ||
        (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL))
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

void Pipeline::createLayout(std::span<const VkPushConstantRange> pushConstants) {
  // Vulkan indexes this array by set number, independent of declaration order.
  std::vector<VkDescriptorSetLayout> layouts(_setDescriptors.size(), VK_NULL_HANDLE);
#if defined(_WIN32)
  constexpr VkDescriptorBindingFlags flagsToEnable =
      VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
      VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
  const bool indexed = _descriptorSetMode == DescriptorSetMode::Indexed;
#endif
  for (const auto& set : _setDescriptors) {
    if (set.set >= layouts.size() || layouts[set.set] != VK_NULL_HANDLE)
      throw std::invalid_argument("Pipeline descriptor set numbers must be unique and contiguous");
    auto& layout = _descriptorSets.try_emplace(set.set).first->second.vkLayout;

#if defined(_WIN32)
    std::vector<VkDescriptorBindingFlags> bindFlags(set.bindings.size(), flagsToEnable);
    const VkDescriptorSetLayoutBindingFlagsCreateInfo extendedInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .pNext = nullptr,
        .bindingCount = static_cast<uint32_t>(set.bindings.size()),
        .pBindingFlags = bindFlags.data(),
    };
#endif

    const VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
#if defined(_WIN32)
        .pNext = indexed ? &extendedInfo : nullptr,
        .flags =
            indexed ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT_EXT : 0u,
#endif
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
      .pushConstantRangeCount = static_cast<uint32_t>(pushConstants.size()),
      .pPushConstantRanges = pushConstants.data(),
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
