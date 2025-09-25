#include "DynamicRendering.h"

#include "Utils.h"

namespace whzcore {

std::string DynamicRendering::instanceExtensions() {
  return "VK_KHR_get_physical_device_properties2";
}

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

}  // namespace whzcore