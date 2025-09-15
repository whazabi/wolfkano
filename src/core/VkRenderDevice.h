#pragma once

#include <string>
#include <unordered_set>
#include <vector>

#include "Utils.h"

namespace whzcore {

class VkRenderDevice final {
 public:
  explicit VkRenderDevice() {};
  explicit VkRenderDevice(VkPhysicalDevice device, VkSurfaceKHR surface,
                          const std::vector<std::string>& requestedExts,
                          bool print = false);

  const VkPhysicalDeviceProperties2& properties() const { return _properties; }

 private:
  void enumerateSurfaceFormats(VkSurfaceKHR surface);
  void enumerateSurfaceCapabilities(VkSurfaceKHR surface);
  void enumerateSurfacePresentModes(VkSurfaceKHR surface);

  VkPhysicalDevice _physicalDevice = VK_NULL_HANDLE;
  std::vector<std::string> _extensions;
  std::unordered_set<std::string> _enabledExtensions;
  std::vector<VkQueueFamilyProperties> _queueFamProperties;

  std::vector<VkSurfaceFormatKHR> _surfaceFormats;
  VkSurfaceCapabilitiesKHR _surfaceCapabilities;
  std::vector<VkPresentModeKHR> _surfacePresentModes;

  VkPhysicalDeviceProperties2 _properties = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
  };
  VkPhysicalDeviceAccelerationStructureFeaturesKHR _accelStructFeature = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
      .pNext = nullptr,
  };
  VkPhysicalDeviceDescriptorIndexingFeatures _descIdxFeature = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES,
      .pNext = (void*)&_accelStructFeature,
  };
  VkPhysicalDeviceBufferDeviceAddressFeatures _bufferDeviceAddressFeatures = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
      .pNext = (void*)&_descIdxFeature,
  };
  VkPhysicalDeviceVulkan12Features _features12 = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
      .pNext = (void*)&_bufferDeviceAddressFeatures,
  };
  VkPhysicalDeviceFeatures2 _features = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
      .pNext = (void*)&_features12,
  };
  VkPhysicalDeviceMemoryProperties2 _memProperties = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2,
  };
};

}  // namespace whzcore