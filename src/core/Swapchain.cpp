#include "Swapchain.h"
#include "Utils.h"

namespace whzcore {
Swapchain::Swapchain(const Context& context, const PhysicalDevice& physicalDevice,
                     VkSurfaceKHR surface, VkQueue presentQueue, VkFormat imageFormat,
                     VkColorspaceKHR imageColorSpace, VkPresentModeKHR presentMode,
                     VkExtent2D extent, const std::string& name)
    : _device{context.device()}, _presentQueue{presentQueue}, _extent{extent} {
  const uint32_t imgCount =
      std::clamp(physicalDevice.surfaceCapabilities().minImgCount + 1,
                 physicalDevice.surfaceCapabilities().minImgCount,
                 physicalDevice.surfaceCapabilities().maxImgCount);

  const auto presentFamIdx = physicalDevice.presentationFamilyIndex();
  ASSERT(presentFamIdx.has_value(), "Physical device does not support presentation");

  const bool presentationQueueIsShared =
      physicalDevice.graphicsFamilyIndex().value() == presentFamIdx.value();

  std::array<uint32_t, 2> famIdxs{physicalDevice.graphicsFamilyIndex().value(),
                                  presentFamIdx.value()};
  const VkSwapchainCreateInfoKHR swapchainInfo{
      .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
      .surface = surface,
      .minImageCount = imgCount,
      .imageFormat = imageFormat,
      .imageColorSpace = imageColorSpace,
      .imageExtent = extent,
      .imageArrayLayers = 1,
      .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      .imageSharingMode = presentationQueueIsShared ? VK_SHARING_MODE_EXCLUSIVE
                                                    : VK_SHARING_MODE_CONCURRENT,
      .queueFamilyIndexCount = presentationQueueIsShared ? 0u : 2u,
      .pQueueFamilyIndices = presentationQueueIsShared ? nullptr : famIdxs.data(),
      .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
      .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
      .presentMode = presentMode,
      .clipped = VK_TRUE,
      .oldSwapchain = VK_NULL_HANDLE,
  };

  VK_CHECK(vkCreateSwapchainKHR(_device, &swapchainInfo, nullptr, &_swapchain));
  context.setVkObjectName(_swapchain, VK_OBJECT_TYPE_SWAPCHAIN_KHR, "Swapchain: " + name);

  createTextures(context, imageFormat, extent);

  createSemaphores(context);

  const VkFenceCreateInfo fenceInfo{
      .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
      .flags = VK_FENCE_CREATE_SIGNALED_BIT,
  };

  VK_CHECK(vkCreateFence(_device, &fenceInfo, nullptr, &_fence));
}

Swapchain::~Swapchain() {
  VK_CHECK(vkWaitForFences(_device, 1, &_acquireFence, VK_TRUE, UINT64_MAX));
  vkDestroyFence(_device, _acquireFence, nullptr);
  vkDestroySemaphore(_device, _imgRendered, nullptr);
  vkDestroySemaphore(_device, _imgAvailable, nullptr);
  vkDestroySwapchainKHR(_device, _swapchain, nullptr);
}

}  // namespace whzcore