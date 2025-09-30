#include "Swapchain.h"

#include <algorithm>
#include <array>
#include <string>

#include "Context.h"
#include "PhysicalDevice.h"
#include "Texture.h"
#include "Utils.h"

namespace whzcore {
Swapchain::Swapchain(const Context& context, const PhysicalDevice& physicalDevice,
                     VkSurfaceKHR surface, VkQueue presentQueue, VkFormat imageFormat,
                     VkColorSpaceKHR imageColorSpace, VkPresentModeKHR presentMode,
                     VkExtent2D extent, const std::string& name)
    : _device{context.device()}, _presentQueue{presentQueue}, _extent{extent} {
  const uint32_t imgCount =
      std::clamp(physicalDevice.surfaceCapabilities().minImageCount + 1,
                 physicalDevice.surfaceCapabilities().minImageCount,
                 physicalDevice.surfaceCapabilities().maxImageCount);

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

  VK_CHECK(vkCreateFence(_device, &fenceInfo, nullptr, &_acquireFence));
}

Swapchain::~Swapchain() {
  VK_CHECK(vkWaitForFences(_device, 1, &_acquireFence, VK_TRUE, UINT64_MAX));
  vkDestroyFence(_device, _acquireFence, nullptr);
  vkDestroySemaphore(_device, _imgRendered, nullptr);
  vkDestroySemaphore(_device, _imgAvailable, nullptr);
  vkDestroySwapchainKHR(_device, _swapchain, nullptr);
}

std::shared_ptr<Texture> Swapchain::acquireImage() {
  VK_CHECK(vkWaitForFences(_device, 1, &_acquireFence, VK_TRUE, UINT64_MAX));
  VK_CHECK(vkResetFences(_device, 1, &_acquireFence));
  VK_CHECK(vkAcquireNextImageKHR(_device, _swapchain, UINT64_MAX, _imgAvailable,
                                 _acquireFence, &_imgIdx));
  return _images[_imgIdx];
}

VkSubmitInfo Swapchain::createSubmitInfo(const VkCommandBuffer* buffer,
                                         const VkPipelineStageFlags* submitStageMask,
                                         bool waitForImgAvailable,
                                         bool signalImgPresented) const {
  const VkSubmitInfo submitInfo{
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
      .waitSemaphoreCount = waitForImgAvailable ? (_imgAvailable ? 1u : 0) : 0,
      .pWaitSemaphores = waitForImgAvailable ? &_imgAvailable : VK_NULL_HANDLE,
      .pWaitDstStageMask = submitStageMask,
      .commandBufferCount = 1,
      .pCommandBuffers = buffer,
      .signalSemaphoreCount = signalImgPresented ? (_imgRendered ? 1u : 0) : 0,
      .pSignalSemaphores = signalImgPresented ? &_imgRendered : VK_NULL_HANDLE,
  };

  return submitInfo;
}

void Swapchain::present() const {
  const VkPresentInfoKHR presentInfo{
      .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
      .waitSemaphoreCount = 1,
      .pWaitSemaphores = &_imgRendered,
      .swapchainCount = 1,
      .pSwapchains = &_swapchain,
      .pImageIndices = &_imgIdx,
  };

  VK_CHECK(vkQueuePresentKHR(_presentQueue, &presentInfo));
}

void Swapchain::createTextures(const Context& context, VkFormat imageFormat,
                               const VkExtent2D& extent) {
  uint32_t imgCount = 0;
  VK_CHECK(vkGetSwapchainImagesKHR(_device, _swapchain, &imgCount, nullptr));
  std::vector<VkImage> imgs(imgCount);
  VK_CHECK(vkGetSwapchainImagesKHR(_device, _swapchain, &imgCount, imgs.data()));

  _images.reserve(imgCount);
  for (size_t idx = 0; idx < imgCount; ++idx) {
    _images.emplace_back(std::make_shared<Texture>(
        context, _device, imgs[idx], imageFormat,
        VkExtent3D{.width = extent.width, .height = extent.height, .depth = 1}, 1, false,
        "Swapchain image " + std::to_string(idx)));
  }
}

void Swapchain::createSemaphores(const Context& ctx) {
  const VkSemaphoreCreateInfo semaphoreInfo{
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
  };

  VK_CHECK(vkCreateSemaphore(_device, &semaphoreInfo, nullptr, &_imgAvailable));
  ctx.setVkObjectName(_imgAvailable, VK_OBJECT_TYPE_SEMAPHORE,
                      "Swapchain: Image Available semaphore");
  VK_CHECK(vkCreateSemaphore(_device, &semaphoreInfo, nullptr, &_imgRendered));
  ctx.setVkObjectName(_imgRendered, VK_OBJECT_TYPE_SEMAPHORE,
                      "Swapchain: Image Rendered semaphore");
}
}  // namespace whzcore