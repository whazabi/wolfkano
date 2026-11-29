#pragma once

#include <unordered_map>
#include <vector>

#include "Allocator.h"
#include "Buffer.h"
#include "Context.h"
#include "Utils.h"

namespace whzcore {

class Buffer;
class Context;

class Texture final {
 public:
  Texture(const Texture&) = delete;
  Texture& operator=(const Texture&) = delete;
  Texture(Texture&&) noexcept = default;
  Texture& operator=(Texture&&) noexcept = default;

  explicit Texture(const Context& ctx, VkImageType type, VkFormat format,
                   VkImageCreateFlags flags, VkImageUsageFlags usageFlags,
                   VkExtent3D extents, uint32_t numMipLevels, uint32_t numLayers,
                   VkMemoryPropertyFlags memoryFlags, bool genMips = false,
                   VkSampleCountFlagBits msaaSamples = VK_SAMPLE_COUNT_1_BIT,
                   const std::string& name = "", bool multiView = false,
                   VkImageTiling tiling = VK_IMAGE_TILING_OPTIMAL);

  explicit Texture(const Context& ctx, VkDevice dev, VkImage img, VkFormat format,
                   VkExtent3D extents, uint32_t numLayers = 1, bool multiView = false,
                   const std::string& name = "");

  ~Texture();

  VkFormat vkFormat() const { return _format; }

  VkImageView vkImageView(uint32_t mipLevel = UINT32_MAX);
  VkImageView vkLayerView(uint32_t layer);

  VkImage vkImage() const { return _image; }

  VkExtent3D vkExtents() const { return _extents; }

  VkImageLayout vkLayout() const { return _layout; }

  void setImageLayout(VkImageLayout layout) { _layout = layout; }

  VkDeviceSize vkDeviceSize() const { return _deviceSize; }

  void uploadAndGenMips(VkCommandBuffer cmdBuffer, const Buffer* stagingBuffer,
                        const void* data);

  void uploadOnly(VkCommandBuffer cmdBuffer, const Buffer* stagingBuffer, const void* data,
                  uint32_t layer = 0);

  void addReleaseBarrier(VkCommandBuffer cmdBuffer, uint32_t srcQueueFamIdx,
                         uint32_t dstQueueFamIdx);
  void addAcquireBarrier(VkCommandBuffer cmdBuffer, uint32_t srcQueueFamIdx,
                         uint32_t dstQueueFamIdx);
  void transitionImageLayout(VkCommandBuffer cmdBuffer, VkImageLayout newLayout);

  bool isDepth() const;

  bool isStencil() const;

  uint32_t pixelSizeInBytes() const;

  uint32_t numMipLevels() const { return _mipLevels; }
  uint32_t numLayers() const { return _numLayers; }

  void generateMips(VkCommandBuffer cmdBuffer);

  std::vector<std::shared_ptr<VkImageView>> generateViewForMips();

  VkSampleCountFlagBits VkSampleCount() const { return _msaaSamples; }

 private:
  uint32_t getMipLevelsCount(uint32_t texWidth, uint32_t texHeight) const;
  VkImageView createImageView(const Context& ctx, VkImageViewType viewType,
                              VkFormat format, uint32_t numMipLevels, uint32_t layers,
                              const std::string& name = "", uint32_t firstLayer = 0);

  const Context& _context;
  VmaAllocator _vmaAllocator = nullptr;
  VmaAllocation _vmaAllocation = nullptr;
  VkDeviceSize _deviceSize = 0;
  VkImageUsageFlags _usageFlags = 0;
  VkImageCreateFlags _flags = 0;
  VkImageType _type = VK_IMAGE_TYPE_2D;
  VkImage _image = VK_NULL_HANDLE;
  VkImageView _imageView = VK_NULL_HANDLE;
  std::unordered_map<uint32_t, VkImageView> _imageViewFramebuffers;
  std::unordered_map<uint32_t, VkImageView> _layerViews;
  VkFormat _format = VK_FORMAT_UNDEFINED;
  VkExtent3D _extents;
  VkImageLayout _layout = VK_IMAGE_LAYOUT_UNDEFINED;
  bool _ownVkImage = false;
  uint32_t _mipLevels = 1;
  uint32_t _numLayers = 1;
  bool _multiView = false;
  bool _generateMips = false;
  VkImageViewType _viewType;
  VkSampleCountFlagBits _msaaSamples = VK_SAMPLE_COUNT_1_BIT;
  VkImageTiling _imageTiling = VK_IMAGE_TILING_OPTIMAL;
  std::string _debugName;
};

}  // namespace whzcore
