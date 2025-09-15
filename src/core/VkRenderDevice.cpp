#include "VkRenderDevice.h"

#include <algorithm>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace whzcore {

VkRenderDevice::VkRenderDevice(VkPhysicalDevice device, VkSurfaceKHR surface,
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

void VkRenderDevice::enumerateSurfaceFormats(VkSurfaceKHR surface) {
  uint32_t formatCount = 0;
  vkGetPhysicalDeviceSurfaceFormatsKHR(_physicalDevice, surface, &formatCount, nullptr);
  _surfaceFormats.resize(formatCount);
  vkGetPhysicalDeviceSurfaceFormatsKHR(_physicalDevice, surface, &formatCount,
                                       _surfaceFormats.data());
}

void VkRenderDevice::enumerateSurfaceCapabilities(VkSurfaceKHR surface) {
  vkGetPhysicalDeviceSurfaceCapabilitiesKHR(_physicalDevice, surface,
                                            &_surfaceCapabilities);
}

void VkRenderDevice::enumerateSurfacePresentModes(VkSurfaceKHR surface) {
  uint32_t presentModeCount = 0;
  vkGetPhysicalDeviceSurfacePresentModesKHR(_physicalDevice, surface, &presentModeCount,
                                            nullptr);
  _surfacePresentModes.resize(presentModeCount);
  vkGetPhysicalDeviceSurfacePresentModesKHR(_physicalDevice, surface, &presentModeCount,
                                            _surfacePresentModes.data());
}

}  // namespace whzcore