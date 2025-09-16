#pragma once

#include "Context.h"
#include "PhysicalDevice.h"
#include "Utils.h"

namespace whzcore {

class Swapchain {
 public:
  explicit Swapchain() = default;
  explicit Swapchain(const Context& context, const PhysicalDevice& physicalDevice,
                     VkSurfaceKHR surface, VkQueue presentQueue, VkFormat imageFormat,
                     VkColorspaceKHR imageColorSpace, VkPresentModeKHR presentMode,
                     VkExtent2D extent, const std::string& name = "");

  ~Swapchain();

  uint32_t imageCount() const { return static_cast<uint32_t>(_images.size()); }

  size_t currentImageIdx() const { return _imgIdx; }

 private:
};
}  // namespace whzcore