#include "FrameBuffer.h"

#include <vector>

#include "Context.h"
#include "Texture.h"

namespace whzcore {
FrameBuffer::FrameBuffer(const Context& ctx, VkDevice device, VkRenderPass renderPass,
                         const std::vector<std::shared_ptr<Texture>>& attachments,
                         const std::shared_ptr<Texture> depthAttachment,
                         const std::shared_ptr<Texture> stencilAttachment,
                         const std::string& name)
    : _dispatch(&ctx.vk()), _device(device) {
  std::vector<VkImageView> imageViews;
  for (const auto& texture : attachments) {
    imageViews.push_back(texture->vkImageView(0));
  }
  if (depthAttachment) {
    imageViews.push_back(depthAttachment->vkImageView(0));
  }
  if (stencilAttachment) {
    imageViews.push_back(stencilAttachment->vkImageView(0));
  }

  ASSERT(!imageViews.empty(),
         "Creating a framebuffer without attachments is not supported");

  const uint32_t width = !attachments.empty() ? attachments[0]->vkExtents().width
                                              : depthAttachment->vkExtents().width;
  const uint32_t height = !attachments.empty() ? attachments[0]->vkExtents().height
                                               : depthAttachment->vkExtents().height;

  const VkFramebufferCreateInfo framebufferInfo = {
      .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
      .renderPass = renderPass,
      .attachmentCount = static_cast<uint32_t>(imageViews.size()),
      .pAttachments = imageViews.data(),
      .width = width,
      .height = height,
      .layers = 1};

  VK_CHECK(
      _dispatch->vkCreateFramebuffer(_device, &framebufferInfo, nullptr, &_framebuffer));
  ctx.setVkObjectName(_framebuffer, VK_OBJECT_TYPE_FRAMEBUFFER, "Framebuffer: " + name);
}

FrameBuffer::~FrameBuffer() {
  _dispatch->vkDestroyFramebuffer(_device, _framebuffer, nullptr);
}

}  // namespace whzcore