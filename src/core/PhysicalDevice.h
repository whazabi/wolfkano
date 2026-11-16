#pragma once

#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "Utils.h"

namespace whzcore {

class PhysicalDevice final {
 public:
  explicit PhysicalDevice() {};
  explicit PhysicalDevice(VkPhysicalDevice device, VkSurfaceKHR surface,
                          const std::vector<std::string>& requestedExts,
                          bool print = false);

  PhysicalDevice(VkPhysicalDevice device, uint32_t graphicsFamily,
                 const VolkInstanceTable& dispatch)
      : _physicalDevice(device),
        _gfxFamIdx(graphicsFamily),
        _computeFamIdx(graphicsFamily),
        _transferFamIdx(graphicsFamily),
        _gfxQueueCount(1),
        _computeQueueCount(1),
        _transferQueueCount(1) {
    dispatch.vkGetPhysicalDeviceProperties2(device, &_properties);
    dispatch.vkGetPhysicalDeviceMemoryProperties2(device, &_memProperties);
  }
  [[nodiscard]] VkPhysicalDevice vkPhysicalDevice() const;

  const VkSurfaceCapabilitiesKHR& surfaceCapabilities() const {
    return _surfaceCapabilities;
  }

  const VkPhysicalDeviceFeatures2& features() const { return _features; }

  const VkPhysicalDeviceProperties2& properties() const { return _properties; }

  const VkPhysicalDeviceFragmentDensityMapPropertiesEXT& fragmentDensityMapProperties()
      const {
    return _fragmentDensityMapProperties;
  }

  const std::unordered_set<std::string>& enabledExtensions() const {
    return _enabledExtensions;
  }

  void reserveQueues(VkQueueFlags requestedQueueTypes, VkSurfaceKHR surface);

  [[nodiscard]] std::vector<std::pair<uint32_t, uint32_t>> queueFamilyIdxAndCount() const;

  [[nodiscard]] std::optional<uint32_t> graphicsFamilyIndex() const {
    return _gfxFamIdx;
  };
  [[nodiscard]] std::optional<uint32_t> computeFamilyIndex() const {
    return _computeFamIdx;
  };
  [[nodiscard]] std::optional<uint32_t> transferFamilyIndex() const {
    return _transferFamIdx;
  };
  [[nodiscard]] std::optional<uint32_t> sparseFamilyIndex() const {
    return _sparseFamIdx;
  };
  [[nodiscard]] std::optional<uint32_t> presentationFamilyIndex() const {
    return _presentFamIdx;
  };

  [[nodiscard]] uint32_t graphicsFamilyCount() const { return _gfxQueueCount; }
  [[nodiscard]] uint32_t computeFamilyCount() const { return _computeQueueCount; }
  [[nodiscard]] uint32_t transferFamilyCount() const { return _transferQueueCount; }
  [[nodiscard]] uint32_t sparseFamilyCount() const { return _sparseQueueCount; }
  [[nodiscard]] uint32_t presentFamilyCount() const { return _presentQueueCount; }

  bool isMultiviewSupported() const { return _multiviewFeature.multiview; }
  bool isFragmentDensityMapSupported() const {
    return _fragmentDensityMapFeature.fragmentDensityMap == VK_TRUE;
  }

  bool isFragmentDensityMapOffsetSupported() const {
    return _fragmentDensityMapOffsetFeature.fragmentDensityMapOffset == VK_TRUE;
  }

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

  std::optional<uint32_t> _gfxFamIdx;
  uint32_t _gfxQueueCount = 0;
  std::optional<uint32_t> _computeFamIdx;
  uint32_t _computeQueueCount = 0;
  std::optional<uint32_t> _transferFamIdx;
  uint32_t _transferQueueCount = 0;
  std::optional<uint32_t> _sparseFamIdx;
  uint32_t _sparseQueueCount = 0;
  std::optional<uint32_t> _presentFamIdx;
  uint32_t _presentQueueCount = 0;

  VkPhysicalDeviceProperties2 _properties = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
  };

  VkPhysicalDeviceFragmentDensityMapOffsetPropertiesQCOM
      _fragmentDensityMapOffsetProperties{
          .sType =
              VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_OFFSET_PROPERTIES_QCOM,
          .pNext = nullptr,
      };

  VkPhysicalDeviceFragmentDensityMapPropertiesEXT _fragmentDensityMapProperties{
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_PROPERTIES_EXT,
      .pNext = &_fragmentDensityMapOffsetProperties,
  };

  VkPhysicalDeviceFragmentDensityMapOffsetFeaturesQCOM _fragmentDensityMapOffsetFeature =
      {
          .sType =
              VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_OFFSET_FEATURES_QCOM,
          .pNext = nullptr,
  };

  VkPhysicalDeviceFragmentDensityMapFeaturesEXT _fragmentDensityMapFeature = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_FEATURES_EXT,
      .pNext = &_fragmentDensityMapOffsetFeature,
  };
  VkPhysicalDeviceMultiviewFeatures _multiviewFeature = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES,
      .pNext = &_fragmentDensityMapFeature,
  };
  VkPhysicalDeviceAccelerationStructureFeaturesKHR _accelStructFeature = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
      .pNext = &_multiviewFeature,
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