#pragma once

#include <string>
#include <unordered_map>

#include "Allocator.h"
#include "Utils.h"

namespace whzcore {

class Context;
class Texture;

class Buffer final {
 public:
  Buffer(const Buffer&) = delete;
  Buffer& operator=(const Buffer&) = delete;
  Buffer(Buffer&&) noexcept = default;
  Buffer& operator=(Buffer&&) noexcept = default;

  explicit Buffer(const Context* ctx, VmaAllocator vmaAllocator, VkDeviceSize size,
                  VkBufferUsageFlags usage, Buffer* actualBuffer,
                  const std::string& name = "");
  explicit Buffer(const Context* ctx, VmaAllocator vmaAllocator,
                  const VkBufferCreateInfo& createInfo,
                  const VmaAllocationCreateInfo& allocInfo, const std::string& name = "");

  ~Buffer();

  VkDeviceSize size() const { return _size; }
  void upload(VkDeviceSize offset = 0) const;

  void upload(VkDeviceSize offset, VkDeviceSize size) const;

  void uploadStagingBufferToGPU(const VkCommandBuffer& cmdBuffer, uint64_t srcOffset = 0,
                                uint64_t dstOffset = 0) const;

  void copyDataToBuffer(const void* data, size_t size) const;
  void* map() const;
  void invalidate(VkDeviceSize offset = 0, VkDeviceSize size = VK_WHOLE_SIZE) const;
  void unmap() const;

  VkBuffer vkBuffer() const { return _buffer; }

  VkDeviceAddress vkDeviceAddress() const;

  VkBufferView requestBufferView(VkFormat viewFormat);

 private:
  const Context* _context = nullptr;
  VmaAllocator _allocator;
  VkDeviceSize _size;
  VkBufferUsageFlags _usage;
  VmaAllocationCreateInfo _allocCreateInfo;
  VkBuffer _buffer = VK_NULL_HANDLE;
  Buffer* _actualBufferIfStaging = nullptr;
  VmaAllocation _allocation = nullptr;
  VmaAllocationInfo _allocationInfo = {};
  mutable VkDeviceAddress _bufferDeviceAddress = 0;
  mutable void* _mappedMemory = nullptr;
  std::unordered_map<VkFormat, VkBufferView> _bufferViews;
};

}  // namespace whzcore
