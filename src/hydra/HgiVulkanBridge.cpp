// This translation unit includes HgiVulkan and must not call Vulkan functions:
// the plugin links volk, whose global pointers share the loader's names.
#include <pxr/imaging/hgiVulkan/capabilities.h>
#include <pxr/imaging/hgiVulkan/commandBuffer.h>
#include <pxr/imaging/hgiVulkan/commandQueue.h>
#include <pxr/imaging/hgiVulkan/device.h>
#include <pxr/imaging/hgiVulkan/hgi.h>
#include <pxr/imaging/hgiVulkan/instance.h>
#include <pxr/imaging/hgiVulkan/texture.h>

#include "HgiVulkanBridge.h"

PXR_NAMESPACE_OPEN_SCOPE

namespace {
HgiVulkan* AsVulkan(Hgi* hgi) { return dynamic_cast<HgiVulkan*>(hgi); }
}  // namespace

bool HdWolfiGetHgiVulkanDevice(Hgi* hgi, HdWolfiHgiVulkanDevice* out) {
#if defined(__linux__)
  auto* vulkan = AsVulkan(hgi);
  if (!vulkan || !out) return false;
  auto* device = vulkan->GetPrimaryDevice();
  auto* instance = vulkan->GetVulkanInstance();
  if (!device || !instance || !device->GetCommandQueue()) return false;
  if (!vulkan->GetCapabilities()->supportsNativeInterop || !device->vkGetMemoryFdKHR)
    return false;
  out->instance = instance->GetVulkanInstance();
  out->physicalDevice = device->GetVulkanPhysicalDevice();
  out->device = device->GetVulkanDevice();
  out->queue = device->GetCommandQueue()->GetVulkanGraphicsQueue();
  out->queueFamily = device->GetGfxQueueFamilyIndex();
  out->getMemoryFd = device->vkGetMemoryFdKHR;
  return true;
#else
  return false;
#endif
}

bool HdWolfiCreateHgiVulkanImage(Hgi* hgi, const HgiTextureDesc& desc,
                                 HdWolfiHgiVulkanImage* out, std::string* reason) {
  auto* vulkan = AsVulkan(hgi);
  if (!vulkan || !out) return false;
  auto* device = vulkan->GetPrimaryDevice();
  if (desc.type != HgiTextureType2D || desc.sampleCount != HgiSampleCount1 ||
      desc.mipLevels != 1 || desc.layerCount != 1) {
    *reason = "host texture must be a single-sample 2D image";
    return false;
  }
  // CreateTextureForInterop disables host image copies; match its format query.
  const HgiVulkanFormatInfo info = vulkan->GetCapabilities()->GetFormatInfo(
      device, desc.type, desc.format, desc.usage, /*optimalTiling=*/true,
      /*hostImageCopyDesired=*/false);
  HgiTextureHandle texture = vulkan->CreateTextureForInterop(desc, /*optimalTiling=*/true);
  auto* vkTexture = dynamic_cast<HgiVulkanTexture*>(texture.Get());
  if (!vkTexture || !vkTexture->GetImage()) {
    if (texture) vulkan->DestroyTexture(&texture);
    *reason = "host interop texture creation failed";
    return false;
  }
  const VmaAllocationInfo2 allocation = vkTexture->GetAllocationInfo();
  out->texture = texture;
  out->image = vkTexture->GetImage();
  out->format = info.format;
  out->usage = info.usage;
  out->flags = info.createFlags;
  out->extent = {uint32_t(desc.dimensions[0]), uint32_t(desc.dimensions[1]), 1};
  out->memory = allocation.allocationInfo.deviceMemory;
  out->offset = allocation.allocationInfo.offset;
  out->memorySize = allocation.blockSize;
  out->memoryType = allocation.allocationInfo.memoryType;
  out->dedicated = allocation.dedicatedMemory;
  // Leave the undefined layout on the host queue, before WOLFI first renders.
  texture->SubmitLayoutChange(HgiTextureUsageBitsShaderRead);
  return true;
}

VkImageLayout HdWolfiGetHgiVulkanLayout(const HgiTextureHandle& texture) {
  auto* vkTexture = dynamic_cast<HgiVulkanTexture*>(texture.Get());
  return vkTexture ? vkTexture->GetImageLayout() : VK_IMAGE_LAYOUT_UNDEFINED;
}

VkCommandBuffer HdWolfiAcquireHgiVulkanCommands(Hgi* hgi) {
  auto* vulkan = AsVulkan(hgi);
  if (!vulkan) return VK_NULL_HANDLE;
  auto* commands = vulkan->GetPrimaryDevice()->GetCommandQueue()->AcquireResourceCommandBuffer();
  return commands ? commands->GetVulkanCommandBuffer() : VK_NULL_HANDLE;
}

void HdWolfiFlushHgiVulkan(Hgi* hgi) {
  if (auto* vulkan = AsVulkan(hgi))
    vulkan->GetPrimaryDevice()->GetCommandQueue()->Flush(HgiSubmitWaitTypeNoWait);
}

void HdWolfiWaitHgiVulkan(Hgi* hgi) {
  if (auto* vulkan = AsVulkan(hgi))
    vulkan->GetPrimaryDevice()->GetCommandQueue()->Flush(
        HgiSubmitWaitTypeWaitUntilCompleted);
}

PXR_NAMESPACE_CLOSE_SCOPE
