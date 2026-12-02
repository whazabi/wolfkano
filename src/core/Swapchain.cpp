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
    : _dispatch(&context.vk()),
      _device{context.device()},
      _presentQueue{presentQueue},
      _extent{extent} {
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

  VK_CHECK(
      _dispatch->vkCreateSwapchainKHR(_device, &swapchainInfo, nullptr, &_swapchain));
  context.setVkObjectName(_swapchain, VK_OBJECT_TYPE_SWAPCHAIN_KHR, "Swapchain: " + name);

  createTextures(context, imageFormat, extent);

  createSemaphores(context);

  const VkFenceCreateInfo fenceInfo{
      .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
      .flags = VK_FENCE_CREATE_SIGNALED_BIT,
  };

  VK_CHECK(_dispatch->vkCreateFence(_device, &fenceInfo, nullptr, &_acquireFence));

  // Create present fences for frame synchronization
  _presentFences.resize(imgCount);
  for (size_t i = 0; i < imgCount; ++i) {
    VK_CHECK(_dispatch->vkCreateFence(_device, &fenceInfo, nullptr, &_presentFences[i]));
    context.setVkObjectName(_presentFences[i], VK_OBJECT_TYPE_FENCE,
                            "Swapchain Present Fence " + std::to_string(i));
  }
}

Swapchain::~Swapchain() {
  VK_CHECK(_dispatch->vkWaitForFences(_device, 1, &_acquireFence, VK_TRUE, UINT64_MAX));
  _dispatch->vkDestroyFence(_device, _acquireFence, nullptr);

  // Destroy present fences
  for (auto fence : _presentFences) {
    _dispatch->vkDestroyFence(_device, fence, nullptr);
  }

  // Destroy semaphores
  for (auto semaphore : _imgRenderedSemaphores) {
    _dispatch->vkDestroySemaphore(_device, semaphore, nullptr);
  }
  for (auto semaphore : _imgAvailableSemaphores) {
    _dispatch->vkDestroySemaphore(_device, semaphore, nullptr);
  }
  _dispatch->vkDestroySwapchainKHR(_device, _swapchain, nullptr);
}

std::shared_ptr<Texture> Swapchain::acquireImage() {
  VK_CHECK(_dispatch->vkWaitForFences(_device, 1, &_acquireFence, VK_TRUE, UINT64_MAX));
  VK_CHECK(_dispatch->vkResetFences(_device, 1, &_acquireFence));

  // Wait for the present fence of the frame we're about to reuse
  const uint32_t frameIndex = _currentFrame % _presentFences.size();
  VK_CHECK(_dispatch->vkWaitForFences(_device, 1, &_presentFences[frameIndex], VK_TRUE,
                                      UINT64_MAX));
  VK_CHECK(_dispatch->vkResetFences(_device, 1, &_presentFences[frameIndex]));

  // Now it's safe to use the semaphore for this frame
  VK_CHECK(_dispatch->vkAcquireNextImageKHR(_device, _swapchain, UINT64_MAX,
                                            _imgAvailableSemaphores[frameIndex],
                                            _acquireFence, &_imgIdx));
  return _images[_imgIdx];
}

VkSubmitInfo Swapchain::createSubmitInfo(const VkCommandBuffer* buffer,
                                         const VkPipelineStageFlags* submitStageMask,
                                         bool waitForImgAvailable,
                                         bool signalImgPresented) const {
  // Use current frame index for consistent semaphore selection
  const uint32_t frameIndex = _currentFrame % _imgAvailableSemaphores.size();

  const VkSubmitInfo submitInfo{
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
      .waitSemaphoreCount = waitForImgAvailable ? 1u : 0,
      .pWaitSemaphores =
          waitForImgAvailable ? &_imgAvailableSemaphores[frameIndex] : VK_NULL_HANDLE,
      .pWaitDstStageMask = submitStageMask,
      .commandBufferCount = 1,
      .pCommandBuffers = buffer,
      .signalSemaphoreCount = signalImgPresented ? 1u : 0,
      .pSignalSemaphores =
          signalImgPresented ? &_imgRenderedSemaphores[frameIndex] : VK_NULL_HANDLE,
  };

  return submitInfo;
}

void Swapchain::present() const { present(_currentFrame % _presentFences.size()); }

void Swapchain::present(uint32_t frameIndex) const {
  // Setup fence info for present - fence will be signaled when present completes
  VkSwapchainPresentFenceInfoKHR fenceInfo{
      .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR,
      .pNext = nullptr,
      .swapchainCount = 1,
      .pFences = &_presentFences[frameIndex]};

  const VkPresentInfoKHR presentInfo{
      .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
      .pNext = &fenceInfo,  // Chain the fence info
      .waitSemaphoreCount = 1,
      .pWaitSemaphores = &_imgRenderedSemaphores[frameIndex],
      .swapchainCount = 1,
      .pSwapchains = &_swapchain,
      .pImageIndices = &_imgIdx,
  };

  VK_CHECK(_dispatch->vkQueuePresentKHR(_presentQueue, &presentInfo));

  // Move to next frame
  _currentFrame++;
}

void Swapchain::createTextures(const Context& context, VkFormat imageFormat,
                               const VkExtent2D& extent) {
  uint32_t imgCount = 0;
  VK_CHECK(_dispatch->vkGetSwapchainImagesKHR(_device, _swapchain, &imgCount, nullptr));
  std::vector<VkImage> imgs(imgCount);
  VK_CHECK(
      _dispatch->vkGetSwapchainImagesKHR(_device, _swapchain, &imgCount, imgs.data()));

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

  const uint32_t imageCount = static_cast<uint32_t>(_images.size());
  _imgAvailableSemaphores.resize(imageCount);
  _imgRenderedSemaphores.resize(imageCount);

  for (uint32_t i = 0; i < imageCount; ++i) {
    VK_CHECK(_dispatch->vkCreateSemaphore(_device, &semaphoreInfo, nullptr,
                                          &_imgAvailableSemaphores[i]));
    ctx.setVkObjectName(_imgAvailableSemaphores[i], VK_OBJECT_TYPE_SEMAPHORE,
                        "Swapchain: Image Available semaphore " + std::to_string(i));
    VK_CHECK(_dispatch->vkCreateSemaphore(_device, &semaphoreInfo, nullptr,
                                          &_imgRenderedSemaphores[i]));
    ctx.setVkObjectName(_imgRenderedSemaphores[i], VK_OBJECT_TYPE_SEMAPHORE,
                        "Swapchain: Image Rendered semaphore " + std::to_string(i));
  }
}
}  // namespace whzcore
