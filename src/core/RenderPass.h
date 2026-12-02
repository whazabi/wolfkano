#pragma once

#include <memory>
#include <vector>

#include "Context.h"
#include "Texture.h"
#include "Utils.h"

namespace whzcore {

class Texture;

class RenderPass final {
 public:
  RenderPass(const RenderPass&) = delete;
  RenderPass& operator=(const RenderPass&) = delete;
  RenderPass(RenderPass&&) noexcept = default;
  RenderPass& operator=(RenderPass&&) noexcept = default;

  RenderPass(const Context& ctx, const std::vector<std::shared_ptr<Texture>> attachments,
             const std::vector<std::shared_ptr<Texture>> resolveAttachments,
             const std::vector<VkAttachmentLoadOp>& loadOp,
             const std::vector<VkAttachmentStoreOp>& storeOp,
             const std::vector<VkImageLayout>& layout, VkPipelineBindPoint bindPoint,
             const std::string& name = "");

  RenderPass(const Context& ctx, const std::vector<VkFormat> formats,
             const std::vector<VkImageLayout>& initialLayouts,
             const std::vector<VkImageLayout>& finalLayouts,
             const std::vector<VkAttachmentLoadOp>& loadOp,
             const std::vector<VkAttachmentStoreOp>& storeOp,
             VkPipelineBindPoint bindPoint,
             std::vector<uint32_t> resolveAttachmentsIndices,
             uint32_t depthAttachmentIndex, uint32_t stencilAttachmentIndex = UINT32_MAX,
             VkAttachmentLoadOp stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
             VkAttachmentStoreOp stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
             bool multiView = false, const std::string& name = "");

  RenderPass(const Context& ctx, const std::vector<VkFormat> formats,
             const std::vector<VkImageLayout>& initialLayouts,
             const std::vector<VkImageLayout>& finalLayouts,
             const std::vector<VkAttachmentLoadOp>& loadOp,
             const std::vector<VkAttachmentStoreOp>& storeOp,
             VkPipelineBindPoint bindPoint,
             std::vector<uint32_t> resolveAttachmentsIndices,
             uint32_t depthAttachmentIndex, uint32_t fragmentDensityMapIndex,
             uint32_t stencilAttachmentIndex = UINT32_MAX,
             VkAttachmentLoadOp stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
             VkAttachmentStoreOp stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
             bool multiView = false, const std::string& name = "");

  ~RenderPass();

  VkRenderPass vkRenderPass() const { return _renderPass; };

 private:
  const VolkDeviceTable* _dispatch = nullptr;
  VkDevice _device = VK_NULL_HANDLE;
  VkRenderPass _renderPass = VK_NULL_HANDLE;
};
}  // namespace whzcore