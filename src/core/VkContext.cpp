#define VOLK_IMPLEMENTATION
#include "VkContext.h"

#ifdef VK_USE_PLATFORM_XLIB_KHR
#include <X11/Xlib.h>
#endif

#include <algorithm>
#include <functional>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "Utils.h"

constexpr bool DEBUG_SHADER_PRINTF_CALLBACK = false;

namespace whzcore {

VkContext::VkContext(void* window, const std::vector<std::string>& requestedLayers,
                     const std::vector<std::string>& requestedInstanceExts,
                     const std::vector<std::string>& requestedDeviceExts,
                     VkQueueFlags requestedQueueTypes, const std::string& name) {
  VK_CHECK(volkInitialize());

  _enabledLayers = utils::filterExtensions(enumerateInstanceLayers(), requestedLayers);
  _enabledInstanceExtensions =
      utils::filterExtensions(enumerateInstanceExtensions(), requestedInstanceExts);

  // Transform lists of extensions from std::string to const char*
  std::vector<const char*> instanceLayers(_enabledLayers.size());
  std::transform(_enabledLayers.begin(), _enabledLayers.end(), instanceLayers.begin(),
                 std::mem_fn(&std::string::c_str));

  std::vector<const char*> instanceExtensions(_enabledInstanceExtensions.size());
  std::transform(_enabledInstanceExtensions.begin(), _enabledInstanceExtensions.end(),
                 instanceExtensions.begin(), std::mem_fn(&std::string::c_str));

  // Create the instance
  std::vector<VkValidationFeatureEnableEXT> validationFeaturesEnabled;
#if defined(VK_EXT_layer_settings)
  if constexpr (!DEBUG_SHADER_PRINTF_CALLBACK) {
    validationFeaturesEnabled.push_back(VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT);
  } else {
    validationFeaturesEnabled.push_back(VK_VALIDATION_FEATURE_ENABLE_DEBUG_PRINTF_EXT);
  }

  const std::string layer_name = "VK_LAYER_KHRONOS_validation";
  const std::array<const char*, 1> setting_debug_action = {"VK_DEBUG_ACTION_BREAK"};
  const std::array<const char*, 1> setting_gpu_based_action = {"GPU_BASED_DEBUG_PRINTF"};
  const std::array<VkBool32, 1> setting_printf_to_stdout = {VK_TRUE};
  const std::array<VkBool32, 1> setting_printf_verbose = {VK_TRUE};
  const std::array<VkLayerSettingEXT, 4> layer_settings = {
      VkLayerSettingEXT{
          .pLayerName = layer_name.c_str(),
          .pSettingName = "debug_action",
          .type = VK_LAYER_SETTING_TYPE_STRING_EXT,
          .valueCount = 1,
          .pValues = setting_debug_action.data(),
      },
      VkLayerSettingEXT{
          .pLayerName = layer_name.c_str(),
          .pSettingName = "validate_gpu_based",
          .type = VK_LAYER_SETTING_TYPE_STRING_EXT,
          .valueCount = 1,
          .pValues = setting_gpu_based_action.data(),
      },
      VkLayerSettingEXT{
          .pLayerName = layer_name.c_str(),
          .pSettingName = "printf_to_stdout",
          .type = VK_LAYER_SETTING_TYPE_BOOL32_EXT,
          .valueCount = 1,
          .pValues = setting_printf_to_stdout.data(),
      },
      VkLayerSettingEXT{
          .pLayerName = layer_name.c_str(),
          .pSettingName = "printf_verbose",
          .type = VK_LAYER_SETTING_TYPE_BOOL32_EXT,
          .valueCount = 1,
          .pValues = setting_printf_verbose.data(),
      },
  };

  const VkLayerSettingsCreateInfoEXT layer_settings_create_info = {
      .sType = VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT,
      .pNext = nullptr,
      .settingCount = static_cast<uint32_t>(layer_settings.size()),
      .pSettings = layer_settings.data(),
  };
#endif

  const VkValidationFeaturesEXT features = {
      .sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT,
#if defined(VK_EXT_layer_settings)
      .pNext = DEBUG_SHADER_PRINTF_CALLBACK ? &layer_settings_create_info : nullptr,
#endif
      .enabledValidationFeatureCount =
          static_cast<uint32_t>(validationFeaturesEnabled.size()),
      .pEnabledValidationFeatures = validationFeaturesEnabled.data(),
  };

  const VkInstanceCreateInfo instanceInfo = {
      .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
      .pNext = &features,
      .pApplicationInfo = &_applicationInfo,
      .enabledLayerCount = static_cast<uint32_t>(instanceLayers.size()),
      .ppEnabledLayerNames = instanceLayers.data(),
      .enabledExtensionCount = static_cast<uint32_t>(instanceExtensions.size()),
      .ppEnabledExtensionNames = instanceExtensions.data(),
  };
  VK_CHECK(vkCreateInstance(&instanceInfo, nullptr, &_instance));

  // Initialize volk
  volkLoadInstance(_instance);

// Surface
#if defined(VK_USE_PLATFORM_WIN32_KHR) && defined(VK_KHR_win32_surface)
  if (_enabledInstanceExtensions.contains(VK_KHR_WIN32_SURFACE_EXTENSION_NAME)) {
    if (window != nullptr) {
      const VkWin32SurfaceCreateInfoKHR surfaceCreateInfo = {
          .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
          .hinstance = GetModuleHandle(nullptr),
          .hwnd = reinterpret_cast<HWND>(window),
      };
      VK_CHECK(
          vkCreateWin32SurfaceKHR(_instance, &surfaceCreateInfo, nullptr, &_surface));
    }
  }
#elif defined(VK_USE_PLATFORM_XLIB_KHR) && defined(VK_KHR_xlib_surface)
  if (_enabledInstanceExtensions.contains(VK_KHR_XLIB_SURFACE_EXTENSION_NAME)) {
    if (window != nullptr) {
      const VkXlibSurfaceCreateInfoKHR surfaceCreateInfo = {
          .sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR,
          .dpy = XOpenDisplay(nullptr),
          .window = reinterpret_cast<Window>(window),
      };
      VK_CHECK(vkCreateXlibSurfaceKHR(_instance, &surfaceCreateInfo, nullptr, &_surface));
    }
  }
#endif

  // Find physical devices
  _device = chooseRenderDevice(enumerateRenderDevices(requestedDeviceExts),
                               requestedDeviceExts);
}

std::vector<std::string> VkContext::enumerateInstanceLayers(bool print) {
  uint32_t layerCount{0};
  VK_CHECK(vkEnumerateInstanceLayerProperties(&layerCount, nullptr));
  std::vector<VkLayerProperties> layers(layerCount);
  VK_CHECK(vkEnumerateInstanceLayerProperties(&layerCount, layers.data()));

  std::vector<std::string> layerNames;
  std::transform(
      layers.begin(), layers.end(), std::back_inserter(layerNames),
      [](const VkLayerProperties& props) { return std::string(props.layerName); });

  if (print) {
    std::cerr << "Found " << layerCount << " available layers:" << std::endl;
    for (const auto& layerName : layerNames) {
      std::cerr << "\t " << layerName << std::endl;
    }
  }

  return layerNames;
}

std::vector<std::string> VkContext::enumerateInstanceExtensions(bool print) {
  uint32_t extensionCount{0};
  vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr);
  std::vector<VkExtensionProperties> extensions(extensionCount);
  vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, extensions.data());

  std::vector<std::string> extensionNames;
  std::transform(extensions.begin(), extensions.end(), std::back_inserter(extensionNames),
                 [](const VkExtensionProperties& props) { return props.extensionName; });

  if (print) {
    std::cerr << "Found " << extensionCount << " available extensions:" << std::endl;
    for (const auto& extensionName : extensionNames) {
      std::cerr << "\t " << extensionName << std::endl;
    }
  }

  return extensionNames;
}

std::vector<VkRenderDevice> VkContext::enumerateRenderDevices(
    const std::vector<std::string>& requestedExts, bool print) const {
  uint32_t deviceCount{0};
  VK_CHECK(vkEnumeratePhysicalDevices(_instance, &deviceCount, nullptr));
  ASSERT(deviceCount > 0, "No physical devices found");
  std::vector<VkPhysicalDevice> devices(deviceCount);
  VK_CHECK(vkEnumeratePhysicalDevices(_instance, &deviceCount, devices.data()));

  if (print) {
    std::cerr << "Found " << deviceCount << " physical devices:" << std::endl;
  }
  std::vector<VkRenderDevice> physicalDevices;
  for (const auto& device : devices) {
    physicalDevices.emplace_back(VkRenderDevice(device, _surface, requestedExts, print));
  }
  return physicalDevices;
}

VkRenderDevice VkContext::chooseRenderDevice(
    std::vector<VkRenderDevice>&& devices,
    const std::vector<std::string>& deviceExts) const {
  (void)deviceExts;
  ASSERT(!devices.empty(), "No devices available");

  for (const auto& device : devices) {
    std::string deviceName(device.properties().properties.deviceName);
    const auto result = deviceName.find("NVIDIA");
    if (result != std::string::npos) {
      return device;
    }
  }

  return devices[0];
}

}  // namespace whzcore