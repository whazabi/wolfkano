#pragma once

// Access to an HgiVulkan host's device and textures.
//
// HgiVulkan's headers declare the Vulkan loader prototypes, while WOLFI calls
// Vulkan through volk pointers of the same names. HgiVulkanBridge.cpp is the
// only translation unit that includes HgiVulkan; it extracts handles and makes
// no Vulkan calls. Include Vulkan declarations (volk through core/Utils.h, or
// vulkan.h) before this header.
#if !defined(VULKAN_CORE_H_)
#error "Include Vulkan declarations before HgiVulkanBridge.h"
#endif

#include <pxr/imaging/hgi/texture.h>

PXR_NAMESPACE_OPEN_SCOPE

class Hgi;

struct HdWolfiHgiVulkanDevice {
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  uint32_t queueFamily = 0;
  PFN_vkGetMemoryFdKHR getMemoryFd = nullptr;
};

// True for an HgiVulkan host whose device exports memory and semaphores as
// file descriptors.
bool HdWolfiGetHgiVulkanDevice(Hgi* hgi, HdWolfiHgiVulkanDevice* device);

// An exportable host texture and what an importer needs to alias it.
struct HdWolfiHgiVulkanImage {
  HgiTextureHandle texture;
  VkImage image = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageUsageFlags usage = 0;
  VkImageCreateFlags flags = 0;
  VkExtent3D extent{};
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize offset = 0;
  VkDeviceSize memorySize = 0;
  uint32_t memoryType = 0;
  bool dedicated = false;
};

// Creates a 2D, single-sample texture in the host's interop memory pool and
// moves it out of the undefined layout.
bool HdWolfiCreateHgiVulkanImage(Hgi* hgi, const HgiTextureDesc& desc,
                                 HdWolfiHgiVulkanImage* image, std::string* reason);

// The layout HgiVulkan tracks for the texture after its recorded commands.
VkImageLayout HdWolfiGetHgiVulkanLayout(const HgiTextureHandle& texture);

// The host's resource command buffer, submitted ahead of its next work.
VkCommandBuffer HdWolfiAcquireHgiVulkanCommands(Hgi* hgi);

// Submits the host's buffered commands without waiting.
void HdWolfiFlushHgiVulkan(Hgi* hgi);

// Submits the host's buffered commands and waits for its queue to finish.
void HdWolfiWaitHgiVulkan(Hgi* hgi);

PXR_NAMESPACE_CLOSE_SCOPE
