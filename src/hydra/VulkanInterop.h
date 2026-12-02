#pragma once

#include "core/Context.h"
#include "core/Texture.h"

#if defined(__linux__)
#include <unistd.h>
#endif

namespace hdWolfiInterop {

#if defined(__linux__)
class OwnedFd {
 public:
  OwnedFd() = default;
  ~OwnedFd() {
    if (value >= 0) close(value);
  }
  OwnedFd(const OwnedFd&) = delete;
  OwnedFd& operator=(const OwnedFd&) = delete;

  // A successful import takes ownership of the descriptor.
  void Transferred() { value = -1; }
  int value = -1;
};
#endif

inline void TransitionImage(const whzcore::Context& context, VkCommandBuffer cmd,
                            const whzcore::Texture& texture, VkImageLayout from,
                            VkImageLayout to) {
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = from == VK_IMAGE_LAYOUT_UNDEFINED
                              ? 0
                              : VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
  barrier.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
  barrier.oldLayout = from;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = texture.vkImage();
  barrier.subresourceRange = {
      VkImageAspectFlags(texture.isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT
                                           : VK_IMAGE_ASPECT_COLOR_BIT),
      0, 1, 0, 1};
  context.vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                    VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                    nullptr, 1, &barrier);
}

}  // namespace hdWolfiInterop
