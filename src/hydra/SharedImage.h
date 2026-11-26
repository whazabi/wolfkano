#pragma once

#include <pxr/imaging/hgi/texture.h>

#include "core/Texture.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiSharedImage : public HgiTexture {
 public:
  static bool HasCurrentGL();
  static const void* CurrentGLContext();
  static bool MatchesCurrentGL(VkPhysicalDevice device, const VolkInstanceTable& vk);
  static std::shared_ptr<HdWolfiSharedImage> Create(
      const std::shared_ptr<whzcore::Context>& context, VkFormat format,
      VkImageUsageFlags usage, const HgiTextureDesc& desc, bool copyTarget = false);
  ~HdWolfiSharedImage() override;

  whzcore::Texture& Image() const { return *_texture; }
  VkSemaphore Ready() const { return _ready; }
  VkSemaphore Returned() const { return _returned; }
  bool CanPresent() const;
  bool WaitGL();
  bool ReleaseGL();
  bool IsUsable() const { return _usable; }
  size_t GetByteSizeOfResource() const override { return _bytes; }
  uint64_t GetRawResource() const override { return _glTexture; }
  HgiTextureUsage SubmitLayoutChange(HgiTextureUsage usage) override { return usage; }

 private:
  HdWolfiSharedImage(std::shared_ptr<whzcore::Context> context, const HgiTextureDesc& desc);
  std::shared_ptr<whzcore::Context> _context;
  std::unique_ptr<whzcore::Texture> _texture;
  VkImage _image = VK_NULL_HANDLE;
  VkDeviceMemory _memory = VK_NULL_HANDLE;
  VkSemaphore _ready = VK_NULL_HANDLE;
  VkSemaphore _returned = VK_NULL_HANDLE;
  size_t _bytes = 0;
  uint32_t _glTexture = 0, _glMemory = 0, _glReady = 0, _glReturned = 0;
  const void* _glContext = nullptr;
  bool _usable = true;
};

PXR_NAMESPACE_CLOSE_SCOPE
