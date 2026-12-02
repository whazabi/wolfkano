#include "VulkanHost.h"

#include <pxr/imaging/hgi/hgi.h>

#include <array>
#include <cstring>
#include <vector>

#include "VulkanInterop.h"

PXR_NAMESPACE_OPEN_SCOPE

namespace {
constexpr auto kMemoryHandle = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
constexpr auto kSemaphoreHandle = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;

VkPhysicalDeviceIDProperties DeviceIds(PFN_vkGetPhysicalDeviceProperties2 get,
                                       VkPhysicalDevice device) {
  VkPhysicalDeviceIDProperties ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
  VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                         &ids};
  get(device, &properties);
  return ids;
}

bool SameDevice(const VkPhysicalDeviceIDProperties& a,
                const VkPhysicalDeviceIDProperties& b) {
  return std::memcmp(a.deviceUUID, b.deviceUUID, VK_UUID_SIZE) == 0 &&
         std::memcmp(a.driverUUID, b.driverUUID, VK_UUID_SIZE) == 0;
}

VkImageAspectFlags Aspect(VkFormat format) {
  switch (format) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
      return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
      return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default:
      return VK_IMAGE_ASPECT_COLOR_BIT;
  }
}

// An ownership transfer between a queue family and VK_QUEUE_FAMILY_EXTERNAL
// that keeps the image in `layout`.
VkImageMemoryBarrier Transfer(VkImage image, VkFormat format, VkImageLayout layout,
                              uint32_t family, bool release) {
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = release ? VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT : 0;
  barrier.dstAccessMask = release ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  barrier.oldLayout = barrier.newLayout = layout;
  barrier.srcQueueFamilyIndex = release ? family : VK_QUEUE_FAMILY_EXTERNAL;
  barrier.dstQueueFamilyIndex = release ? VK_QUEUE_FAMILY_EXTERNAL : family;
  barrier.image = image;
  barrier.subresourceRange = {Aspect(format), 0, 1, 0, 1};
  return barrier;
}
}  // namespace

std::unique_ptr<HdWolfiVulkanHost> HdWolfiVulkanHost::Create(Hgi* hgi) {
  std::unique_ptr<HdWolfiVulkanHost> host(new HdWolfiVulkanHost);
  if (!HdWolfiGetHgiVulkanDevice(hgi, &host->_device)) return nullptr;
  host->_hgi = hgi;
  return host;
}

HdWolfiVulkanHost::~HdWolfiVulkanHost() {
  // The host may still be recording the last frame's acquire in its resource buffer.
  if (_context) WaitHostIdle();
  if (_host.destroySemaphore) {
    if (_hostReturned) _host.destroySemaphore(_device.device, _hostReturned, nullptr);
    if (_hostReady) _host.destroySemaphore(_device.device, _hostReady, nullptr);
  }
  if (_context) {
    const auto& vk = _context->vk();
    if (_returned) vk.vkDestroySemaphore(_context->device(), _returned, nullptr);
    if (_ready) vk.vkDestroySemaphore(_context->device(), _ready, nullptr);
  }
}

bool HdWolfiVulkanHost::MatchesDevice(VkPhysicalDevice device,
                                      const VolkInstanceTable& vk) const {
  // volk's loader entry point is initialized before devices are enumerated.
  const auto hostProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
      vkGetInstanceProcAddr(_device.instance, "vkGetPhysicalDeviceProperties2"));
  if (!hostProperties || !vk.vkGetPhysicalDeviceProperties2) return false;
  return SameDevice(DeviceIds(hostProperties, _device.physicalDevice),
                    DeviceIds(vk.vkGetPhysicalDeviceProperties2, device));
}

bool HdWolfiVulkanHost::Attach(const std::shared_ptr<whzcore::Context>& context,
                               std::string& reason) {
#if defined(__linux__)
  if (_context) return _context == context;
  const auto reject = [&](const char* message) {
    reason = message;
    return false;
  };
  if (!MatchesDevice(context->physicalDevice().vkPhysicalDevice(), context->instanceVk()))
    return reject("WOLFI and the HgiVulkan host use different GPUs or drivers");
  const auto& vk = context->vk();
  if (!vk.vkGetSemaphoreFdKHR || !vk.vkGetMemoryFdKHR)
    return reject("WOLFI's device lacks external file descriptor extensions");

  const auto deviceProc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
      vkGetInstanceProcAddr(_device.instance, "vkGetDeviceProcAddr"));
  if (!deviceProc) return reject("cannot load the host's Vulkan device functions");
  auto load = [&](auto& function, const char* name) {
    function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(
        deviceProc(_device.device, name));
    return function != nullptr;
  };
  if (!load(_host.cmdPipelineBarrier, "vkCmdPipelineBarrier") ||
      !load(_host.queueSubmit, "vkQueueSubmit") ||
      !load(_host.createSemaphore, "vkCreateSemaphore") ||
      !load(_host.destroySemaphore, "vkDestroySemaphore") ||
      !load(_host.importSemaphoreFd, "vkImportSemaphoreFdKHR"))
    return reject("cannot load the host's Vulkan device functions");

  VkPhysicalDeviceExternalSemaphoreInfo query{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO, nullptr, kSemaphoreHandle};
  VkExternalSemaphoreProperties properties{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
  context->instanceVk().vkGetPhysicalDeviceExternalSemaphoreProperties(
      context->physicalDevice().vkPhysicalDevice(), &query, &properties);
  if (!(properties.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT) ||
      !(properties.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT))
    return reject("binary semaphores cannot be shared as file descriptors");

  auto share = [&](VkSemaphore& semaphore, VkSemaphore& hostSemaphore) {
    VkExportSemaphoreCreateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
                                           nullptr, kSemaphoreHandle};
    VkSemaphoreCreateInfo create{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &exportInfo};
    if (vk.vkCreateSemaphore(context->device(), &create, nullptr, &semaphore) != VK_SUCCESS)
      return false;
    VkSemaphoreGetFdInfoKHR get{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, nullptr,
                                semaphore, kSemaphoreHandle};
    hdWolfiInterop::OwnedFd fd;
    if (vk.vkGetSemaphoreFdKHR(context->device(), &get, &fd.value) != VK_SUCCESS)
      return false;
    const VkSemaphoreCreateInfo hostCreate{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if (_host.createSemaphore(_device.device, &hostCreate, nullptr, &hostSemaphore) !=
        VK_SUCCESS)
      return false;
    VkImportSemaphoreFdInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR};
    import.semaphore = hostSemaphore;
    import.handleType = kSemaphoreHandle;
    import.fd = fd.value;
    if (_host.importSemaphoreFd(_device.device, &import) != VK_SUCCESS) return false;
    fd.Transferred();
    return true;
  };
  // Keep the context first so the destructor releases partial results.
  _context = context;
  if (!share(_returned, _hostReturned) || !share(_ready, _hostReady)) {
    reason = "semaphore export or import failed";
    if (_hostReturned) _host.destroySemaphore(_device.device, _hostReturned, nullptr);
    if (_hostReady) _host.destroySemaphore(_device.device, _hostReady, nullptr);
    if (_returned) vk.vkDestroySemaphore(context->device(), _returned, nullptr);
    if (_ready) vk.vkDestroySemaphore(context->device(), _ready, nullptr);
    _hostReturned = _hostReady = _returned = _ready = VK_NULL_HANDLE;
    _context.reset();
    return false;
  }
  return true;
#else
  reason = "Vulkan host sharing is implemented for Linux only";
  return false;
#endif
}

void HdWolfiVulkanHost::HostBarrier(VkCommandBuffer cmd, std::span<Image* const> images,
                                    bool release) const {
  std::vector<VkImageMemoryBarrier> barriers;
  for (auto* image : images) {
    const auto layout = image->HostLayout();
    if (layout == VK_IMAGE_LAYOUT_UNDEFINED) continue;
    barriers.push_back(Transfer(image->_host.image, image->_host.format, layout,
                                _device.queueFamily, release));
  }
  if (barriers.empty()) return;
  _host.cmdPipelineBarrier(
      cmd,
      release ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
      release ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
      0, 0, nullptr, 0, nullptr, uint32_t(barriers.size()), barriers.data());
}

void HdWolfiVulkanHost::BeginFrame(std::span<Image* const> images) {
  if (auto cmd = HdWolfiAcquireHgiVulkanCommands(_hgi)) HostBarrier(cmd, images, true);
  // The host's buffered work, including earlier reads of these images, precedes the signal.
  HdWolfiFlushHgiVulkan(_hgi);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.signalSemaphoreCount = 1;
  submit.pSignalSemaphores = &_hostReturned;
  _host.queueSubmit(_device.queue, 1, &submit, VK_NULL_HANDLE);
}

void HdWolfiVulkanHost::EndFrame(std::span<Image* const> images) {
  // A semaphore wait also orders every later submission on the host queue.
  const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.waitSemaphoreCount = 1;
  submit.pWaitSemaphores = &_hostReady;
  submit.pWaitDstStageMask = &stage;
  _host.queueSubmit(_device.queue, 1, &submit, VK_NULL_HANDLE);
  if (auto cmd = HdWolfiAcquireHgiVulkanCommands(_hgi)) HostBarrier(cmd, images, false);
}

void HdWolfiVulkanHost::WaitHostIdle() const { HdWolfiWaitHgiVulkan(_hgi); }

void HdWolfiVulkanHost::Acquire(VkCommandBuffer cmd, Image& image) const {
  const auto layout = image.HostLayout();
  auto& texture = image.Texture();
  if (layout == VK_IMAGE_LAYOUT_UNDEFINED) {
    texture.setImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
    return;
  }
  const auto barrier = Transfer(image._image, image._host.format, layout,
                                _context->graphicsQueueFamily(), false);
  _context->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                      nullptr, 1, &barrier);
  texture.setImageLayout(layout);
}

void HdWolfiVulkanHost::Release(VkCommandBuffer cmd, Image& image) const {
  const auto layout = image.HostLayout();
  if (layout == VK_IMAGE_LAYOUT_UNDEFINED) return;
  auto& texture = image.Texture();
  const auto& vk = _context->vk();
  std::array<VkImageMemoryBarrier, 2> barriers{};
  uint32_t count = 0;
  if (texture.vkLayout() != layout) {
    auto& transition = barriers[count++];
    transition.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    transition.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    transition.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    transition.oldLayout = texture.vkLayout();
    transition.newLayout = layout;
    transition.srcQueueFamilyIndex = transition.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    transition.image = image._image;
    transition.subresourceRange = {Aspect(image._host.format), 0, 1, 0, 1};
  }
  barriers[count++] =
      Transfer(image._image, image._host.format, layout, _context->graphicsQueueFamily(), true);
  // The release must follow the transition, so the two are separate barriers.
  for (uint32_t i = 0; i < count; ++i)
    vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            i + 1 < count ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
                                          : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                            0, 0, nullptr, 0, nullptr, 1, &barriers[i]);
  texture.setImageLayout(layout);
}

std::shared_ptr<HdWolfiVulkanHost::Image> HdWolfiVulkanHost::Image::Create(
    HdWolfiVulkanHost& host, const HgiTextureDesc& desc, VkFormat format,
    std::string& reason) {
#if defined(__linux__)
  if (!host._context) {
    reason = "WOLFI is not attached to the HgiVulkan host";
    return nullptr;
  }
  std::shared_ptr<Image> image(new Image);
  image->_hgi = host._hgi;
  image->_context = host._context;
  if (!HdWolfiCreateHgiVulkanImage(host._hgi, desc, &image->_host, &reason)) return nullptr;
  const auto reject = [&](const char* message) {
    reason = message;
    return std::shared_ptr<Image>{};  // The destructor releases partial results.
  };
  if (image->_host.format != format) return reject("host texture format differs from WOLFI's");

  const auto& context = *host._context;
  const auto& vk = context.vk();
  const auto device = context.device();
  VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
                                           nullptr, kMemoryHandle};
  VkImageCreateInfo create{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
  create.flags = image->_host.flags;
  create.imageType = VK_IMAGE_TYPE_2D;
  create.format = format;
  create.extent = image->_host.extent;
  create.mipLevels = create.arrayLayers = 1;
  create.samples = VK_SAMPLE_COUNT_1_BIT;
  create.tiling = VK_IMAGE_TILING_OPTIMAL;
  create.usage = image->_host.usage;
  create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  create.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (vk.vkCreateImage(device, &create, nullptr, &image->_image) != VK_SUCCESS)
    return reject("WOLFI image creation for the host texture failed");

  VkMemoryRequirements requirements{};
  vk.vkGetImageMemoryRequirements(device, image->_image, &requirements);
  const auto& memory = image->_host;
  if (!(requirements.memoryTypeBits & (1u << memory.memoryType)) ||
      memory.offset % requirements.alignment != 0 ||
      memory.offset + requirements.size > memory.memorySize)
    return reject("host texture memory does not fit WOLFI's image");

  hdWolfiInterop::OwnedFd fd;
  const VkMemoryGetFdInfoKHR get{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr,
                                 memory.memory, kMemoryHandle};
  if (host._device.getMemoryFd(host._device.device, &get, &fd.value) != VK_SUCCESS)
    return reject("host texture memory export failed");
  VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
  dedicated.image = image->_image;
  VkImportMemoryFdInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
                                 memory.dedicated ? &dedicated : nullptr, kMemoryHandle,
                                 fd.value};
  const VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import,
                                      memory.memorySize, memory.memoryType};
  if (vk.vkAllocateMemory(device, &allocate, nullptr, &image->_memory) != VK_SUCCESS)
    return reject("host texture memory import failed");
  fd.Transferred();  // A successful import owns the descriptor.
  if (vk.vkBindImageMemory(device, image->_image, image->_memory, memory.offset) !=
      VK_SUCCESS)
    return reject("binding host texture memory failed");
  image->_texture = std::make_unique<whzcore::Texture>(context, device, image->_image, format,
                                                       create.extent);
  return image;
#else
  reason = "Vulkan host sharing is implemented for Linux only";
  return nullptr;
#endif
}

HdWolfiVulkanHost::Image::~Image() {
  // WOLFI's frames that used the image have completed when the last reference drops.
  _texture.reset();
  if (_context) {
    const auto& vk = _context->vk();
    if (_image) vk.vkDestroyImage(_context->device(), _image, nullptr);
    if (_memory) vk.vkFreeMemory(_context->device(), _memory, nullptr);
  }
  // HgiVulkan defers destruction until the host's queued work is complete.
  if (_hgi && _host.texture) _hgi->DestroyTexture(&_host.texture);
}

VkImageLayout HdWolfiVulkanHost::Image::HostLayout() const {
  return HdWolfiGetHgiVulkanLayout(_host.texture);
}

PXR_NAMESPACE_CLOSE_SCOPE
