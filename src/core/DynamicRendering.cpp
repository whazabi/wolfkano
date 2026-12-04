#include "DynamicRendering.h"

#include <array>
#include <stdexcept>

namespace whzcore {

void DynamicRendering::beginRenderingCmd(
    VkCommandBuffer cmdBuffer, VkImage image, VkRenderingFlags flags,
    VkRect2D rectRenderSize, uint32_t layerCount, uint32_t viewMask,
    std::vector<AttachmentDescription> colorAttachmentDescList,
    const AttachmentDescription* depthAttachmentDescList,
    const AttachmentDescription* stencilAttachmentDescList, VkImageLayout oldLayout,
    VkImageLayout newLayout) {
  std::vector<VkRenderingAttachmentInfo> colorAttachments;

  for (auto& desc : colorAttachmentDescList) {
    VkRenderingAttachmentInfo renderingAttachmentInfo = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .pNext = nullptr,
        .imageView = desc.imageView,
        .imageLayout = desc.imageLayout,
        .resolveMode = desc.resolveModeFlagBits,
        .resolveImageView = desc.resolveImageView,
        .resolveImageLayout = desc.resolveImageLayout,
        .loadOp = desc.loadOp,
        .storeOp = desc.storeOp,
        .clearValue = desc.clearValue};

    colorAttachments.push_back(renderingAttachmentInfo);
  }

  VkRenderingAttachmentInfo depthAttachmentInfo;
  VkRenderingAttachmentInfo* depthAttachmentInfoPtr = nullptr;
  if (depthAttachmentDescList) {
    depthAttachmentInfo = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .pNext = nullptr,
        .imageView = depthAttachmentDescList->imageView,
        .imageLayout = depthAttachmentDescList->imageLayout,
        .resolveMode = depthAttachmentDescList->resolveModeFlagBits,
        .resolveImageView = depthAttachmentDescList->resolveImageView,
        .resolveImageLayout = depthAttachmentDescList->resolveImageLayout,
        .loadOp = depthAttachmentDescList->loadOp,
        .storeOp = depthAttachmentDescList->storeOp,
        .clearValue = depthAttachmentDescList->clearValue};
    depthAttachmentInfoPtr = &depthAttachmentInfo;
  }

  VkRenderingAttachmentInfo stencilAttachmentInfo;
  VkRenderingAttachmentInfo* stencilAttachmentInfoPtr = nullptr;
  if (stencilAttachmentDescList) {
    stencilAttachmentInfo = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .pNext = nullptr,
        .imageView = stencilAttachmentDescList->imageView,
        .imageLayout = stencilAttachmentDescList->imageLayout,
        .resolveMode = stencilAttachmentDescList->resolveModeFlagBits,
        .resolveImageView = stencilAttachmentDescList->resolveImageView,
        .resolveImageLayout = stencilAttachmentDescList->resolveImageLayout,
        .loadOp = stencilAttachmentDescList->loadOp,
        .storeOp = stencilAttachmentDescList->storeOp,
        .clearValue = stencilAttachmentDescList->clearValue};

    stencilAttachmentInfoPtr = &stencilAttachmentInfo;
  }

  VkRenderingInfo renderingInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
      .pNext = nullptr,
      .flags = flags,
      .renderArea = rectRenderSize,
      .layerCount = layerCount,
      .viewMask = viewMask,
      .colorAttachmentCount = static_cast<uint32_t>(colorAttachments.size()),
      .pColorAttachments = colorAttachments.data(),
      .pDepthAttachment = depthAttachmentInfoPtr,
      .pStencilAttachment = stencilAttachmentInfoPtr};

  if (oldLayout != newLayout) {
    const VkImageMemoryBarrier imageMemoryBarrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .oldLayout = oldLayout,
        .newLayout = newLayout,
        .image = image,
        .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                             .baseMipLevel = 0,
                             .levelCount = 1,
                             .baseArrayLayer = 0,
                             .layerCount = 1}};

    vkCmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &imageMemoryBarrier);
  }

  vkCmdBeginRendering(cmdBuffer, &renderingInfo);
}

void DynamicRendering::endRenderingCmd(VkCommandBuffer cmdBuffer, VkImage image,
                                       VkImageLayout oldLayout, VkImageLayout newLayout) {
  vkCmdEndRendering(cmdBuffer);

  if (oldLayout != newLayout) {
    const VkImageMemoryBarrier imageMemoryBarrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .oldLayout = oldLayout,
        .newLayout = newLayout,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        }};

    vkCmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &imageMemoryBarrier);
  }
}

void DynamicRendering::beginRenderingCmd(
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
