#define VOLK_IMPLEMENTATION
#include "VkContext.h"

#include <string>
#include <vector>

#include "Utils.h"

namespace whzcore {
VkContext::VkContext(void* window, const std::vector<std::string>& requestedLayers,
                     const std::vector<std::string>& requestedInstanceExts,
                     const std::vector<std::string>& requestedDeviceExts,
                     VkQueueFlags requestedQueueTypes, const std::string& name) {
  VK_CHECK(volkInitialize());
}
}  // namespace whzcore