#pragma once

#include <memory>
#include <vector>

#include "Utils.h"

namespace whzcore {

class Context;
class FrameBuffer;
class PhysicalDevice;
class Texture;

class Swapchain {
 public:
  explicit Swapchain() = default;
  explicit Swapchain(const Context& context, const PhysicalDevice& physicalDevice,
                     VkSurfaceKHR surface, VkQueue presentQueue, VkFormat imageFormat,
                     VkColorSpaceKHR imageColorSpace, VkPresentModeKHR presentMode,
                     VkExtent2D extent, const std::string& name = "");

  ~Swapchain();

  uint32_t imageCount() const { return static_cast<uint32_t>(_images.size()); }

  size_t currentImageIdx() const { return _imgIdx; }

  std::shared_ptr<Texture> acquireImage();

  VkFormat imageFormat() const { return _imgFormat; }

  VkExtent2D extent() const { return _extent; }

  void present() const;
  void present(uint32_t frameIndex) const;

  VkSubmitInfo createSubmitInfo(const VkCommandBuffer* buffer,
                                const VkPipelineStageFlags* submitStageMask,
                                bool waitForImgAvailable = true,
                                bool signalImgPresented = true) const;

  std::shared_ptr<Texture> texture(uint32_t idx) const {
    ASSERT(idx < _images.size(), "Index is out of bounds");
    return _images[idx];
  }

 private:
  void createTextures(const Context& context, VkFormat imageFormat,
                      const VkExtent2D& extent);
  void createSemaphores(const Context& context);

  const VolkDeviceTable* _dispatch = nullptr;
  VkDevice _device = VK_NULL_HANDLE;
  VkSwapchainKHR _swapchain = VK_NULL_HANDLE;
  VkQueue _presentQueue = VK_NULL_HANDLE;
  std::vector<std::shared_ptr<Texture>> _images;
  std::vector<VkSemaphore> _imgAvailableSemaphores;
  std::vector<VkSemaphore> _imgRenderedSemaphores;
  std::vector<VkFence> _presentFences;
  uint32_t _imgIdx = 0;
  mutable uint32_t _currentFrame = 0;
  VkExtent2D _extent;
  VkFormat _imgFormat;
  VkFence _acquireFence = VK_NULL_HANDLE;
};
}  // namespace whzcore
