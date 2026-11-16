#pragma once
#include <map>

#include "core/Buffer.h"
#include "core/Context.h"
#include "core/Texture.h"

namespace whzengine {
// Common Vulkan plumbing used by the existing engine passes in hosted/offscreen mode.
class OffscreenPass {
 public:
  explicit OffscreenPass(whzcore::Context& context) : context(context) {}
  ~OffscreenPass();
  OffscreenPass(const OffscreenPass&) = delete;
  struct Binding {
    uint32_t binding;
    VkDescriptorType type;
    VkShaderStageFlags stages;
  };
  void Init(const std::string& vertex, const std::string& fragment,
            const std::vector<VkFormat>& colors, VkFormat depth,
            const std::vector<Binding>& bindings, uint32_t pushBytes = 0,
            bool vertices = false, bool lines = false, bool load = false,
            const std::string& vertexEntry = "vertexMain",
            const std::string& fragmentEntry = "fragmentMain");
  void InitCompute(const std::string& shader, const std::vector<Binding>& bindings,
                   uint32_t pushBytes = 0, const std::string& entry = "main");
  VkDescriptorSet Allocate();
  void Free(VkDescriptorSet set);
  void Image(VkDescriptorSet set, uint32_t binding, whzcore::Texture& image,
             VkSampler sampler,
             VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  void Buffer(VkDescriptorSet set, uint32_t binding, whzcore::Buffer& buffer);
  VkFramebuffer Framebuffer(const std::vector<VkImageView>& views, VkExtent2D extent);
  void Begin(VkCommandBuffer command, VkFramebuffer framebuffer, VkExtent2D extent,
             const std::vector<VkClearValue>& clears);
  void Bind(VkCommandBuffer command, VkDescriptorSet set);
  void End(VkCommandBuffer command);
  whzcore::Context& context;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkRenderPass renderPass = VK_NULL_HANDLE;

 private:
  void InitLayout(const std::vector<Binding>& bindings, uint32_t pushBytes,
                  VkShaderStageFlags stages);
  VkDescriptorSetLayout descriptorLayout = VK_NULL_HANDLE;
  std::vector<VkDescriptorPool> pools;
  std::map<VkDescriptorSet, VkDescriptorPool> allocations;
  std::vector<Binding> bindings;
  VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
};
}  // namespace whzengine
