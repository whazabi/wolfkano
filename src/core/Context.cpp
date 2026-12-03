#define VOLK_IMPLEMENTATION
#include "Context.h"

#ifdef VK_USE_PLATFORM_WIN32_KHR
#include <windows.h>
#elif defined(VK_USE_PLATFORM_XLIB_KHR)
#include <X11/Xlib.h>
#elif defined(VK_USE_PLATFORM_WAYLAND_KHR)
#include <wayland-client.h>
#endif

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glm/glm.hpp>
#include <iostream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include "Allocator.h"
#include "CommandQueueManager.h"
#include "FrameBuffer.h"
#include "Pipeline.h"
#include "RenderPass.h"
#include "Sampler.h"
#include "ShaderCompiler.h"
#include "ShaderModule.h"
#include "Texture.h"
#include "Utils.h"

constexpr bool DEBUG_SHADER_PRINTF_CALLBACK = false;

namespace whzcore {
namespace {
std::mutex loaderMutex;

void checkVulkanResult(VkResult result, const char* function) {
  if (result != VK_SUCCESS)
    throw std::runtime_error(std::string(function) + " failed with VkResult " +
                             std::to_string(result));
}
}  // namespace

VkPhysicalDeviceFeatures Context::_physicalDeviceFeatures = {
    .independentBlend = VK_TRUE,
    .multiDrawIndirect = VK_TRUE,
    .drawIndirectFirstInstance = VK_TRUE,
    .vertexPipelineStoresAndAtomics = VK_TRUE,
    .fragmentStoresAndAtomics = VK_TRUE,
    .shaderSampledImageArrayDynamicIndexing = VK_TRUE,
};

VkPhysicalDeviceVulkan11Features Context::_enable11Features = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
    .shaderDrawParameters = VK_TRUE,
};

VkPhysicalDeviceVulkan12Features Context::_enable12Features = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
    .shaderSampledImageArrayNonUniformIndexing = VK_TRUE,
    .runtimeDescriptorArray = VK_TRUE,
};

VkPhysicalDeviceVulkan13Features Context::_enable13Features = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
    .dynamicRendering = VK_TRUE,
};

VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR Context::_swapchainMaintenance1Features =
    {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR,
        .pNext = nullptr,
        .swapchainMaintenance1 = VK_FALSE,
};

VkPhysicalDeviceAccelerationStructureFeaturesKHR Context::_accelStructFeatures = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
};

VkPhysicalDeviceMultiviewFeatures Context::_multiviewFeatures = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES,
};

VkPhysicalDeviceFragmentDensityMapFeaturesEXT Context::_fragmentDensityMapFeatures = {
    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_FEATURES_EXT,
};

VkPhysicalDeviceFragmentDensityMapOffsetFeaturesQCOM
    Context::_fragmentDensityMapOffsetFeatures = {
        .sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_OFFSET_FEATURES_QCOM,
};

bool Context::_enableMultiViewFlag = false;

Context::Context(void* window, const std::vector<std::string>& requestedLayers,
                 const std::vector<std::string>& requestedInstanceExts,
                 const std::vector<std::string>& requestedDeviceExts,
                 VkQueueFlags requestedQueueTypes, const std::string& name,
                 void* nativeDisplay,
                 const std::function<bool(VkPhysicalDevice, const VolkInstanceTable&)>&
                     preferredDevice) {
  std::lock_guard loaderLock(loaderMutex);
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

  if (!requestedLayers.empty())
    validationFeaturesEnabled.push_back(
        VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT);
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

  volkLoadInstanceTable(&_instanceDispatch, _instance);
  auto cleanup = [](Context* context) { context->destroyVulkan(); };
  std::unique_ptr<Context, decltype(cleanup)> constructionGuard(this, cleanup);

// Surface
#if defined(VK_USE_PLATFORM_WIN32_KHR) && defined(VK_KHR_win32_surface)
  if (_enabledInstanceExtensions.contains(VK_KHR_WIN32_SURFACE_EXTENSION_NAME)) {
    if (window != nullptr) {
      const VkWin32SurfaceCreateInfoKHR surfaceCreateInfo = {
          .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
          .hinstance = GetModuleHandle(nullptr),
          .hwnd = reinterpret_cast<HWND>(window),
      };
      VK_CHECK(_instanceDispatch.vkCreateWin32SurfaceKHR(_instance, &surfaceCreateInfo,
                                                         nullptr, &_surface));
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
      VK_CHECK(_instanceDispatch.vkCreateXlibSurfaceKHR(_instance, &surfaceCreateInfo,
                                                        nullptr, &_surface));
    }
  }
#elif defined(VK_USE_PLATFORM_WAYLAND_KHR) && defined(VK_KHR_wayland_surface)
  if (_enabledInstanceExtensions.contains(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME)) {
    if (window != nullptr) {
      if (!nativeDisplay) {
        throw std::invalid_argument("Wayland surface requires the window owner display");
      }
      // The display and surface must belong to the same Wayland connection.
      const VkWaylandSurfaceCreateInfoKHR surfaceCreateInfo = {
          .sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
          .display = static_cast<wl_display*>(nativeDisplay),
          .surface = reinterpret_cast<struct wl_surface*>(window),
      };
      VK_CHECK(_instanceDispatch.vkCreateWaylandSurfaceKHR(_instance, &surfaceCreateInfo,
                                                           nullptr, &_surface));
    }
  }
#endif

  // Find physical devices
  auto devices = enumerateRenderDevices(requestedDeviceExts);
  std::erase_if(devices, [&](const auto& device) {
    if (device.properties().properties.apiVersion < VK_API_VERSION_1_3) return true;
    VkPhysicalDeviceVulkan13Features features13{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features features12{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &features13};
    VkPhysicalDeviceVulkan11Features features11{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &features12};
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                       &features11};
    _instanceDispatch.vkGetPhysicalDeviceFeatures2(device.vkPhysicalDevice(), &features);
    const auto& core = features.features;
    return !features13.dynamicRendering || !core.multiDrawIndirect ||
           (_enable12Features.drawIndirectCount && !features12.drawIndirectCount) ||
           !core.drawIndirectFirstInstance ||
           !core.shaderSampledImageArrayDynamicIndexing ||
           !features11.shaderDrawParameters || !features12.runtimeDescriptorArray ||
           !features12.shaderSampledImageArrayNonUniformIndexing;
  });
  if (devices.empty())
    throw std::runtime_error(
        std::string("No Vulkan physical device supports all necessary features. "));
  auto selected = devices.end();
  if (preferredDevice) {
    selected = std::find_if(devices.begin(), devices.end(), [&](const auto& device) {
      return preferredDevice(device.vkPhysicalDevice(), _instanceDispatch);
    });
  }
  _physicalDevice = selected == devices.end()
                        ? chooseRenderDevice(std::move(devices), requestedDeviceExts)
                        : *selected;
  _physicalDevice.reserveQueues(requestedQueueTypes | VK_QUEUE_GRAPHICS_BIT, _surface);

  // Create device
  std::vector<const char*> deviceExts(_physicalDevice.enabledExtensions().size());
  std::transform(_physicalDevice.enabledExtensions().begin(),
                 _physicalDevice.enabledExtensions().end(), deviceExts.begin(),
                 std::mem_fn(&std::string::c_str));

  const auto famIdxs = _physicalDevice.queueFamilyIdxAndCount();

  std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
  std::vector<std::vector<float>> famPriorities(famIdxs.size());
  for (size_t idx = 0; const auto& [queueFamIdx, queueCount] : famIdxs) {
    famPriorities[idx] = std::vector<float>(queueCount, 1.0f);
    queueCreateInfos.emplace_back(VkDeviceQueueCreateInfo{
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = queueFamIdx,
        .queueCount = queueCount,
        .pQueuePriorities = famPriorities[idx].data(),
    });
    ++idx;
  }

  auto features11 = _enable11Features;
  if (_physicalDevice.isMultiviewSupported() && _enableMultiViewFlag)
    features11.multiview = VK_TRUE;

  const VkPhysicalDeviceFeatures2 deviceFeatures = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
      .features = _physicalDeviceFeatures,
  };

  VkFeatureChain<> featureChain;

  featureChain.push_back(deviceFeatures);
  featureChain.push_back(features11);
  VkPhysicalDeviceVulkan12Features supported12{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                      &supported12};
  _instanceDispatch.vkGetPhysicalDeviceFeatures2(_physicalDevice.vkPhysicalDevice(),
                                                 &supported);
  auto features12 = _enable12Features;
  features12.drawIndirectCount = supported12.drawIndirectCount;
  _drawIndirectCountEnabled = features12.drawIndirectCount;
  featureChain.push_back(features12);
  featureChain.push_back(_enable13Features);
  featureChain.push_back(_swapchainMaintenance1Features);

  if (_physicalDevice.isFragmentDensityMapSupported()) {
    featureChain.push_back(_fragmentDensityMapFeatures);
  }

  if (_physicalDevice.isFragmentDensityMapOffsetSupported()) {
    featureChain.push_back(_fragmentDensityMapOffsetFeatures);
  }

  const VkDeviceCreateInfo createInfo = {
      .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
      .pNext = featureChain.firstNextPtr(),
      .queueCreateInfoCount = static_cast<uint32_t>(queueCreateInfos.size()),
      .pQueueCreateInfos = queueCreateInfos.data(),
      .enabledLayerCount = static_cast<uint32_t>(instanceLayers.size()),
      .ppEnabledLayerNames = instanceLayers.data(),
      .enabledExtensionCount = static_cast<uint32_t>(deviceExts.size()),
      .ppEnabledExtensionNames = deviceExts.data(),
  };
  VkDevice device = VK_NULL_HANDLE;
  checkVulkanResult(_instanceDispatch.vkCreateDevice(_physicalDevice.vkPhysicalDevice(),
                                                     &createInfo, nullptr, &device),
                    "vkCreateDevice");
  _device = device;
  volkLoadDeviceTable(&_deviceDispatch, _device);
  setVkObjectName(_device, VK_OBJECT_TYPE_DEVICE, "Device");

  if (_physicalDevice.graphicsFamilyIndex().has_value()) {
    if (_physicalDevice.graphicsFamilyCount() > 0) {
      _gfxQueues.resize(_physicalDevice.graphicsFamilyCount(), VK_NULL_HANDLE);

      for (int i = 0; i < _gfxQueues.size(); ++i) {
        _deviceDispatch.vkGetDeviceQueue(_device,
                                         _physicalDevice.graphicsFamilyIndex().value(),
                                         uint32_t(i), &_gfxQueues[i]);
      }
    }
  }
  if (_physicalDevice.computeFamilyIndex().has_value()) {
    if (_physicalDevice.computeFamilyCount() > 0) {
      _compQueues.resize(_physicalDevice.computeFamilyCount(), VK_NULL_HANDLE);

      for (int i = 0; i < _compQueues.size(); ++i) {
        _deviceDispatch.vkGetDeviceQueue(_device,
                                         _physicalDevice.computeFamilyIndex().value(),
                                         uint32_t(i), &_compQueues[i]);
      }
    }
  }
  if (_physicalDevice.transferFamilyIndex().has_value()) {
    if (_physicalDevice.transferFamilyCount() > 0) {
      _transferQueues.resize(_physicalDevice.transferFamilyCount(), VK_NULL_HANDLE);

      for (int i = 0; i < _transferQueues.size(); ++i) {
        _deviceDispatch.vkGetDeviceQueue(_device,
                                         _physicalDevice.transferFamilyIndex().value(),
                                         uint32_t(i), &_transferQueues[i]);
      }
    }
  }
  if (_physicalDevice.sparseFamilyIndex().has_value()) {
    if (_physicalDevice.sparseFamilyCount() > 0) {
      _sparseQueues.resize(_physicalDevice.sparseFamilyCount(), VK_NULL_HANDLE);

      for (int i = 0; i < _sparseQueues.size(); ++i) {
        _deviceDispatch.vkGetDeviceQueue(_device,
                                         _physicalDevice.sparseFamilyIndex().value(),
                                         uint32_t(i), &_sparseQueues[i]);
      }
    }
  }
  if (_physicalDevice.presentationFamilyIndex().has_value()) {
    _deviceDispatch.vkGetDeviceQueue(
        _device, _physicalDevice.presentationFamilyIndex().value(), 0, &_presentQueue);
  }

  _graphicsQueueFamily = _physicalDevice.graphicsFamilyIndex().value();

  // Create the allocator
  createMemoryAllocator();
  const VkPipelineCacheCreateInfo cacheInfo{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
  checkVulkanResult(
      _deviceDispatch.vkCreatePipelineCache(_device, &cacheInfo, nullptr, &_pipelineCache),
      "vkCreatePipelineCache");

  setVkObjectName(_surface, VK_OBJECT_TYPE_SURFACE_KHR, "Surface: " + name);
  // Standalone examples still use Volk globals. Hydra uses per-context dispatch.
  if (!preferredDevice) volkLoadInstance(_instance);
  constructionGuard.release();
}

Context::~Context() {
  _deviceDispatch.vkDeviceWaitIdle(_device);
  _swapchain.reset();
  destroyVulkan();
}

void Context::destroyVulkan() {
  if (_pipelineCache) _deviceDispatch.vkDestroyPipelineCache(_device, _pipelineCache, nullptr);
  if (_allocator) vmaDestroyAllocator(_allocator);
  if (_device) _deviceDispatch.vkDestroyDevice(_device, nullptr);
  if (_surface) _instanceDispatch.vkDestroySurfaceKHR(_instance, _surface, nullptr);
  _instanceDispatch.vkDestroyInstance(_instance, nullptr);
}

void Context::enableDefaultFeatures() {
  _enable12Features.shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
  _enable12Features.descriptorBindingUniformBufferUpdateAfterBind = VK_TRUE;
  _enable12Features.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
  _enable12Features.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
  _enable12Features.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
  _enable12Features.descriptorBindingPartiallyBound = VK_TRUE;
  _enable12Features.descriptorBindingVariableDescriptorCount = VK_TRUE;
  _enable12Features.descriptorIndexing = VK_TRUE;
}

void Context::enableIndirectRenderingFeature() {
  _enable12Features.drawIndirectCount = VK_TRUE;
}

void Context::enableSynchronization2Feature() {
  _enable13Features.synchronization2 = VK_TRUE;
}

void Context::enableMultiView() { _enableMultiViewFlag = true; }

void Context::enableBufferDeviceAddressFeature() {
  _enable12Features.bufferDeviceAddress = VK_TRUE;
  _enable12Features.bufferDeviceAddressCaptureReplay = VK_TRUE;
}

void Context::enableSwapchainMaintenance1Feature() {
  _swapchainMaintenance1Features.swapchainMaintenance1 = VK_TRUE;
}

bool Context::isMultiviewEnabled() { return _enableMultiViewFlag; }

void Context::enableFragmentDensityMapFeatures() {
  _fragmentDensityMapFeatures.fragmentDensityMap = VK_TRUE;
}

void Context::enableFragmentDensityMapOffsetFeatures() {
  _fragmentDensityMapOffsetFeatures.fragmentDensityMapOffset = VK_TRUE;
}

void Context::createSwapchain(VkFormat format, VkColorSpaceKHR colorSpace,
                              VkPresentModeKHR presentMode, const VkExtent2D& extent) {
  ASSERT(_surface != VK_NULL_HANDLE, "Surface is null");
  _swapchain =
      std::make_unique<Swapchain>(*this, _physicalDevice, _surface, _presentQueue, format,
                                  colorSpace, presentMode, extent);
}

Swapchain* Context::swapchain() const { return _swapchain.get(); }

std::shared_ptr<Buffer> Context::createBuffer(size_t size, VkBufferUsageFlags flags,
                                              VmaMemoryUsage memoryUsage,
                                              const std::string& name) const {
  return std::make_shared<Buffer>(
      this, memoryAllocator(),
      VkBufferCreateInfo{
          .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
          .size = size,
          .usage = flags,
      },
      VmaAllocationCreateInfo{
          .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                   VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
          .usage = memoryUsage,
          .preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
      },
      name);
}

std::shared_ptr<Buffer> Context::createPersistentBuffer(size_t size,
                                                        VkBufferUsageFlags flags,
                                                        const std::string& name) const {
  const VkMemoryPropertyFlags cpuVisibleMemoryFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
      VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

  return std::make_shared<Buffer>(this, memoryAllocator(),
                                  VkBufferCreateInfo{
                                      .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                      .size = size,
                                      .usage = flags,
                                      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                                  },
                                  VmaAllocationCreateInfo{
                                      .flags = 0,
                                      .usage = VMA_MEMORY_USAGE_CPU_TO_GPU,
                                      .requiredFlags = cpuVisibleMemoryFlags,
                                  },
                                  name);
}

std::shared_ptr<Buffer> Context::createReadbackBuffer(size_t size,
                                                      VkBufferUsageFlags flags,
                                                      const std::string& name) const {
  const VkMemoryPropertyFlags cpuReadableMemoryFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

  return std::make_shared<Buffer>(
      this, memoryAllocator(),
      VkBufferCreateInfo{
          .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
          .size = size,
          .usage = flags,
          .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      },
      VmaAllocationCreateInfo{
          .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
          .usage = VMA_MEMORY_USAGE_GPU_TO_CPU,
          .requiredFlags = cpuReadableMemoryFlags,
      },
      name);
}

std::shared_ptr<Buffer> Context::createStagingBuffer(VkDeviceSize size,
                                                     VkBufferUsageFlags flags,
                                                     const std::string& name) const {
  const VkBufferCreateInfo stagingBufferCreateInfo = {
      .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
      .size = size,
      .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
  };

  const VmaAllocationCreateInfo stagingAllocationCreateInfo = {
      .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
               VMA_ALLOCATION_CREATE_MAPPED_BIT,
      .usage = VMA_MEMORY_USAGE_CPU_ONLY,
  };

  return std::make_shared<Buffer>(this, memoryAllocator(), stagingBufferCreateInfo,
                                  stagingAllocationCreateInfo, name);
}

std::shared_ptr<Buffer> Context::createStagingBuffer(VkDeviceSize size,
                                                     VkBufferUsageFlags flags,
                                                     Buffer* actualBuffer,
                                                     const std::string& name) const {
  return std::make_shared<Buffer>(this, memoryAllocator(), size, flags, actualBuffer,
                                  name);
}

void Context::uploadToGPUBuffer(CommandQueueManager& cmdManager,
                                VkCommandBuffer cmdBuffer, Buffer* gpuBuffer,
                                const void* data, long totalSize,
                                uint64_t gpuBufferOffset) const {
  auto stagingBuffer = createStagingBuffer(totalSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                           gpuBuffer, "staging buffer");
  stagingBuffer->copyDataToBuffer(data, totalSize);

  stagingBuffer->uploadStagingBufferToGPU(cmdBuffer, 0, gpuBufferOffset);
  cmdManager.disposeWhenSubmitCompletes(std::move(stagingBuffer));
}

CommandQueueManager Context::createGraphicsCommandQueue(uint32_t count,
                                                        uint32_t concurrentNumCmds,
                                                        const std::string& name,
                                                        int graphicsQueueIdx) {
  if (graphicsQueueIdx != -1) {
    ASSERT(graphicsQueueIdx < _gfxQueues.size(), "Graphics queue index out of bounds");
  }
  return CommandQueueManager(
      *this, _device, count, concurrentNumCmds,
      _physicalDevice.graphicsFamilyIndex().value(),
      graphicsQueueIdx != -1 ? _gfxQueues[graphicsQueueIdx] : _gfxQueues[0],
      VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, name);
}

CommandQueueManager Context::createTransferCommandQueue(uint32_t count,
                                                        uint32_t concurrentNumCmds,
                                                        const std::string& name,
                                                        int transferQueueIdx) {
  if (transferQueueIdx != -1) {
    ASSERT(transferQueueIdx < _transferQueues.size(),
           "Transfer queue index out of bounds");
  }
  return CommandQueueManager(
      *this, _device, count, concurrentNumCmds,
      _physicalDevice.transferFamilyIndex().value(),
      transferQueueIdx != -1 ? _transferQueues[transferQueueIdx] : _transferQueues[0],
      VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, name);
}

std::shared_ptr<RenderPass> Context::createRenderPass(
    const std::vector<std::shared_ptr<Texture>>& attachments,
    const std::vector<VkAttachmentLoadOp>& loadOp,
    const std::vector<VkAttachmentStoreOp>& storeOp,
    const std::vector<VkImageLayout>& layout, VkPipelineBindPoint bindPoint,
    const std::vector<std::shared_ptr<Texture>>& resolveAttachments,
    const std::string& name) const {
  return std::make_shared<RenderPass>(*this, attachments, resolveAttachments, loadOp,
                                      storeOp, layout, bindPoint, name);
}

std::unique_ptr<FrameBuffer> Context::createFramebuffer(
    VkRenderPass renderPass,
    const std::vector<std::shared_ptr<Texture>>& colorAttachments,
    std::shared_ptr<Texture> depthAttachment, std::shared_ptr<Texture> stencilAttachment,
    const std::string& name) const {
  return std::make_unique<FrameBuffer>(*this, _device, renderPass, colorAttachments,
                                       depthAttachment, stencilAttachment, name);
}

void Context::beginDebugUtilsLabel(VkCommandBuffer cmdBuffer, const std::string& name,
                                   const glm::vec4& color) const {
#if defined(VK_EXT_debug_utils) && defined(_WIN32)
  VkDebugUtilsLabelEXT utilsLabelInfo = {
      .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT,
      .pLabelName = name.c_str(),
  };
  memcpy(utilsLabelInfo.color, &color[0], sizeof(float) * 4);
  if (_instanceDispatch.vkCmdBeginDebugUtilsLabelEXT)
    _instanceDispatch.vkCmdBeginDebugUtilsLabelEXT(cmdBuffer, &utilsLabelInfo);

#endif
}

void Context::endDebugUtilsLabel(VkCommandBuffer cmdBuffer) const {
#if defined(VK_EXT_debug_utils) && defined(_WIN32)
  if (_instanceDispatch.vkCmdEndDebugUtilsLabelEXT)
    _instanceDispatch.vkCmdEndDebugUtilsLabelEXT(cmdBuffer);
#endif
}

void Context::createMemoryAllocator() {
  VmaVulkanFunctions functions{};
  functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
  functions.vkGetDeviceProcAddr = _instanceDispatch.vkGetDeviceProcAddr;
  functions.vkGetPhysicalDeviceProperties =
      _instanceDispatch.vkGetPhysicalDeviceProperties;
  functions.vkGetPhysicalDeviceMemoryProperties =
      _instanceDispatch.vkGetPhysicalDeviceMemoryProperties;
#define DEVICE_FUNCTION(name) functions.name = _deviceDispatch.name
  DEVICE_FUNCTION(vkAllocateMemory);
  DEVICE_FUNCTION(vkFreeMemory);
  DEVICE_FUNCTION(vkMapMemory);
  DEVICE_FUNCTION(vkUnmapMemory);
  DEVICE_FUNCTION(vkFlushMappedMemoryRanges);
  DEVICE_FUNCTION(vkInvalidateMappedMemoryRanges);
  DEVICE_FUNCTION(vkBindBufferMemory);
  DEVICE_FUNCTION(vkBindImageMemory);
  DEVICE_FUNCTION(vkGetBufferMemoryRequirements);
  DEVICE_FUNCTION(vkGetImageMemoryRequirements);
  DEVICE_FUNCTION(vkCreateBuffer);
  DEVICE_FUNCTION(vkDestroyBuffer);
  DEVICE_FUNCTION(vkCreateImage);
  DEVICE_FUNCTION(vkDestroyImage);
  DEVICE_FUNCTION(vkCmdCopyBuffer);
#undef DEVICE_FUNCTION
  functions.vkGetBufferMemoryRequirements2KHR =
      _deviceDispatch.vkGetBufferMemoryRequirements2;
  functions.vkGetImageMemoryRequirements2KHR =
      _deviceDispatch.vkGetImageMemoryRequirements2;
  functions.vkBindBufferMemory2KHR = _deviceDispatch.vkBindBufferMemory2;
  functions.vkBindImageMemory2KHR = _deviceDispatch.vkBindImageMemory2;
  functions.vkGetPhysicalDeviceMemoryProperties2KHR =
      _instanceDispatch.vkGetPhysicalDeviceMemoryProperties2;
  VmaAllocatorCreateInfo info{};
  info.physicalDevice = _physicalDevice.vkPhysicalDevice();
  info.device = _device;
  info.instance = _instance;
  // VMA uses the Vulkan 1.2 API so that it doesn't assume maintenance4 is enabled.
  info.vulkanApiVersion = VK_API_VERSION_1_2;
#if VMA_VULKAN_VERSION >= 1003000
  functions.vkGetDeviceBufferMemoryRequirements =
      _deviceDispatch.vkGetDeviceBufferMemoryRequirements;
  functions.vkGetDeviceImageMemoryRequirements =
      _deviceDispatch.vkGetDeviceImageMemoryRequirements;
#endif
  if (_enable12Features.bufferDeviceAddress)
    info.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
  info.pVulkanFunctions = &functions;
  VK_CHECK(vmaCreateAllocator(&info, &_allocator));
}

std::vector<std::string> Context::enumerateInstanceLayers(bool print) {
  uint32_t numInstanceLayers = 0;
  VK_CHECK(vkEnumerateInstanceLayerProperties(&numInstanceLayers, nullptr));
  std::vector<VkLayerProperties> instanceLayers(numInstanceLayers);
  VK_CHECK(vkEnumerateInstanceLayerProperties(&numInstanceLayers, instanceLayers.data()));

  std::vector<std::string> layerNames;
  std::transform(
      instanceLayers.begin(), instanceLayers.end(), std::back_inserter(layerNames),
      [](const VkLayerProperties& properties) { return properties.layerName; });

  if (print) {
    std::cerr << "Found " << numInstanceLayers << " available layers" << std::endl;
    for (const auto& name : layerNames) {
      std::cerr << "\t " << name << std::endl;
    }
  }

  return layerNames;
}

std::shared_ptr<ShaderModule> Context::createShaderModule(const std::string& filePath,
                                                          VkShaderStageFlagBits stages,
                                                          const std::string& entryPoint) {
  if (std::filesystem::path(filePath).extension() != ".slang" || entryPoint.empty())
    throw std::invalid_argument("A .slang module path and entry point are required");

  const auto path = std::filesystem::canonical(filePath);
  const auto directory = path.parent_path().string();

  // Slang sessions cache modules, so serialize compilation within a context.
  std::lock_guard<std::mutex> lock(_slangMutex);
  if (!_slangGlobalSession &&
      SLANG_FAILED(slang::createGlobalSession(_slangGlobalSession.writeRef())))
    throw std::runtime_error("Cannot initialize Slang for " + path.string());

  auto& session = _slangSessions[directory];
  if (!session) session = createSlangSession(*_slangGlobalSession, {directory});
  return std::shared_ptr<ShaderModule>(
      new ShaderModule(this, *session, path.string(), stages, entryPoint));
}

std::shared_ptr<ShaderModule> Context::createShaderModule(
    std::span<const uint32_t> spirv, VkShaderStageFlagBits stages,
    const std::string& entryPoint) const {
  return std::make_shared<ShaderModule>(this, spirv, stages, entryPoint);
}

bool Context::loadPipelineCache(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;
  const std::vector<char> data{std::istreambuf_iterator<char>(in), {}};
  // Drivers must reject foreign data themselves; check anyway so stale caches
  // from a driver update are dropped rather than trusted.
  VkPipelineCacheHeaderVersionOne header{};
  if (data.size() < sizeof(header)) return false;
  std::memcpy(&header, data.data(), sizeof(header));
  const auto& properties = _physicalDevice.properties().properties;
  if (header.headerSize < sizeof(header) ||
      header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE ||
      header.vendorID != properties.vendorID || header.deviceID != properties.deviceID ||
      std::memcmp(header.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE) != 0)
    return false;
  const VkPipelineCacheCreateInfo info{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
      .initialDataSize = data.size(),
      .pInitialData = data.data(),
  };
  VkPipelineCache loaded = VK_NULL_HANDLE;
  if (_deviceDispatch.vkCreatePipelineCache(_device, &info, nullptr, &loaded) != VK_SUCCESS)
    return false;
  // Keep anything compiled before loading.
  _deviceDispatch.vkMergePipelineCaches(_device, loaded, 1, &_pipelineCache);
  _deviceDispatch.vkDestroyPipelineCache(_device, _pipelineCache, nullptr);
  _pipelineCache = loaded;
  return true;
}

bool Context::savePipelineCache(const std::filesystem::path& file) const {
  size_t size = 0;
  if (_deviceDispatch.vkGetPipelineCacheData(_device, _pipelineCache, &size, nullptr) !=
      VK_SUCCESS)
    return false;
  std::vector<char> data(size);
  if (_deviceDispatch.vkGetPipelineCacheData(_device, _pipelineCache, &size, data.data()) !=
      VK_SUCCESS)
    return false;
  std::error_code error;
  if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), error);
  // Write a temporary file and rename it, so a crash cannot leave a torn cache.
  const auto temporary = std::filesystem::path(file).concat(".tmp");
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out.write(data.data(), std::streamsize(size))) return false;
  }
  std::filesystem::rename(temporary, file, error);
  return !error;
}

std::shared_ptr<Texture> Context::createTexture(
    VkImageType type, VkFormat format, VkImageCreateFlags createFlags,
    VkImageUsageFlags usageFlags, VkExtent3D extents, uint32_t numMipLevels,
    uint32_t layerCount, VkMemoryPropertyFlags memoryFlags, bool generateMips,
    VkSampleCountFlagBits msaaSamples, const std::string& name) const {
  return std::make_shared<Texture>(*this, type, format, createFlags, usageFlags, extents,
                                   numMipLevels, layerCount, memoryFlags, generateMips,
                                   msaaSamples, name);
}

std::shared_ptr<Sampler> Context::createSampler(VkFilter minFilter, VkFilter magFilter,
                                                VkSamplerAddressMode addressModeU,
                                                VkSamplerAddressMode addressModeV,
                                                VkSamplerAddressMode addressModeW,
                                                float maxLod,
                                                const std::string& name) const {
  return std::make_shared<Sampler>(*this, minFilter, magFilter, addressModeU,
                                   addressModeV, addressModeW, maxLod, name);
}

std::shared_ptr<Sampler> Context::createSampler(
    VkFilter minFilter, VkFilter magFilter, VkSamplerAddressMode addressModeU,
    VkSamplerAddressMode addressModeV, VkSamplerAddressMode addressModeW, float maxLod,
    bool compareEnable, VkCompareOp compareOp, const std::string& name) const {
  return std::make_shared<Sampler>(*this, minFilter, magFilter, addressModeU,
                                   addressModeV, addressModeW, maxLod, compareEnable,
                                   compareOp, name);
}

std::shared_ptr<Pipeline> Context::createGraphicsPipeline(
    const Pipeline::GraphicsPipelineDescriptor& desc, const std::string& name) const {
  return std::make_shared<Pipeline>(*this, desc, name);
}

std::shared_ptr<Pipeline> Context::createComputePipeline(
    const Pipeline::ComputePipelineDescriptor& desc, const std::string& name) const {
  return std::make_shared<Pipeline>(*this, desc, name);
}

std::vector<std::string> Context::enumerateInstanceExtensions(bool print) {
  uint32_t extensionCount = 0;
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

std::vector<PhysicalDevice> Context::enumerateRenderDevices(
    const std::vector<std::string>& requestedExts, bool print) const {
  uint32_t deviceCount{0};
  VK_CHECK(
      _instanceDispatch.vkEnumeratePhysicalDevices(_instance, &deviceCount, nullptr));

  if (!deviceCount) throw std::runtime_error("No Vulkan physical devices found");
  std::vector<VkPhysicalDevice> devices(deviceCount);
  VK_CHECK(_instanceDispatch.vkEnumeratePhysicalDevices(_instance, &deviceCount,
                                                        devices.data()));

  if (print) {
    std::cerr << "Found " << deviceCount << " physical devices:" << std::endl;
  }
  std::vector<PhysicalDevice> physicalDevices;
  for (const auto& device : devices) {
    physicalDevices.emplace_back(
        PhysicalDevice(device, _surface, requestedExts, _instanceDispatch, print));
  }
  return physicalDevices;
}

PhysicalDevice Context::chooseRenderDevice(
    std::vector<PhysicalDevice>&& devices,
    const std::vector<std::string>& deviceExts) const {
  (void)deviceExts;
  ASSERT(!devices.empty(), "No devices available");

  for (const auto& device : devices) {
    VkPhysicalDeviceType deviceType = device.properties().properties.deviceType;
    if (deviceType == VkPhysicalDeviceType::VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
      return device;
    }
  }

  return devices[0];
}

}  // namespace whzcore
