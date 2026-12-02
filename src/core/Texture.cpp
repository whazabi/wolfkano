#include "Texture.h"

#include "Allocator.h"
#include "Context.h"
#include "Utils.h"

namespace whzcore {

Texture::Texture(const Context& ctx, VkImageType type, VkFormat format,
                 VkImageCreateFlags flags, VkImageUsageFlags usageFlags,
                 VkExtent3D extents, uint32_t numMipLevels, uint32_t numLayers,
                 VkMemoryPropertyFlags memoryFlags, bool genMips,
                 VkSampleCountFlagBits msaaSamples, const std::string& name,
                 bool multiView, VkImageTiling tiling)
    : _context(ctx),
      _vmaAllocator(ctx.memoryAllocator()),
      _usageFlags(usageFlags),
      _flags(flags),
      _type(type),
      _format(format),
      _extents(extents),
      _ownVkImage(true),
      _mipLevels(numMipLevels),
      _numLayers(numLayers),
      _multiView(multiView),
      _generateMips(genMips),
      _msaaSamples(msaaSamples),
      _imageTiling(tiling),
      _debugName(name) {
  ASSERT(_extents.width > 0 && _extents.height > 0, "Invalid texture extents");
  ASSERT(_mipLevels > 0, "Invalid mip levels");

  if (_generateMips) {
    _mipLevels = getMipLevelsCount(_extents.width, _extents.height);
  }

  ASSERT(!(_mipLevels > 1 && _msaaSamples != VK_SAMPLE_COUNT_1_BIT),
         "Multisampled images cannot have more than 1 mip level");

  const VkImageCreateInfo imageInfo = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .flags = _flags,
      .imageType = _type,
      .format = _format,
      .extent = _extents,
      .mipLevels = _mipLevels,
      .arrayLayers = _numLayers,
      .samples = _msaaSamples,
      .tiling = _imageTiling,
      .usage = _usageFlags,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
  };

  const VmaAllocationCreateInfo allocCreateInfo = {
      .flags = 0,
      .usage = memoryFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                   ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST
                   : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
      .priority = 1.0f,
  };

  VK_CHECK(vmaCreateImage(_vmaAllocator, &imageInfo, &allocCreateInfo, &_image,
                          &_vmaAllocation, nullptr));

  if (_vmaAllocation != nullptr) {
    VmaAllocationInfo allocationInfo;
    vmaGetAllocationInfo(_vmaAllocator, _vmaAllocation, &allocationInfo);
    _deviceSize = allocationInfo.size;
  }

  _context.setVkObjectName(_image, VK_OBJECT_TYPE_IMAGE, "Image: " + _debugName);

  const VkImageViewType imageViewType =
      utils::imageTypeToImageViewType(type, flags, multiView);

  _viewType = imageViewType;

  _imageView = createImageView(_context, _viewType, _format, _mipLevels,
                               _multiView ? VK_REMAINING_ARRAY_LAYERS : _numLayers,
                               _debugName);
}

Texture::Texture(const Context& ctx, VkDevice dev, VkImage img, VkFormat format,
                 VkExtent3D extents, uint32_t numLayers, bool multiView,
                 const std::string& name)
    : _context(ctx),
      _image(img),
      _format(format),
      _extents(extents),
      _numLayers(numLayers),
      _multiView(multiView),
      _ownVkImage(false),
      _debugName(name) {
  _context.setVkObjectName(_image, VK_OBJECT_TYPE_IMAGE, "Image: " + _debugName);

  _imageView = createImageView(
      _context, !multiView ? VK_IMAGE_VIEW_TYPE_2D : VK_IMAGE_VIEW_TYPE_2D_ARRAY, _format,
      1, _multiView ? VK_REMAINING_ARRAY_LAYERS : _numLayers, _debugName);
}

Texture::~Texture() {
  for (const auto& imageView : _layerViews)
    _context.vk().vkDestroyImageView(_context.device(), imageView.second, nullptr);
  for (const auto& imageView : _imageViewFramebuffers) {
    _context.vk().vkDestroyImageView(_context.device(), imageView.second, nullptr);
  }

  _context.vk().vkDestroyImageView(_context.device(), _imageView, nullptr);

  if (_ownVkImage) {
    vmaDestroyImage(_vmaAllocator, _image, _vmaAllocation);
  }
}

VkImageView Texture::vkLayerView(uint32_t layer) {
  ASSERT(_type == VK_IMAGE_TYPE_2D && layer < _numLayers, "Invalid 2D texture layer");
  if (auto it = _layerViews.find(layer); it != _layerViews.end()) return it->second;
  auto view = createImageView(_context, VK_IMAGE_VIEW_TYPE_2D, _format, 1, 1,
                              _debugName, layer);
  _layerViews.emplace(layer, view);
  return view;
}

VkImageView Texture::vkImageView(uint32_t mipLevel) {
  ASSERT(mipLevel == UINT32_MAX || mipLevel < _mipLevels, "Invalid mip level");

  if (mipLevel == UINT32_MAX) {
    return _imageView;
  }

  if (!_imageViewFramebuffers.contains(mipLevel)) {
    const VkImageViewType imageViewType =
        utils::imageTypeToImageViewType(_type, _flags, _multiView);

    _imageViewFramebuffers[mipLevel] =
        createImageView(_context, imageViewType, _format, 1, VK_REMAINING_ARRAY_LAYERS,
                        "Image View for Framebuffer: " + _debugName);
  }
  return _imageViewFramebuffers[mipLevel];
}

void Texture::uploadAndGenMips(VkCommandBuffer cmdBuffer, const Buffer* stagingBuffer,
                               const void* data) {
  uploadOnly(cmdBuffer, stagingBuffer, data);
  _context.beginDebugUtilsLabel(cmdBuffer,
                                "Transition to Shader_Read_Only & Generate mips",
                                {1.0f, 0.0f, 0.0f, 1.0f});
  generateMips(cmdBuffer);
  if (_layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    transitionImageLayout(cmdBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }

  _context.endDebugUtilsLabel(cmdBuffer);
}

void Texture::uploadOnly(VkCommandBuffer cmdBuffer, const Buffer* stagingBuffer,
                         const void* data, uint32_t layer) {
  _context.beginDebugUtilsLabel(cmdBuffer, "Upload Image", {1.0f, 0.0f, 0.0f, 1.0f});

  stagingBuffer->copyDataToBuffer(
      data, pixelSizeInBytes() * _extents.width * _extents.height * _extents.depth);

  if (_layout == VK_IMAGE_LAYOUT_UNDEFINED) {
    transitionImageLayout(cmdBuffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  }

  const VkImageAspectFlags aspectMask =
      isDepth() ? isStencil() ? VK_IMAGE_ASPECT_STENCIL_BIT | VK_IMAGE_ASPECT_DEPTH_BIT
                              : VK_IMAGE_ASPECT_DEPTH_BIT
                : VK_IMAGE_ASPECT_COLOR_BIT;

  const VkBufferImageCopy bufCopy = {
      .bufferOffset = 0,
      .imageSubresource = {.aspectMask = aspectMask,
                           .mipLevel = 0,
                           .baseArrayLayer = layer,
                           .layerCount = 1},
      .imageOffset = {.x = 0, .y = 0, .z = 0},
      .imageExtent = _extents,
  };

  _context.vk().vkCmdCopyBufferToImage(cmdBuffer, stagingBuffer->vkBuffer(), _image,
                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bufCopy);
  _context.endDebugUtilsLabel(cmdBuffer);
}

void Texture::addReleaseBarrier(VkCommandBuffer cmdBuffer, uint32_t srcQueueFamIdx,
                                uint32_t dstQueueFamIdx) {
  VkImageMemoryBarrier2 releaseBarrier = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
      .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
      .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
      .srcQueueFamilyIndex = srcQueueFamIdx,
      .dstQueueFamilyIndex = dstQueueFamIdx,
      .image = _image,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, _mipLevels, 0, 1},
  };

  VkDependencyInfo depInfo = {
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &releaseBarrier,
  };

  _context.vk().vkCmdPipelineBarrier2(cmdBuffer, &depInfo);
}

void Texture::addAcquireBarrier(VkCommandBuffer cmdBuffer, uint32_t srcQueueFamIdx,
                                uint32_t dstQueueFamIdx) {
  VkImageMemoryBarrier2 acquireBarrier = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
      .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT,
      .srcQueueFamilyIndex = srcQueueFamIdx,
      .dstQueueFamilyIndex = dstQueueFamIdx,
      .image = _image,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, _mipLevels, 0, 1},
  };

  VkDependencyInfo depInfo = {
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &acquireBarrier,
  };

  _context.vk().vkCmdPipelineBarrier2(cmdBuffer, &depInfo);
}

void Texture::transitionImageLayout(VkCommandBuffer cmdBuffer, VkImageLayout newLayout) {
  VkAccessFlags srcAccessMask = VK_ACCESS_NONE;
  VkAccessFlags dstAccessMask = VK_ACCESS_NONE;
  VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  VkPipelineStageFlags dstStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;

  constexpr VkPipelineStageFlags depthStageMask =
      0 | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;

  constexpr VkPipelineStageFlags sampledStageMask =
      0 | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
      VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;

  auto oldLayout = _layout;

  if (oldLayout == newLayout) {
    return;
  }

  switch (oldLayout) {
    case VK_IMAGE_LAYOUT_UNDEFINED:
      break;

    case VK_IMAGE_LAYOUT_GENERAL:
      srcStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
      srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
      break;

    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
      srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
      srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      break;

    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
      srcStage = depthStageMask;
      srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
      break;

    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
      srcStage = depthStageMask | sampledStageMask;
      break;

    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
      srcStage = sampledStageMask;
      break;

    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
      srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
      break;

    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
      srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
      srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      break;

    case VK_IMAGE_LAYOUT_PREINITIALIZED:
      srcStage = VK_PIPELINE_STAGE_HOST_BIT;
      srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
      break;

    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
      break;

    default:
      ASSERT(false, "Unknown image layout.");
      break;
  }

  switch (newLayout) {
    case VK_IMAGE_LAYOUT_GENERAL:
    case VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT:
      dstStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
      dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
      break;

    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
      dstStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
      dstAccessMask =
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      break;

    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
      dstStage = depthStageMask;
      dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                      VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
      break;

    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
      dstStage = depthStageMask | sampledStageMask;
      dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
      break;

    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
      dstStage = sampledStageMask;
      dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
      break;

    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
      dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
      dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      break;

    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
      dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
      dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      break;

    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
      // vkQueuePresentKHR performs automatic visibility operations
      break;

    default:
      ASSERT(false, "Unknown image layout.");
      break;
  }

  const VkImageAspectFlags aspectMask =
      isDepth() ? isStencil() ? VK_IMAGE_ASPECT_STENCIL_BIT | VK_IMAGE_ASPECT_DEPTH_BIT
                              : VK_IMAGE_ASPECT_DEPTH_BIT
                : VK_IMAGE_ASPECT_COLOR_BIT;

  const VkImageMemoryBarrier barrier = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
      .srcAccessMask = srcAccessMask,
      .dstAccessMask = dstAccessMask,
      .oldLayout = _layout,
      .newLayout = newLayout,
      .image = _image,
      .subresourceRange =
          {
              .aspectMask = aspectMask,
              .baseMipLevel = 0,
              .levelCount = _mipLevels,
              .baseArrayLayer = 0,
              .layerCount = _multiView ? VK_REMAINING_ARRAY_LAYERS : 1,
          },
  };

  _context.vk().vkCmdPipelineBarrier(cmdBuffer, srcStage, dstStage, 0, 0, nullptr, 0,
                                     nullptr, 1, &barrier);

  _layout = newLayout;
}

bool Texture::isDepth() const {
  return (_format == VK_FORMAT_D16_UNORM || _format == VK_FORMAT_D16_UNORM_S8_UINT ||
          _format == VK_FORMAT_D24_UNORM_S8_UINT || _format == VK_FORMAT_D32_SFLOAT ||
          _format == VK_FORMAT_D32_SFLOAT_S8_UINT ||
          _format == VK_FORMAT_X8_D24_UNORM_PACK32);
}

bool Texture::isStencil() const {
  return (_format == VK_FORMAT_S8_UINT || _format == VK_FORMAT_D16_UNORM_S8_UINT ||
          _format == VK_FORMAT_D24_UNORM_S8_UINT ||
          _format == VK_FORMAT_D32_SFLOAT_S8_UINT);
}

uint32_t Texture::pixelSizeInBytes() const { return utils::bytesPerPixel(_format); }

uint32_t Texture::getMipLevelsCount(uint32_t texWidth, uint32_t texHeight) const {
  return static_cast<uint32_t>(std::floor(std::log2(std::max(texWidth, texHeight)))) + 1;
}

void Texture::generateMips(VkCommandBuffer cmdBuffer) {
  if (!_generateMips) {
    return;
  }

  _context.beginDebugUtilsLabel(cmdBuffer, "Generate Mips", {0.0f, 1.0f, 0.0f, 1.0f});
  VkFormatProperties formatProps;
  _context.instanceVk().vkGetPhysicalDeviceFormatProperties(_context.physicalDevice().vkPhysicalDevice(),
                                      _format, &formatProps);

  ASSERT(formatProps.optimalTilingFeatures &
             VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT,
         "Device doesn't support linear bit, can't generate mips");

  const VkImageAspectFlags aspectMask =
      isDepth() ? isStencil() ? VK_IMAGE_ASPECT_STENCIL_BIT | VK_IMAGE_ASPECT_DEPTH_BIT
                              : VK_IMAGE_ASPECT_DEPTH_BIT
                : VK_IMAGE_ASPECT_COLOR_BIT;

  VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                  .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                  .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                                  .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                  .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                  .image = _image,
                                  .subresourceRange = {
                                      .aspectMask = aspectMask,
                                      .baseMipLevel = 0,
                                      .levelCount = 1,
                                      .baseArrayLayer = 0,
                                      .layerCount = 1,
                                  }};

  int32_t mipWidth = _extents.width;
  int32_t mipHeight = _extents.height;

  for (uint32_t i = 1; i <= _mipLevels; ++i) {
    barrier.subresourceRange.baseMipLevel = i - 1;
    _context.vk().vkCmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                       nullptr, 1, &barrier);

    if (i == _mipLevels) {
      break;
    }

    const int32_t newMipWidth = mipWidth > 1 ? mipWidth >> 1 : mipWidth;
    const int32_t newMipHeight = mipHeight > 1 ? mipHeight >> 1 : mipHeight;

    VkImageBlit blit{
        .srcSubresource =
            {
                .aspectMask = aspectMask,
                .mipLevel = i - 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        .srcOffsets = {{
                           0,
                           0,
                           0,
                       },
                       {
                           mipWidth,
                           mipHeight,
                           1,
                       }},
        .dstSubresource =
            {
                .aspectMask = aspectMask,
                .mipLevel = i,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        .dstOffsets = {{
                           0,
                           0,
                           0,
                       },
                       {
                           newMipWidth,
                           newMipHeight,
                           1,
                       }},
    };

    _context.vk().vkCmdBlitImage(cmdBuffer, _image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 _image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                                 VK_FILTER_LINEAR);

    mipWidth = newMipWidth;
    mipHeight = newMipHeight;
  }

  const VkImageMemoryBarrier finalBarrier = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
      .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
      .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
      .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
      .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = _image,
      .subresourceRange = {
          .aspectMask = aspectMask,
          .baseMipLevel = 0,
          .levelCount = VK_REMAINING_MIP_LEVELS,
          .baseArrayLayer = 0,
          .layerCount = 1,
      }};

  _context.vk().vkCmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                                     0, nullptr, 1, &finalBarrier);

  _layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  _context.endDebugUtilsLabel(cmdBuffer);
}

std::vector<std::shared_ptr<VkImageView>> Texture::generateViewForMips() {
  std::vector<std::shared_ptr<VkImageView>> output;
  output.reserve(_mipLevels);

  for (uint32_t i = 0; i < _mipLevels; ++i) {
    const VkImageAspectFlags aspectMask =
        isDepth() ? isStencil() ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
                                : VK_IMAGE_ASPECT_DEPTH_BIT
                  : VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageViewCreateInfo viewInfo = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = _image,
        .viewType = _viewType,
        .format = _format,
        .components =
            {
                .r = VK_COMPONENT_SWIZZLE_IDENTITY,
                .g = VK_COMPONENT_SWIZZLE_IDENTITY,
                .b = VK_COMPONENT_SWIZZLE_IDENTITY,
                .a = VK_COMPONENT_SWIZZLE_IDENTITY,
            },
        .subresourceRange =
            {
                .aspectMask = aspectMask,
                .baseMipLevel = i,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = _numLayers,
            },
    };

    output.emplace_back(new VkImageView(VK_NULL_HANDLE),
        [context = &_context](VkImageView* view) {
          if (*view) context->vk().vkDestroyImageView(context->device(), *view, nullptr);
          delete view;
        });

    VK_CHECK(_context.vk().vkCreateImageView(_context.device(), &viewInfo, nullptr,
                                             output.back().get()));
    _context.setVkObjectName(_imageView, VK_OBJECT_TYPE_IMAGE_VIEW, "Image view per mip");
  }

  return output;
}

VkImageView Texture::createImageView(const Context& ctx, VkImageViewType viewType,
                                     VkFormat format, uint32_t numMipLevels,
                                     uint32_t layers, const std::string& name,
                                     uint32_t firstLayer) {
  const VkImageAspectFlags aspectMask = isDepth()     ? VK_IMAGE_ASPECT_DEPTH_BIT
                                        : isStencil() ? VK_IMAGE_ASPECT_STENCIL_BIT
                                                      : VK_IMAGE_ASPECT_COLOR_BIT;
  const VkImageViewCreateInfo viewInfo = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .flags = VkImageViewCreateFlags(0),
      .image = _image,
      .viewType = viewType,
      .format = format,
      .components =
          {
              .r = VK_COMPONENT_SWIZZLE_IDENTITY,
              .g = VK_COMPONENT_SWIZZLE_IDENTITY,
              .b = VK_COMPONENT_SWIZZLE_IDENTITY,
              .a = VK_COMPONENT_SWIZZLE_IDENTITY,
          },
      .subresourceRange =
          {
              .aspectMask = aspectMask,
              .baseMipLevel = 0,
              .levelCount = numMipLevels,
              .baseArrayLayer = firstLayer,
              .layerCount = layers,
          },
  };

  VkImageView imageView = VK_NULL_HANDLE;
  VK_CHECK(
      _context.vk().vkCreateImageView(_context.device(), &viewInfo, nullptr, &imageView));
  ctx.setVkObjectName(imageView, VK_OBJECT_TYPE_IMAGE_VIEW, "Image view: " + name);

  return imageView;
}

}  // namespace whzcore
