#pragma once

#include <span>

#include "Utils.h"

namespace whzcore {

void beginRenderingCmd(
    const VolkDeviceTable& vk, VkCommandBuffer cmd, VkExtent2D extent,
    std::span<const VkImageView> colors, VkImageView depth = VK_NULL_HANDLE,
    std::span<const VkClearValue> clears = {},
    VkAttachmentLoadOp loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
    VkImageView stencil = VK_NULL_HANDLE,
    VkImageLayout stencilLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);

}  // namespace whzcore
