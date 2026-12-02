#include "Buffer.h"

#include <cstring>
#include <string>

#include "Allocator.h"
#include "Context.h"

namespace whzcore {

Buffer::Buffer(const Context* ctx, VmaAllocator vmaAllocator, VkDeviceSize size,
               VkBufferUsageFlags usage, Buffer* actualBuffer, const std::string& name)
    : _context(ctx),
      _allocator(vmaAllocator),
      _size(size),
      _actualBufferIfStaging(actualBuffer) {
  ASSERT(_actualBufferIfStaging, "Actual buffer must be provided for staging buffers");
  ASSERT(_actualBufferIfStaging->_usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT,
         "Actual buffer must be dst buffer in case of staging buffers");
  ASSERT(_actualBufferIfStaging->_allocCreateInfo.usage == VMA_MEMORY_USAGE_GPU_ONLY,
         "Actual buffer must be GPU only");

  VkBufferCreateInfo createInfo = {
      .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
      .pNext = nullptr,
      .flags = {},
      .size = _size,
      .usage = usage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .queueFamilyIndexCount = {},
      .pQueueFamilyIndices = {},
  };

  _allocCreateInfo = {VMA_ALLOCATION_CREATE_MAPPED_BIT, VMA_MEMORY_USAGE_CPU_ONLY};

  VK_CHECK(vmaCreateBuffer(_allocator, &createInfo, &_allocCreateInfo, &_buffer,
                           &_allocation, nullptr));
  vmaGetAllocationInfo(_allocator, _allocation, &_allocationInfo);

  _context->setVkObjectName(_buffer, VK_OBJECT_TYPE_BUFFER, "Staging Buffer: " + name);
}

Buffer::Buffer(const Context* ctx, VmaAllocator vmaAllocator,
               const VkBufferCreateInfo& createInfo,
               const VmaAllocationCreateInfo& allocInfo, const std::string& name)
    : _context(ctx),
      _allocator(vmaAllocator),
      _size(createInfo.size),
      _usage(createInfo.usage),
      _allocCreateInfo(allocInfo) {
  VK_CHECK(vmaCreateBuffer(_allocator, &createInfo, &_allocCreateInfo, &_buffer,
                           &_allocation, nullptr));
  vmaGetAllocationInfo(_allocator, _allocation, &_allocationInfo);
  _context->setVkObjectName(_buffer, VK_OBJECT_TYPE_BUFFER, "Buffer: " + name);
}

Buffer::~Buffer() {
  if (_mappedMemory) {
    vmaUnmapMemory(_allocator, _allocation);
  }

  for (auto& [bufferViewFormat, bufferView] : _bufferViews) {
    _context->vk().vkDestroyBufferView(_context->device(), bufferView, nullptr);
  }

  vmaDestroyBuffer(_allocator, _buffer, _allocation);
}

void Buffer::upload(VkDeviceSize offset) const { upload(offset, _size); }

void Buffer::upload(VkDeviceSize offset, VkDeviceSize size) const {
  VK_CHECK(vmaFlushAllocation(_allocator, _allocation, offset, size));
}

void Buffer::uploadStagingBufferToGPU(const VkCommandBuffer& cmdBuffer,
                                      uint64_t srcOffset, uint64_t dstOffset) const {
  VkBufferCopy region{.srcOffset = srcOffset, .dstOffset = dstOffset, .size = _size};
  ASSERT(_actualBufferIfStaging != nullptr,
         "_actualBufferIfStaging must be set in case of staging");
  _context->vk().vkCmdCopyBuffer(cmdBuffer, vkBuffer(),
                                 _actualBufferIfStaging->vkBuffer(), 1, &region);
}

void Buffer::copyDataToBuffer(const void* data, size_t size) const {
  memcpy(map(), data, size);
}

void* Buffer::map() const {
  if (!_mappedMemory) {
    VK_CHECK(vmaMapMemory(_allocator, _allocation, &_mappedMemory));
  }
  return _mappedMemory;
}

void Buffer::invalidate(VkDeviceSize offset, VkDeviceSize size) const {
  VK_CHECK(vmaInvalidateAllocation(_allocator, _allocation, offset, size));
}

void Buffer::unmap() const {
  if (_mappedMemory) {
    vmaUnmapMemory(_allocator, _allocation);
    _mappedMemory = nullptr;
  }
}

VkDeviceAddress Buffer::vkDeviceAddress() const {
  if (_actualBufferIfStaging) {
    return _actualBufferIfStaging->vkDeviceAddress();
  }
#if defined(VK_KHR_buffer_device_address)
  if (!_bufferDeviceAddress) {
    const VkBufferDeviceAddressInfo bdAddressInfo = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = _buffer};
    _bufferDeviceAddress =
        _context->vk().vkGetBufferDeviceAddress(_context->device(), &bdAddressInfo);
  }
  return _bufferDeviceAddress;
#else
  return 0;
#endif
}

VkBufferView Buffer::requestBufferView(VkFormat viewFormat) {
  auto it = _bufferViews.find(viewFormat);
  if (it != _bufferViews.end()) {
    return it->second;
  }

  VkBufferViewCreateInfo createInfo = {.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO,
                                       .flags = 0,
                                       .buffer = vkBuffer(),
                                       .format = viewFormat,
                                       .offset = 0,
                                       .range = _size};

  VkBufferView bufferView;
  VK_CHECK(_context->vk().vkCreateBufferView(_context->device(), &createInfo, nullptr,
                                             &bufferView));
  _bufferViews[viewFormat] = bufferView;
  return bufferView;
}

}  // namespace whzcore
