#pragma once

#include <list>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

#include "Buffer.h"
#include "Context.h"
#include "RenderPass.h"
#include "Sampler.h"
#include "ShaderModule.h"
#include "Texture.h"
#include "Utils.h"

namespace whzcore {
class Pipeline final {
 public:
  struct SetDescriptor {
    uint32_t set;
    std::vector<VkDescriptorSetLayoutBinding> bindings;
  };

  class ViewPort {
   public:
    ViewPort(const VkExtent2D& extents) { _vkViewport = fromExtents(extents); }
    ViewPort() = default;
    ViewPort(const ViewPort&) = default;
    ViewPort& operator=(const ViewPort&) = default;

    ViewPort(const VkViewport& vp) : _vkViewport(vp) {}

    ViewPort& operator=(const VkViewport& vp) {
      _vkViewport = vp;
      return *this;
    }

    ViewPort& operator=(const VkExtent2D& extents) {
      _vkViewport = fromExtents(extents);
      return *this;
    }

    VkExtent2D toVkExtents() const {
      return VkExtent2D{static_cast<uint32_t>(std::abs(_vkViewport.width)),
                        static_cast<uint32_t>(std::abs(_vkViewport.height))};
    }

    VkViewport toVkViewPort() const { return _vkViewport; };

   private:
    VkViewport fromExtents(const VkExtent2D& extents) {
      VkViewport v;
      v.x = 0;
      v.y = 0;
      v.width = extents.width;
      v.height = extents.height;
      v.minDepth = 0.0f;
      v.maxDepth = 1.0f;
      return v;
    }

    VkViewport _vkViewport = {};
  };

  struct GraphicsPipelineDescriptor {
    std::vector<SetDescriptor> sets;
    std::weak_ptr<ShaderModule> vertexShader;
    std::weak_ptr<ShaderModule> fragmentShader;
    std::vector<VkPushConstantRange> pushConstants;
    std::vector<VkDynamicState> dynamicStates;
    bool useDynamicRendering = false;
    std::vector<VkFormat> colorTextureFormats;
    VkFormat depthTextureFormat = VK_FORMAT_UNDEFINED;
    VkFormat stencilTextureFormat = VK_FORMAT_UNDEFINED;

    VkPrimitiveTopology primTopology =
        VkPrimitiveTopology::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT;
    VkCullModeFlagBits cullMode = VK_CULL_MODE_BACK_BIT;
    VkFrontFace frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    ViewPort viewport;
    bool blendEnabled = false;
    uint32_t numBlendAttachments = 0;
    bool depthTestEnabled = true;
    bool depthWriteEnabled = true;
    VkCompareOp depthCompareOp = VK_COMPARE_OP_LESS;

    VkPipelineVertexInputStateCreateInfo vertexInputInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 0,
        .vertexAttributeDescriptionCount = 0,
    };

    std::vector<VkSpecializationMapEntry> vertexSpecConstants;
    std::vector<VkSpecializationMapEntry> fragmentSpecConstants;
    void* vertexSpecializationData = nullptr;
    void* fragmentSpecializationData = nullptr;
    std::vector<VkPipelineColorBlendAttachmentState> blendAttachmentStates;
  };

  struct ComputePipelineDescriptor {
    std::vector<SetDescriptor> sets;
    std::weak_ptr<ShaderModule> computeShader;
    std::vector<VkPushConstantRange> pushConstants;
    std::vector<VkSpecializationMapEntry> specializationConstants;
    void* specializationData = nullptr;
  };

  explicit Pipeline(const Context* ctx, const GraphicsPipelineDescriptor& desc,
                    VkRenderPass renderPass, const std::string& name = "");
  explicit Pipeline(const Context* ctx, const ComputePipelineDescriptor& desc,
                    const std::string& name = "");

  ~Pipeline();

  bool valid() const { return _vkPipeline == VK_NULL_HANDLE; }
  VkPipeline vkPipeline() const { return _vkPipeline; }
  VkPipelineLayout vkPipelineLayout() const { return _vkPipelineLayout; }

  void updatePushConstants(VkCommandBuffer cmdBuffer, VkShaderStageFlags stageFlags,
                           uint32_t size, const void* data);

  void bind(VkCommandBuffer cmdBuffer);

  void bindVertexBuffer(VkCommandBuffer cmdBuffer, VkBuffer vertexBuffer);
  void bindIndexBuffer(VkCommandBuffer cmdBuffer, VkBuffer idxBuffer);

  struct SetAndCount {
    uint32_t set;
    uint32_t count;
    std::string name;
  };

  void allocateDescriptors(const std::vector<SetAndCount>& setAndCount);

  struct SetAndBindIndex {
    uint32_t set;
    uint32_t bindIdx;
  };

  void bindDescriptorSets(VkCommandBuffer cmdBuffer,
                          const std::vector<SetAndBindIndex>& sets);

  struct SetBindings {
    uint32_t set = 0;
    uint32_t binding = 0;
    std::span<std::shared_ptr<Texture>> textures;
    std::span<std::shared_ptr<Sampler>> samplers;
    std::shared_ptr<Buffer> buffer;
    uint32_t index = 0;
    uint32_t offset = 0;
    VkDeviceSize bufferBytes = 0;
  };

  void updateSamplersDescriptorSets(uint32_t set, uint32_t idx,
                                    const std::vector<SetBindings>& bindings);
  void updateTexturesDescriptorSets(uint32_t set, uint32_t idx,
                                    const std::vector<SetBindings>& bindings);
  void updateBuffersDescriptorSets(uint32_t set, uint32_t idx, VkDescriptorType type,
                                   const std::vector<SetBindings>& bindings);
  void updateDescriptorSets();

  void bindResource(uint32_t set, uint32_t binding, uint32_t idx,
                    std::shared_ptr<Buffer> buffer, uint32_t offset, uint32_t size,
                    VkDescriptorType type, VkFormat format = VK_FORMAT_UNDEFINED);
  void bindResource(uint32_t set, uint32_t binding, uint32_t idx,
                    std::span<std::shared_ptr<Texture>> textures,
                    std::shared_ptr<Sampler> sampler = nullptr,
                    uint32_t dstArrayElement = 0);
  void bindResource(uint32_t set, uint32_t binding, uint32_t idx,
                    std::span<std::shared_ptr<Sampler>> samplers);
  void bindResource(uint32_t set, uint32_t binding, uint32_t idx,
                    std::span<std::shared_ptr<VkImageView>> imageViews,
                    VkDescriptorType type);
  void bindResource(uint32_t set, uint32_t binding, uint32_t idx,
                    std::vector<std::shared_ptr<Buffer>> buffers, VkDescriptorType type);
  void bindResource(uint32_t set, uint32_t binding, uint32_t idx,
                    std::shared_ptr<Texture> texture, VkDescriptorType type);
  void bindResource(uint32_t set, uint32_t binding, uint32_t idx,
                    std::shared_ptr<Texture> texture, std::shared_ptr<Sampler> sampler,
                    VkDescriptorType type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
  void bindResource(uint32_t set, uint32_t binding, uint32_t idx,
                    VkAccelerationStructureKHR* accelStructHandle);

 private:
  void createGraphicsPipeline();
  void createComputePipeline();

  VkPipelineLayout createPipelineLayout(
      const std::vector<VkDescriptorSetLayout>& descLayouts,
      const std::vector<VkPushConstantRange>& pushConstants) const;

  void initDescriptorPool();
  void initDescriptorLayout();

  const Context* _context = nullptr;
  std::string _name;
  GraphicsPipelineDescriptor _graphicsPipelineDescriptor;
  ComputePipelineDescriptor _computePipelineDescriptor;
  VkPipelineBindPoint _bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  VkPipeline _vkPipeline = VK_NULL_HANDLE;
  VkPipelineLayout _vkPipelineLayout = VK_NULL_HANDLE;
  VkRenderPass _vkRenderPass = VK_NULL_HANDLE;

  struct DescriptorSet {
    std::vector<VkDescriptorSet> vkSets;
    VkDescriptorSetLayout vkLayout = VK_NULL_HANDLE;
  };

  std::unordered_map<uint32_t, DescriptorSet> _descriptorSets;
  VkDescriptorPool _vkDescriptorPool = VK_NULL_HANDLE;
  std::vector<VkPushConstantRange> _pushConstants;

  std::list<std::vector<VkDescriptorBufferInfo>> _bufferInfo;
  std::list<VkBufferView> _bufferViewInfo;
  std::list<std::vector<VkDescriptorImageInfo>> _imageInfo;
  std::vector<VkWriteDescriptorSetAccelerationStructureKHR> _accelerationStructureInfo;
  std::vector<VkWriteDescriptorSet> _writeDescSets;
  std::mutex _mutex;
};
}  // namespace whzcore
