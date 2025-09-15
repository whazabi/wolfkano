#pragma once

#include <string>
#include <unordered_set>
#include <vector>

#include "Utils.h"
#include "VkRenderDevice.h"

namespace whzcore {

class VkContext final {
 public:
  VkContext(const VkContext&) = delete;
  VkContext& operator=(const VkContext&) = delete;
  VkContext(VkContext&&) noexcept = default;
  VkContext& operator=(VkContext&&) noexcept = default;

  explicit VkContext(void* window, const std::vector<std::string>& requestedLayers,
                     const std::vector<std::string>& requestedInstanceExts,
                     const std::vector<std::string>& requestedDeviceExts,
                     VkQueueFlags requestedQueueTypes, const std::string& name);

 private:
  [[nodiscard]] static std::vector<std::string> enumerateInstanceLayers(
      bool print = false);

  [[nodiscard]] std::vector<std::string> enumerateInstanceExtensions(bool print = false);

  [[nodiscard]] std::vector<VkRenderDevice> enumerateRenderDevices(
      const std::vector<std::string>& requestedExts, bool print = false) const;

  [[nodiscard]] VkRenderDevice chooseRenderDevice(
      std::vector<VkRenderDevice>&& devices,
      const std::vector<std::string>& requestedExts) const;

  const VkApplicationInfo _applicationInfo = {
      .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
      .pApplicationName = "Whazabi Engine",
      .applicationVersion = VK_MAKE_VERSION(0, 0, 1),
      .apiVersion = VK_API_VERSION_1_4,
  };
  VkInstance _instance = VK_NULL_HANDLE;
  VkRenderDevice _device;
  VkSurfaceKHR _surface = VK_NULL_HANDLE;
  std::unordered_set<std::string> _enabledLayers;
  std::unordered_set<std::string> _enabledInstanceExtensions;
};
}  // namespace whzcore