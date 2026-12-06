#pragma once

#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "ShaderInterface.h"
#include "Utils.h"

namespace whzcore {

class Buffer;
class Context;
class ShaderModule;
class Texture;

class Pipeline final {
 public:
  using SetDescriptor = DescriptorSetDescriptor;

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
    // Applied to front and back faces when stencilTestEnabled.
    bool stencilTestEnabled = false;
    VkStencilOpState stencilOp = {};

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
    // Reuse this pipeline's layout instead of creating one from sets and
    // pushConstants (both must then be empty). Descriptor sets allocated from
    // layoutFrom bind to the new pipeline, e.g. one G-buffer pipeline per
    // material shader sharing the deferred pass's sets. Kept alive by the
    // new pipeline; the new pipeline cannot allocate descriptor sets.
    std::shared_ptr<const Pipeline> layoutFrom;
    // With sets, pushConstants and layoutFrom all empty, the layout is built
    // from the shaders' reflection with these options. Otherwise the given or
    // borrowed layout is checked against the reflection.
    LayoutOptions layoutOptions;
  };

  struct ComputePipelineDescriptor {
    std::vector<SetDescriptor> sets;
    std::weak_ptr<ShaderModule> computeShader;
    std::vector<VkPushConstantRange> pushConstants;
    std::vector<VkSpecializationMapEntry> specializationConstants;
    void* specializationData = nullptr;
    LayoutOptions layoutOptions;
  };

  static std::shared_ptr<Pipeline> createGraphics(const Context& context,
                                                  const GraphicsPipelineDescriptor& desc,
                                                  const std::string& name = "");
  static std::shared_ptr<Pipeline> createCompute(const Context& context,
                                                 const ComputePipelineDescriptor& desc,
                                                 const std::string& name = "");

  explicit Pipeline(const Context& context, const GraphicsPipelineDescriptor& desc,
                    const std::string& name = "");
  explicit Pipeline(const Context& context, const ComputePipelineDescriptor& desc,
                    const std::string& name = "");

  ~Pipeline();

  bool valid() const { return _vkPipeline == VK_NULL_HANDLE; }
  VkPipeline vkPipeline() const { return _vkPipeline; }
  VkPipelineLayout vkPipelineLayout() const { return _vkPipelineLayout; }
  // The sets and push constant ranges of the layout (the owner's if borrowed).
  const PipelineLayoutDescriptor& layout() const;

  // A parameter of this pipeline's shaders, from reflection. Throws
  // std::out_of_range if no stage declares it.
  const ShaderBinding& binding(std::string_view name) const;
  // The stages of the layout's push constant ranges, for updatePushConstants.
  VkShaderStageFlags pushConstantStages() const { return _pushConstantStages; }
  // The largest reflected push constant block; 0 if no stage declares one.
  uint32_t pushConstantSize() const { return _pushConstantSize; }
  // Throws std::logic_error unless T covers the reflected push constant
  // fields and fits the block (Slang may pad the block past the last field),
  // so a C++ struct cannot silently disagree with the shader's size.
  template <class T>
  void requirePushConstants() const {
    requirePushConstantSize(sizeof(T));
  }

  void updatePushConstants(VkCommandBuffer cmdBuffer, VkShaderStageFlags stageFlags,
                           uint32_t size, const void* data);
  // size bytes at offset of the push constant block.
  void updatePushConstants(VkCommandBuffer cmdBuffer, VkShaderStageFlags stageFlags,
                           uint32_t offset, uint32_t size, const void* data);

  void bind(VkCommandBuffer cmdBuffer);

  void bindVertexBuffer(VkCommandBuffer cmdBuffer, VkBuffer vertexBuffer);
  void bindIndexBuffer(VkCommandBuffer cmdBuffer, VkBuffer idxBuffer);

  VkDescriptorSet allocateDescriptorSet(uint32_t set = 0);
  // The caller must wait for GPU use of the set to finish before freeing it.
  void freeDescriptorSet(VkDescriptorSet set);

  void bindDescriptorSets(VkCommandBuffer cmdBuffer,
                          std::span<const VkDescriptorSet> sets, uint32_t firstSet = 0);

  // The descriptor info must outlive submission of the returned write.
  static VkWriteDescriptorSet imageDescriptorWrite(
      VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
      std::span<const VkDescriptorImageInfo> images);
  static VkWriteDescriptorSet bufferDescriptorWrite(
      VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
      std::span<const VkDescriptorBufferInfo> buffers);
  void updateImageDescriptor(
      VkDescriptorSet set, uint32_t binding, VkDescriptorType type, Texture& texture,
      VkSampler sampler,
      VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) const;
  void updateBufferDescriptor(VkDescriptorSet set, uint32_t binding,
                              VkDescriptorType type, const Buffer& buffer) const;

  // Writes by shader parameter name: the binding and descriptor type come
  // from reflection, so they follow the shader. Throws std::out_of_range if no
  // stage declares the name, std::invalid_argument if set was allocated here
  // for another set number than the parameter's.
  VkWriteDescriptorSet descriptorWrite(VkDescriptorSet set, std::string_view name,
                                       std::span<const VkDescriptorImageInfo> images,
                                       uint32_t firstElement = 0) const;
  VkWriteDescriptorSet descriptorWrite(VkDescriptorSet set, std::string_view name,
                                       std::span<const VkDescriptorBufferInfo> buffers,
                                       uint32_t firstElement = 0) const;
  void updateImageDescriptor(
      VkDescriptorSet set, std::string_view name, Texture& texture, VkSampler sampler,
      VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) const;
  void updateBufferDescriptor(VkDescriptorSet set, std::string_view name,
                              const Buffer& buffer) const;
  // The set number of a shader parameter, for allocateDescriptorSet.
  uint32_t setOf(std::string_view name) const { return binding(name).set; }

  // Submit immediately while the writes and their descriptor info are still in scope.
  // Writes to sets from allocateDescriptorSet are checked against the layout:
  // a binding it lacks, another descriptor type or too many elements throw
  // std::invalid_argument, naming the shader parameter.
  void updateDescriptorSets(std::span<const VkWriteDescriptorSet> writes) const;

 private:
  Pipeline(const Context& context, VkPipelineBindPoint bindPoint,
           const std::vector<SetDescriptor>& sets, const std::string& name);

  void createGraphicsPipeline(const GraphicsPipelineDescriptor& desc);
  void createComputePipeline(const ComputePipelineDescriptor& desc);
  // Builds the layout from reflection or checks the given one.
  void resolveLayout(std::span<const ShaderInterface* const> stages,
                     const std::vector<VkPushConstantRange>& pushConstants,
                     const LayoutOptions& options,
                     const std::shared_ptr<const Pipeline>& layoutFrom = {});
  void requirePushConstantSize(size_t size) const;
  // The reflected parameter, checked against the set number set was
  // allocated for (when allocated here).
  const ShaderBinding& bindingFor(VkDescriptorSet set, std::string_view name) const;
  void createLayout();
  VkDescriptorPool createDescriptorPool() const;
  std::pair<VkDescriptorSet, VkDescriptorPool> allocateOneDescriptorSet(uint32_t set);

  const Context* _context = nullptr;
  std::string _name;
  PipelineLayoutDescriptor _layout;
  VkPipelineBindPoint _bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  VkPipeline _vkPipeline = VK_NULL_HANDLE;
  VkPipelineLayout _vkPipelineLayout = VK_NULL_HANDLE;
  // Set when the layout is borrowed (GraphicsPipelineDescriptor::layoutFrom).
  std::shared_ptr<const Pipeline> _layoutOwner;
  VkShaderStageFlags _pushConstantStages = 0;
  // Reflected parameters of all stages, one per name.
  std::vector<ShaderBinding> _bindings;
  uint32_t _pushConstantSize = 0;
  uint32_t _pushConstantDataEnd = 0;  // End of the last reflected field.

  struct DescriptorSet {
    VkDescriptorSetLayout vkLayout = VK_NULL_HANDLE;
  };

  std::unordered_map<uint32_t, DescriptorSet> _descriptorSets;
  std::vector<VkDescriptorPool> _descriptorPools;
  struct DescriptorSetOwner {
    VkDescriptorPool pool;
    uint32_t set;  // Set number in the layout
  };
  std::unordered_map<VkDescriptorSet, DescriptorSetOwner> _descriptorSetOwners;
  mutable std::mutex _descriptorPoolMutex;
};
}  // namespace whzcore
