#include "Pipeline.h"

#include "Buffer.h"
#include "Context.h"
#include "RenderPass.h"
#include "Sampler.h"
#include "Texture.h"

namespace whzcore {

static constexpr int MAX_DESCRIPTOR_SETS = 4096 * 3;

Pipeline::Pipeline(const Context* ctx, const GraphicsPipelineDescriptor& desc,
                   VkRenderPass renderPass, const std::string& name)
    : _context(ctx),
      _graphicsPipelineDescriptor(desc),
      _bindPoint(VK_PIPELINE_BIND_POINT_GRAPHICS),
      _vkRenderPass(renderPass),
      _name(name) {
  createGraphicsPipeline();
}

Pipeline::Pipeline(const Context* ctx, const ComputePipelineDescriptor& desc,
                   const std::string& name)
    : _context(ctx),
      _computePipelineDescriptor(desc),
      _bindPoint(VK_PIPELINE_BIND_POINT_COMPUTE),
      _name(name) {
  createComputePipeline();
}

Pipeline::~Pipeline() {
  const auto device = _context->device();

  _context->vk().vkDestroyPipeline(device, _vkPipeline, nullptr);
  _context->vk().vkDestroyPipelineLayout(device, _vkPipelineLayout, nullptr);
  _context->vk().vkDestroyDescriptorPool(device, _vkDescriptorPool, nullptr);

  for (const auto& set : _descriptorSets) {
    _context->vk().vkDestroyDescriptorSetLayout(device, set.second.vkLayout, nullptr);
  }
}

void Pipeline::updatePushConstants(VkCommandBuffer cmdBuffer, VkShaderStageFlags flags,
                                   uint32_t size, const void* data) {
  _context->vk().vkCmdPushConstants(cmdBuffer, _vkPipelineLayout, flags, 0, size, data);
}

void Pipeline::bind(VkCommandBuffer cmdBuffer) {
  _context->vk().vkCmdBindPipeline(cmdBuffer, _bindPoint, _vkPipeline);

  updateDescriptorSets();
}

void Pipeline::allocateDescriptors(const std::vector<SetAndCount>& setAndCount) {
  if (_vkDescriptorPool == VK_NULL_HANDLE) {
    initDescriptorPool();
  }

  for (auto set : setAndCount) {
    ASSERT(_descriptorSets.contains(set.set),
           "This pipeline doesn't have the requested descriptor set");

    const VkDescriptorSetAllocateInfo allocInfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = _vkDescriptorPool,
        .descriptorSetCount = 1,
        .pSetLayouts = &_descriptorSets[set.set].vkLayout,
    };

    for (size_t i = 0; i < set.count; ++i) {
      VkDescriptorSet descSet(VK_NULL_HANDLE);
      VK_CHECK(_context->vk().vkAllocateDescriptorSets(_context->device(), &allocInfo,
                                                       &descSet));
      _descriptorSets[set.set].vkSets.push_back(descSet);
      _context->setVkObjectName(descSet, VK_OBJECT_TYPE_DESCRIPTOR_SET,
                                "DescriptorSet: " + set.name + " " + std::to_string(i));
    }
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

void Pipeline::createGraphicsPipeline() {
  const VkSpecializationInfo vertexSpecializationInfo{
      .mapEntryCount =
          static_cast<uint32_t>(_graphicsPipelineDescriptor.vertexSpecConstants.size()),
      .pMapEntries = _graphicsPipelineDescriptor.vertexSpecConstants.data(),
      .dataSize = !_graphicsPipelineDescriptor.vertexSpecConstants.empty()
                      ? _graphicsPipelineDescriptor.vertexSpecConstants.back().offset +
                            _graphicsPipelineDescriptor.vertexSpecConstants.back().size
                      : 0,
      .pData = _graphicsPipelineDescriptor.vertexSpecializationData,
  };

  const VkSpecializationInfo fragmentSpecializationInfo{
      .mapEntryCount =
          static_cast<uint32_t>(_graphicsPipelineDescriptor.fragmentSpecConstants.size()),
      .pMapEntries = _graphicsPipelineDescriptor.fragmentSpecConstants.data(),
      .dataSize = !_graphicsPipelineDescriptor.fragmentSpecConstants.empty()
                      ? _graphicsPipelineDescriptor.fragmentSpecConstants.back().offset +
                            _graphicsPipelineDescriptor.fragmentSpecConstants.back().size
                      : 0,
      .pData = _graphicsPipelineDescriptor.fragmentSpecializationData,
  };

  const auto vertShader = _graphicsPipelineDescriptor.vertexShader.lock();
  ASSERT(vertShader,
         "Vertex's ShaderModule has been destroyed before being used to create "
         "a pipeline");
  const auto fragShader = _graphicsPipelineDescriptor.fragmentShader.lock();
  ASSERT(fragShader,
         "Vertex's ShaderModule has been destroyed before being used to create "
         "a pipeline");
  std::array<VkPipelineShaderStageCreateInfo, 2> shaderStages = {

      VkPipelineShaderStageCreateInfo{
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = vertShader->vkShaderStageFlags(),
          .module = vertShader->vkShaderModule(),
          .pName = vertShader->entryPoint().c_str(),
          .pSpecializationInfo = !_graphicsPipelineDescriptor.vertexSpecConstants.empty()
                                     ? &vertexSpecializationInfo
                                     : nullptr,
      },
      VkPipelineShaderStageCreateInfo{
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = fragShader->vkShaderStageFlags(),
          .module = fragShader->vkShaderModule(),
          .pName = fragShader->entryPoint().c_str(),
          .pSpecializationInfo =
              !_graphicsPipelineDescriptor.fragmentSpecConstants.empty()
                  ? &fragmentSpecializationInfo
                  : nullptr,
      },
  };

  const VkPipelineVertexInputStateCreateInfo vertexInputCreateInfo = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
      .vertexBindingDescriptionCount = 0,
      .vertexAttributeDescriptionCount = 0,
  };

  const VkPipelineInputAssemblyStateCreateInfo inputAssembly = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
      .topology = _graphicsPipelineDescriptor.primTopology,
      .primitiveRestartEnable = VK_FALSE,
  };

  // viewport & scissor stuff
  const VkViewport viewport = _graphicsPipelineDescriptor.viewport.toVkViewPort();

  const VkRect2D scissor = {
      .offset =
          {
              .x = 0,
              .y = 0,
          },
      .extent = _graphicsPipelineDescriptor.viewport.toVkExtents(),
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
      .cullMode = VkCullModeFlags(_graphicsPipelineDescriptor.cullMode),
      .frontFace = _graphicsPipelineDescriptor.frontFace,
      .depthBiasEnable = VK_FALSE,
      .depthBiasConstantFactor = 0.0f,  // Optional
      .depthBiasClamp = 0.0f,           // Optional
      .depthBiasSlopeFactor = 0.0f,     // Optional
      .lineWidth = 1.0f,
  };

  const VkPipelineMultisampleStateCreateInfo multisampling = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
      .rasterizationSamples = _graphicsPipelineDescriptor.sampleCount,
      .sampleShadingEnable = VK_FALSE,
      .minSampleShading = 1.0f,           // Optional
      .pSampleMask = nullptr,             // Optional
      .alphaToCoverageEnable = VK_FALSE,  // Optional
      .alphaToOneEnable = VK_FALSE,       // Optional
  };

  std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachments;

  if (_graphicsPipelineDescriptor.blendAttachmentStates.size() > 0) {
    ASSERT(_graphicsPipelineDescriptor.blendAttachmentStates.size() ==
               _graphicsPipelineDescriptor.colorTextureFormats.size(),
           "Blend states need to be provided for all color textures");
    colorBlendAttachments = _graphicsPipelineDescriptor.blendAttachmentStates;
  } else {
    colorBlendAttachments = std::vector<VkPipelineColorBlendAttachmentState>(
        _graphicsPipelineDescriptor.colorTextureFormats.size(),
        {
            .blendEnable = _graphicsPipelineDescriptor.blendEnabled,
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

  // Descriptor Set
  initDescriptorLayout();

  // End of descriptor set layout
  // TODO: does order matter in descSetLayouts? YES!
  std::vector<VkDescriptorSetLayout> descSetLayouts(_descriptorSets.size());
  for (const auto& set : _descriptorSets) {
    descSetLayouts[set.first] = set.second.vkLayout;
  }

  _vkPipelineLayout =
      createPipelineLayout(descSetLayouts, _graphicsPipelineDescriptor.pushConstants);

  const VkPipelineDepthStencilStateCreateInfo depthStencilState = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
      .depthTestEnable = _graphicsPipelineDescriptor.depthTestEnabled,
      .depthWriteEnable = _graphicsPipelineDescriptor.depthWriteEnabled,
      .depthCompareOp = _graphicsPipelineDescriptor.depthCompareOp,
      .depthBoundsTestEnable = VK_FALSE,
      .stencilTestEnable = VK_FALSE,
      .front = {},
      .back = {},
      .minDepthBounds = 0.0f,
      .maxDepthBounds = 1.0f,
  };

  const VkPipelineDynamicStateCreateInfo dynamicState = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
      .dynamicStateCount =
          static_cast<uint32_t>(_graphicsPipelineDescriptor.dynamicStates.size()),
      .pDynamicStates = _graphicsPipelineDescriptor.dynamicStates.data(),
  };

  // only used for dynamic rendering
  const VkPipelineRenderingCreateInfo pipelineRenderingCreateInfo = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
      .colorAttachmentCount =
          uint32_t(_graphicsPipelineDescriptor.colorTextureFormats.size()),
      .pColorAttachmentFormats = _graphicsPipelineDescriptor.colorTextureFormats.data(),
      .depthAttachmentFormat = _graphicsPipelineDescriptor.depthTextureFormat,
      .stencilAttachmentFormat = _graphicsPipelineDescriptor.stencilTextureFormat,
  };

  const VkGraphicsPipelineCreateInfo pipelineInfo = {
      .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
      .pNext = _graphicsPipelineDescriptor.useDynamicRendering
                   ? &pipelineRenderingCreateInfo
                   : nullptr,
      .stageCount = uint32_t(shaderStages.size()),
      .pStages = shaderStages.data(),
      .pVertexInputState = &_graphicsPipelineDescriptor.vertexInputInfo,
      .pInputAssemblyState = &inputAssembly,
      .pViewportState = &viewportState,
      .pRasterizationState = &rasterizer,
      .pMultisampleState = &multisampling,
      .pDepthStencilState = &depthStencilState,  // Optional
      .pColorBlendState = &colorBlending,
      .pDynamicState = &dynamicState,
      .layout = _vkPipelineLayout,
      .renderPass = _vkRenderPass,
      .basePipelineHandle = VK_NULL_HANDLE,  // Optional
      .basePipelineIndex = -1,               // Optional
  };

  VK_CHECK(_context->vk().vkCreateGraphicsPipelines(
      _context->device(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &_vkPipeline));

  _context->setVkObjectName(_vkPipeline, VK_OBJECT_TYPE_PIPELINE,
                            "Graphics pipeline: " + _name);
}  // namespace VulkanCore

void Pipeline::createComputePipeline() {
  const auto computeShader = _computePipelineDescriptor.computeShader.lock();
  ASSERT(computeShader,
         "Compute's ShaderModule has been destroyed before being used to create "
         "a pipeline");

  const VkSpecializationInfo specializationInfo{
      .mapEntryCount = static_cast<uint32_t>(
          _computePipelineDescriptor.specializationConstants.size()),
      .pMapEntries = _computePipelineDescriptor.specializationConstants.data(),
      .dataSize = !_computePipelineDescriptor.specializationConstants.empty()
                      ? _computePipelineDescriptor.specializationConstants.back().offset +
                            _computePipelineDescriptor.specializationConstants.back().size
                      : 0,
      .pData = _computePipelineDescriptor.specializationData,
  };

  initDescriptorLayout();

  // Vulkan indexes this array by set number, not unordered-map iteration order.
  std::vector<VkDescriptorSetLayout> descSetLayouts(_descriptorSets.size());
  for (const auto& set : _descriptorSets) {
    descSetLayouts.at(set.first) = set.second.vkLayout;
  }

  _vkPipelineLayout =
      createPipelineLayout(descSetLayouts, _computePipelineDescriptor.pushConstants);

  VkPipelineShaderStageCreateInfo shaderStage{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
      .stage = computeShader->vkShaderStageFlags(),
      .module = computeShader->vkShaderModule(),
      .pName = computeShader->entryPoint().c_str(),
  };

  VkComputePipelineCreateInfo computePipelineCreateInfo{
      .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
      .flags = 0,
      .stage = shaderStage,
      .layout = _vkPipelineLayout,
  };
  VK_CHECK(_context->vk().vkCreateComputePipelines(_context->device(), VK_NULL_HANDLE, 1,
                                                   &computePipelineCreateInfo,
                                                   VK_NULL_HANDLE, &_vkPipeline));
  _context->setVkObjectName(_vkPipeline, VK_OBJECT_TYPE_PIPELINE,
                            "Compute pipeline: " + _name);
}

VkPipelineLayout Pipeline::createPipelineLayout(
    const std::vector<VkDescriptorSetLayout>& descLayouts,
    const std::vector<VkPushConstantRange>& pushConsts) const {
  const VkPipelineLayoutCreateInfo pipelineLayoutInfo = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .setLayoutCount = (uint32_t)descLayouts.size(),
      .pSetLayouts = descLayouts.data(),
      .pushConstantRangeCount =
          !pushConsts.empty() ? static_cast<uint32_t>(pushConsts.size()) : 0,
      .pPushConstantRanges = !pushConsts.empty() ? pushConsts.data() : nullptr,
  };

  VkPipelineLayout pipelineLayout{VK_NULL_HANDLE};
  VK_CHECK(_context->vk().vkCreatePipelineLayout(_context->device(), &pipelineLayoutInfo,
                                                 nullptr, &pipelineLayout));
  _context->setVkObjectName(pipelineLayout, VK_OBJECT_TYPE_PIPELINE_LAYOUT,
                            "pipeline layout: " + _name);

  return pipelineLayout;
}

void Pipeline::initDescriptorPool() {
  std::vector<SetDescriptor> sets;

  if (_bindPoint == VK_PIPELINE_BIND_POINT_GRAPHICS) {
    sets = _graphicsPipelineDescriptor.sets;
  } else if (_bindPoint == VK_PIPELINE_BIND_POINT_COMPUTE) {
    sets = _computePipelineDescriptor.sets;
  }

  std::vector<VkDescriptorPoolSize> poolSizes;
  for (size_t setIndex = 0; const auto& set : sets) {
    for (const auto& binding : set.bindings) {
      poolSizes.push_back({binding.descriptorType, MAX_DESCRIPTOR_SETS});
    }
  }

  const VkDescriptorPoolCreateInfo descriptorPoolInfo = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT |
               VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
      .maxSets = MAX_DESCRIPTOR_SETS,
      .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
      .pPoolSizes = poolSizes.data(),
  };
  VK_CHECK(_context->vk().vkCreateDescriptorPool(_context->device(), &descriptorPoolInfo,
                                                 nullptr, &_vkDescriptorPool));
  _context->setVkObjectName(_vkDescriptorPool, VK_OBJECT_TYPE_DESCRIPTOR_POOL,
                            "Graphics pipeline descriptor pool: " + _name);
}

void Pipeline::initDescriptorLayout() {
  std::vector<SetDescriptor> sets;

  if (_bindPoint == VK_PIPELINE_BIND_POINT_GRAPHICS) {
    sets = _graphicsPipelineDescriptor.sets;
  } else if (_bindPoint == VK_PIPELINE_BIND_POINT_COMPUTE) {
    sets = _computePipelineDescriptor.sets;
  }
  constexpr VkDescriptorBindingFlags flagsToEnable =
      VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
      VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
  /* | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT; */  // This is disabled
                                                        // because the feature
                                                        // is disabled. See
                                                        // Context::createDefaultFeatureChain
  for (size_t setIndex = 0; const auto& set : sets) {
    std::vector<VkDescriptorBindingFlags> bindFlags(set.bindings.size(), flagsToEnable);
    /* this won't work for android */
    const VkDescriptorSetLayoutBindingFlagsCreateInfo extendedInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .pNext = nullptr,
        .bindingCount = static_cast<uint32_t>(set.bindings.size()),
        .pBindingFlags = bindFlags.data(),
    };
    /* end of not working for android */

    const VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
    /* the next two lines won't work for android */
#if defined(_WIN32)
        .pNext = &extendedInfo,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT_EXT,
#endif
        /* end of not working for android*/
        .bindingCount = static_cast<uint32_t>(set.bindings.size()),
        .pBindings = !set.bindings.empty() ? set.bindings.data() : nullptr,
    };

    VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;
    VK_CHECK(_context->vk().vkCreateDescriptorSetLayout(_context->device(), &dslci,
                                                        nullptr, &descriptorSetLayout));
    _context->setVkObjectName(descriptorSetLayout, VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT,
                              "Graphics pipeline descriptor set " +
                                  std::to_string(setIndex++) + " layout: " + _name);
    _descriptorSets[set.set].vkLayout = descriptorSetLayout;
  }
}

}  // namespace whzcore
