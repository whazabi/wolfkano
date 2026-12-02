#pragma once

#include <pxr/imaging/hgi/texture.h>

#include <memory>
#include <span>
#include <string>

#include "core/Utils.h"

#include "HgiVulkanBridge.h"

namespace whzcore {
class Context;
class Texture;
}

PXR_NAMESPACE_OPEN_SCOPE

class Hgi;

// Links WOLFI's Vulkan device to an HgiVulkan host on the same GPU. WOLFI
// renders into host textures whose memory it imports, so the host samples
// the outputs without a copy or a CPU wait.
//
// Each frame hands the images over on the GPU:
//   host:  release to WOLFI, signal `returned`
//   WOLFI: wait `returned`, render, release to the host, signal `ready`
//   host:  wait `ready`, acquire
// The images stay in the layout the host tracks for them between frames.
class HdWolfiVulkanHost {
 public:
  // Null unless `hgi` is HgiVulkan and its device shares memory as file descriptors.
  static std::unique_ptr<HdWolfiVulkanHost> Create(Hgi* hgi);
  ~HdWolfiVulkanHost();

  // Selects WOLFI's physical device: true for the host's GPU and driver.
  bool MatchesDevice(VkPhysicalDevice device, const VolkInstanceTable& vk) const;
  // Connects WOLFI's device; false (with a reason) when they cannot share images.
  bool Attach(const std::shared_ptr<whzcore::Context>& context, std::string& reason);
  class Image;
  // Submits the host's release of `images`. WOLFI's next submission must wait
  // on ReturnedSemaphore().
  void BeginFrame(std::span<Image* const> images);
  // Makes the host's later work wait for WOLFI's submission, which signals
  // ReadySemaphore(), then records the host's acquire of `images`.
  void EndFrame(std::span<Image* const> images);
  VkSemaphore ReturnedSemaphore() const { return _returned; }
  VkSemaphore ReadySemaphore() const { return _ready; }

  // Waits for the host's queue, for copies outside the frame hand-off.
  void WaitHostIdle() const;

  // Records WOLFI's acquire of `image` from the host, in its host layout.
  void Acquire(VkCommandBuffer cmd, Image& image) const;
  // Records WOLFI's transition back to the host layout and its release.
  void Release(VkCommandBuffer cmd, Image& image) const;

 private:
  HdWolfiVulkanHost() = default;
  void HostBarrier(VkCommandBuffer cmd, std::span<Image* const> images, bool release) const;
  Hgi* _hgi = nullptr;
  HdWolfiHgiVulkanDevice _device;
  std::shared_ptr<whzcore::Context> _context;
  struct HostFunctions {
    PFN_vkCmdPipelineBarrier cmdPipelineBarrier = nullptr;
    PFN_vkQueueSubmit queueSubmit = nullptr;
    PFN_vkCreateSemaphore createSemaphore = nullptr;
    PFN_vkDestroySemaphore destroySemaphore = nullptr;
    PFN_vkImportSemaphoreFdKHR importSemaphoreFd = nullptr;
  } _host;
  // WOLFI's exported semaphores and the host's imports of the same payloads.
  VkSemaphore _returned = VK_NULL_HANDLE, _ready = VK_NULL_HANDLE;
  VkSemaphore _hostReturned = VK_NULL_HANDLE, _hostReady = VK_NULL_HANDLE;
};

// A host texture aliased by a WOLFI image.
class HdWolfiVulkanHost::Image {
 public:
  static std::shared_ptr<Image> Create(HdWolfiVulkanHost& host, const HgiTextureDesc& desc,
                                       VkFormat format, std::string& reason);
  ~Image();
  Image(const Image&) = delete;
  Image& operator=(const Image&) = delete;

  whzcore::Texture& Texture() const { return *_texture; }
  const HgiTextureHandle& HostTexture() const { return _host.texture; }
  // The layout the host tracks, which WOLFI restores after each frame.
  VkImageLayout HostLayout() const;

 private:
  Image() = default;
  Hgi* _hgi = nullptr;
  std::shared_ptr<whzcore::Context> _context;
  HdWolfiHgiVulkanImage _host;
  VkImage _image = VK_NULL_HANDLE;
  VkDeviceMemory _memory = VK_NULL_HANDLE;
  std::unique_ptr<whzcore::Texture> _texture;
  friend class HdWolfiVulkanHost;
};

PXR_NAMESPACE_CLOSE_SCOPE
