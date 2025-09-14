#pragma once

#include <string>
#include <vector>

namespace whzcore {

class VkContext final {
  VkContext(const VkContext&) = delete;
  VkContext& operator=(const VkContext&) = delete;
  VkContext(VkContext&&) noexcept = default;
  VkContext& operator=(VkContext&&) noexcept = default;

  explicit VkContext(void* window, const std::vector<std::string>& requestedLayers,
                     const std::vector<std::string>& requestedInstanceExts,
                     const std::vector<std::string>& requestedDeviceExts,
                     VkQueueFlags requestedQueueTypes, const std::string& name);
};
}  // namespace whzcore