#include "PhysicalDevice.h"

#include <algorithm>
#include <iostream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace whzcore {

PhysicalDevice::PhysicalDevice(VkPhysicalDevice device, VkSurfaceKHR surface,
                               const std::vector<std::string>& requestedExts, bool print)
    : _physicalDevice{device} {
  // Features
  vkGetPhysicalDeviceFeatures2(_physicalDevice, &_features);

  // Properties
  vkGetPhysicalDeviceProperties2(_physicalDevice, &_properties);

  // Get mem properties
  vkGetPhysicalDeviceMemoryProperties2(_physicalDevice, &_memProperties);

  // Enumerate queues
  {
    uint32_t queueFamCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(_physicalDevice, &queueFamCount, nullptr);
    _queueFamProperties.resize(queueFamCount);
    vkGetPhysicalDeviceQueueFamilyProperties(_physicalDevice, &queueFamCount,
                                             _queueFamProperties.data());
  }

  // Enumerate extensions
  {
    uint32_t extCount = 0;
    VK_CHECK(vkEnumerateDeviceExtensionProperties(_physicalDevice, nullptr, &extCount,
                                                  nullptr));
    std::vector<VkExtensionProperties> extProperties(extCount);
    VK_CHECK(vkEnumerateDeviceExtensionProperties(_physicalDevice, nullptr, &extCount,
                                                  extProperties.data()));

    std::transform(extProperties.begin(), extProperties.end(),
                   std::back_inserter(_extensions),
                   [](const VkExtensionProperties& props) {
                     return std::string(props.extensionName);
                   });

    _enabledExtensions = utils::filterExtensions(_extensions, requestedExts);
  }

  if (surface != VK_NULL_HANDLE) {
    enumerateSurfaceFormats(surface);
    enumerateSurfaceCapabilities(surface);
    enumerateSurfacePresentModes(surface);
  }

  // Print device extensions for debugging
  if (print) {
    std::cerr << _properties.properties.deviceName << " "
              << _properties.properties.vendorID << " ("
              << _properties.properties.deviceID << ") - ";
    const auto apiVersion = _properties.properties.apiVersion;
    std::cerr << "Vulkan " << VK_API_VERSION_MAJOR(apiVersion) << "."
              << VK_API_VERSION_MINOR(apiVersion) << "."
              << VK_API_VERSION_PATCH(apiVersion) << "."
              << VK_API_VERSION_VARIANT(apiVersion) << ")" << std::endl;

    std::cerr << "Extensions: " << std::endl;
    for (const auto& extension : _extensions) {
      std::cerr << " -\t" << extension << std::endl;
    }

    std::cerr << "Surface Formats: " << std::endl;
    for (const auto& format : _surfaceFormats) {
      std::cerr << " -\t" << format.format << " : " << format.colorSpace << std::endl;
    }

    std::cerr << "Presentation Modes: " << std::endl;
    for (const auto& mode : _surfacePresentModes) {
      std::cerr << " -\t" << mode << std::endl;
    }
  }
}

VkPhysicalDevice PhysicalDevice::vkPhysicalDevice() const { return _physicalDevice; }

void PhysicalDevice::reserveQueues(VkQueueFlags requestedQueueTypes,
                                   VkSurfaceKHR surface) {
  ASSERT(requestedQueueTypes > 0, "Requested queue types must be greater than 0");

  for (uint32_t queueFamIdx = 0;
       queueFamIdx < _queueFamProperties.size() && requestedQueueTypes != 0;
       ++queueFamIdx) {
    if (!_presentFamIdx.has_value() && surface != VK_NULL_HANDLE) {
      VkBool32 supportsPresent(VK_FALSE);
      vkGetPhysicalDeviceSurfaceSupportKHR(_physicalDevice, queueFamIdx, surface,
                                           &supportsPresent);
      if (supportsPresent) {
        _presentFamIdx = queueFamIdx;
        _presentQueueCount = _queueFamProperties[queueFamIdx].queueCount;
      }
    }
    if (!_gfxFamIdx.has_value() &&
        (requestedQueueTypes & _queueFamProperties[queueFamIdx].queueFlags) &
            VK_QUEUE_GRAPHICS_BIT) {
      _gfxFamIdx = queueFamIdx;
      _gfxQueueCount = _queueFamProperties[queueFamIdx].queueCount;
      requestedQueueTypes &= ~VK_QUEUE_GRAPHICS_BIT;
      continue;
    }
    if (!_computeFamIdx.has_value() &&
        (requestedQueueTypes & _queueFamProperties[queueFamIdx].queueFlags) &
            VK_QUEUE_COMPUTE_BIT) {
      _computeFamIdx = queueFamIdx;
      _computeQueueCount = _queueFamProperties[queueFamIdx].queueCount;
      requestedQueueTypes &= ~VK_QUEUE_COMPUTE_BIT;
      continue;
    }
    if (!_transferFamIdx.has_value() &&
        (requestedQueueTypes & _queueFamProperties[queueFamIdx].queueFlags) &
            VK_QUEUE_TRANSFER_BIT) {
      _transferFamIdx = queueFamIdx;
      _transferQueueCount = _queueFamProperties[queueFamIdx].queueCount;
      requestedQueueTypes &= ~VK_QUEUE_TRANSFER_BIT;
      continue;
    }
    if (!_sparseFamIdx.has_value() &&
        (requestedQueueTypes & _queueFamProperties[queueFamIdx].queueFlags) &
            VK_QUEUE_SPARSE_BINDING_BIT) {
      _sparseFamIdx = queueFamIdx;
      _sparseQueueCount = _queueFamProperties[queueFamIdx].queueCount;
      requestedQueueTypes &= ~VK_QUEUE_SPARSE_BINDING_BIT;
      continue;
    }
  }

  ASSERT(_gfxFamIdx.has_value() || _computeFamIdx.has_value() ||
             _transferFamIdx.has_value() || _sparseFamIdx.has_value(),
         "At least one queue family must be reserved");
  ASSERT(surface == VK_NULL_HANDLE || _presentFamIdx.has_value(),
         "No queues with presentation support");
}

std::vector<std::pair<uint32_t, uint32_t>> PhysicalDevice::queueFamilyIdxAndCount()
    const {
  std::set<std::pair<uint32_t, uint32_t>> familyIdxs;
  if (_gfxFamIdx.has_value()) {
    familyIdxs.insert({_gfxFamIdx.value(), graphicsFamilyCount()});
  }
  if (_computeFamIdx.has_value()) {
    familyIdxs.insert({_computeFamIdx.value(), computeFamilyCount()});
  }
  if (_transferFamIdx.has_value()) {
    familyIdxs.insert({_transferFamIdx.value(), transferFamilyCount()});
  }
  if (_sparseFamIdx.has_value()) {
    familyIdxs.insert({_sparseFamIdx.value(), sparseFamilyCount()});
  }
  if (_presentFamIdx.has_value()) {
    familyIdxs.insert({_presentFamIdx.value(), presentFamilyCount()});
  }
  return std::vector<std::pair<uint32_t, uint32_t>>(familyIdxs.begin(), familyIdxs.end());
}

void PhysicalDevice::enumerateSurfaceFormats(VkSurfaceKHR surface) {
  uint32_t formatCount = 0;
  vkGetPhysicalDeviceSurfaceFormatsKHR(_physicalDevice, surface, &formatCount, nullptr);
  _surfaceFormats.resize(formatCount);
  vkGetPhysicalDeviceSurfaceFormatsKHR(_physicalDevice, surface, &formatCount,
                                       _surfaceFormats.data());
}

void PhysicalDevice::enumerateSurfaceCapabilities(VkSurfaceKHR surface) {
  vkGetPhysicalDeviceSurfaceCapabilitiesKHR(_physicalDevice, surface,
                                            &_surfaceCapabilities);
}

void PhysicalDevice::enumerateSurfacePresentModes(VkSurfaceKHR surface) {
  uint32_t presentModeCount = 0;
  vkGetPhysicalDeviceSurfacePresentModesKHR(_physicalDevice, surface, &presentModeCount,
                                            nullptr);
  _surfacePresentModes.resize(presentModeCount);
  vkGetPhysicalDeviceSurfacePresentModesKHR(_physicalDevice, surface, &presentModeCount,
                                            _surfacePresentModes.data());
}

}  // namespace whzcore