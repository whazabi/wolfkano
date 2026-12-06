#include "DynamicRendering.h"

#include <array>
#include <stdexcept>

namespace whzcore {

void beginRenderingCmd(
    const VolkDeviceTable& vk, VkCommandBuffer cmd, VkExtent2D extent,
    std::span<const VkImageView> colors, VkImageView depth,
    std::span<const VkClearValue> clears, VkAttachmentLoadOp loadOp, VkImageView stencil,
    VkImageLayout stencilLayout) {
  std::array<VkRenderingAttachmentInfo, 8> colorAttachments;
  if (colors.size() > colorAttachments.size())
    throw std::invalid_argument("Too many color attachments for an engine pass");

  auto attachment = [&](VkImageView view, VkImageLayout layout, size_t index) {
    return VkRenderingAttachmentInfo{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = view,
        .imageLayout = layout,
        .loadOp = loadOp,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = index < clears.size() ? clears[index] : VkClearValue{},
    };
  };
  for (size_t i = 0; i < colors.size(); ++i)
    colorAttachments[i] = attachment(colors[i], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, i);
  const auto depthAttachment = attachment(depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                          colors.size());
  // A stencil attachment's clear value follows the color and depth values.
  auto stencilAttachment =
      attachment(stencil, stencilLayout, colors.size() + (depth != VK_NULL_HANDLE ? 1 : 0));
  // A read-only stencil may be sampled in the same pass; storing it would be a write.
  if (stencilLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ||
      stencilLayout == VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL)
    stencilAttachment.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
  const VkRenderingInfo rendering{
      .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
      .renderArea = {{0, 0}, extent},
      .layerCount = 1,
      .colorAttachmentCount = static_cast<uint32_t>(colors.size()),
      .pColorAttachments = colorAttachments.data(),
      .pDepthAttachment = depth != VK_NULL_HANDLE ? &depthAttachment : nullptr,
      .pStencilAttachment = stencil != VK_NULL_HANDLE ? &stencilAttachment : nullptr,
  };
  vk.vkCmdBeginRendering(cmd, &rendering);
  const VkViewport viewport{0, float(extent.height), float(extent.width), -float(extent.height), 0, 1};
  vk.vkCmdSetViewport(cmd, 0, 1, &viewport);
  vk.vkCmdSetScissor(cmd, 0, 1, &rendering.renderArea);
}

}  // namespace whzcore
