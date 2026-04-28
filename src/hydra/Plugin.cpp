#include "Plugin.h"

#include <pxr/imaging/hd/rendererPluginRegistry.h>

#include "Renderer.h"
#include "core/Utils.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_REGISTRY_FUNCTION(TfType) { HdRendererPluginRegistry::Define<HdWolfiPlugin>(); }

namespace {

struct _VulkanSupport {
  bool supported = false;
  std::string reason;
};

const _VulkanSupport& _CheckVulkanSupport() {
  static const _VulkanSupport support = [] {
    if (volkInitialize() != VK_SUCCESS) {
      return _VulkanSupport{false, "Failed to initialize Vulkan loader"};
    }

    const VkApplicationInfo appInfo = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "HdWolfi Support Check",
        .applicationVersion = VK_MAKE_VERSION(0, 0, 1),
        .apiVersion = VK_API_VERSION_1_1,
    };
    const VkInstanceCreateInfo instanceInfo = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &appInfo,
    };

    VkInstance instance = VK_NULL_HANDLE;
    const VkResult instanceResult = vkCreateInstance(&instanceInfo, nullptr, &instance);
    if (instanceResult != VK_SUCCESS) {
      return _VulkanSupport{false, "Failed to create Vulkan instance"};
    }

    volkLoadInstance(instance);

    uint32_t physicalDeviceCount = 0;
    const VkResult enumerateResult =
        vkEnumeratePhysicalDevices(instance, &physicalDeviceCount, nullptr);
    vkDestroyInstance(instance, nullptr);

    if (enumerateResult != VK_SUCCESS) {
      return _VulkanSupport{false, "Failed to enumerate Vulkan physical devices"};
    }
    if (physicalDeviceCount == 0) {
      return _VulkanSupport{false, "No Vulkan-capable GPU found"};
    }
    return _VulkanSupport{true, ""};
  }();
  return support;
}

bool _ReportSupport(std::string* reasonWhyNot) {
  const _VulkanSupport& support = _CheckVulkanSupport();
  if (!support.supported && reasonWhyNot) {
    *reasonWhyNot = support.reason;
  }
  return support.supported;
}

}  // namespace

bool HdWolfiPlugin::IsSupported(HdContainerDataSourceHandle const&,
                                std::string* reasonWhyNot) const {
  return _ReportSupport(reasonWhyNot);
}

bool HdWolfiPlugin::IsSupported(HdRendererCreateArgs const&,
                                std::string* reasonWhyNot) const {
  return _ReportSupport(reasonWhyNot);
}

bool HdWolfiPlugin::IsSupported(bool gpuEnabled) const {
  return gpuEnabled && _ReportSupport(nullptr);
}

std::unique_ptr<HdRenderer> HdWolfiPlugin::_CreateRenderer(
    HdSceneIndexBaseRefPtr const& sceneIndex,
    HdContainerDataSourceHandle const& rendererCreateArgs) {
  return std::make_unique<HdWolfiRenderer>(sceneIndex, rendererCreateArgs);
}

HdRenderDelegate* HdWolfiPlugin::CreateRenderDelegate() { return nullptr; }

HdRenderDelegate* HdWolfiPlugin::CreateRenderDelegate(HdRenderSettingsMap const&) {
  return nullptr;
}

void HdWolfiPlugin::DeleteRenderDelegate(HdRenderDelegate*) {}

PXR_NAMESPACE_CLOSE_SCOPE
