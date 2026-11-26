#pragma once

#include <pxr/imaging/hgi/texture.h>

#include "core/Texture.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiGLContext;

class HdWolfiSharedImage : public HgiTexture {
 public:
  static bool HasCurrentGL();
  static const void* CurrentGLContext();
  static bool MatchesCurrentGL(VkPhysicalDevice device, const VolkInstanceTable& vk);
  static std::shared_ptr<HdWolfiSharedImage> Create(
      const std::shared_ptr<whzcore::Context>& context,
      const std::shared_ptr<HdWolfiGLContext>& glContext, VkFormat format,
      VkImageUsageFlags usage, const HgiTextureDesc& desc, bool copyTarget,
      std::string& reason);
  ~HdWolfiSharedImage() override;

  whzcore::Texture& Image() const { return *_texture; }
  VkSemaphore Ready() const { return _ready; }
  VkSemaphore Returned() const { return _returned; }
  bool CanPresent() const;
  void ReleasedToGL();
  bool WaitGL();
  bool ReleaseGL();
  void Reacquired();
  bool IsUsable() const { return _state != State::Retired; }
  size_t GetByteSizeOfResource() const override { return _bytes; }
  uint64_t GetRawResource() const override { return _glTexture; }
  HgiTextureUsage SubmitLayoutChange(HgiTextureUsage usage) override { return usage; }

 private:
  enum class State { Vulkan, Released, Sampling, Returning, Retired };
  static std::shared_ptr<HdWolfiSharedImage> Import(
      const std::shared_ptr<whzcore::Context>& context,
      const std::shared_ptr<HdWolfiGLContext>& glContext, const HgiTextureDesc& desc,
      const VkPhysicalDeviceImageFormatInfo2& query, uint32_t glFormat, int glTiling,
      std::string& reason);
  HdWolfiSharedImage(std::shared_ptr<whzcore::Context> context,
                     const HgiTextureDesc& desc);
  std::shared_ptr<whzcore::Context> _context;
  std::unique_ptr<whzcore::Texture> _texture;
  VkImage _image = VK_NULL_HANDLE;
  VkDeviceMemory _memory = VK_NULL_HANDLE;
  VkSemaphore _ready = VK_NULL_HANDLE;
  VkSemaphore _returned = VK_NULL_HANDLE;
  size_t _bytes = 0;
  uint32_t _glTexture = 0, _glMemory = 0, _glReady = 0, _glReturned = 0;
  std::shared_ptr<HdWolfiGLContext> _glContext;
  State _state = State::Vulkan;
};

PXR_NAMESPACE_CLOSE_SCOPE
