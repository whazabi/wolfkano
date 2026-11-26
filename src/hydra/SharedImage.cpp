#include "SharedImage.h"

#include <pxr/imaging/garch/glApi.h>
#if defined(__linux__)
#include <pxr/imaging/garch/glPlatformContext.h>
#endif

#if defined(__linux__)
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <cstring>

PXR_NAMESPACE_OPEN_SCOPE
namespace {
#if defined(__linux__)
bool HasInterop() {
  return glGetString && glGetString(GL_VERSION) && GARCH_GLAPI_HAS(EXT_memory_object) &&
         GARCH_GLAPI_HAS(EXT_memory_object_fd) && GARCH_GLAPI_HAS(EXT_semaphore) &&
         GARCH_GLAPI_HAS(EXT_semaphore_fd);
}

#endif
}  // namespace

const void* HdWolfiSharedImage::CurrentGLContext() {
#if defined(__linux__)
  return GarchGLPlatformContextState().context;
#else
  return nullptr;
#endif
}

bool HdWolfiSharedImage::HasCurrentGL() {
#if defined(__linux__)
  if (!CurrentGLContext()) return false;
#endif
  if (!glGetString) GarchGLApiLoad();
  return glGetString && glGetString(GL_VERSION);
}

bool HdWolfiSharedImage::MatchesCurrentGL(VkPhysicalDevice device,
                                          const VolkInstanceTable& vk) {
#if defined(__linux__)
  if (!HasCurrentGL() || !HasInterop()) return false;
  VkPhysicalDeviceIDProperties ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
  VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                         &ids};
  vk.vkGetPhysicalDeviceProperties2(device, &properties);
  std::array<GLubyte, GL_UUID_SIZE_EXT> uuid{};
  glGetUnsignedBytevEXT(GL_DRIVER_UUID_EXT, uuid.data());
  if (std::memcmp(uuid.data(), ids.driverUUID, uuid.size()) != 0) return false;
  GLint count = 0;
  glGetIntegerv(GL_NUM_DEVICE_UUIDS_EXT, &count);
  for (GLint i = 0; i < count; ++i) {
    glGetUnsignedBytei_vEXT(GL_DEVICE_UUID_EXT, i, uuid.data());
    if (std::memcmp(uuid.data(), ids.deviceUUID, uuid.size()) == 0) return true;
  }
#endif
  return false;
}

HdWolfiSharedImage::HdWolfiSharedImage(std::shared_ptr<whzcore::Context> context,
                                       const HgiTextureDesc& desc)
    : HgiTexture(desc), _context(std::move(context)) {}

std::shared_ptr<HdWolfiSharedImage> HdWolfiSharedImage::Create(
    const std::shared_ptr<whzcore::Context>& context, VkFormat format,
    VkImageUsageFlags usage, const HgiTextureDesc& desc, bool copyTarget) {
#if defined(__linux__)
  if ((!copyTarget && std::getenv("WOLFI_FORCE_GPU_COPY")) ||
      std::getenv("WOLFI_FORCE_STAGING") || !HasInterop() ||
      !GarchGLPlatformContextState().context ||
      !MatchesCurrentGL(context->physicalDevice().vkPhysicalDevice(),
                        context->instanceVk()))
    return {};
  const auto& vk = context->vk();
  const auto& instance = context->instanceVk();
  const auto device = context->device();
  const auto physical = context->physicalDevice().vkPhysicalDevice();
  if (!vk.vkGetMemoryFdKHR || !vk.vkGetSemaphoreFdKHR) return {};

  GLenum glFormat = 0;
  switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
      glFormat = GL_RGBA8;
      break;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
      glFormat = GL_RGBA16F;
      break;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
      glFormat = GL_RGBA32F;
      break;
    case VK_FORMAT_D32_SFLOAT:
      glFormat = GL_DEPTH_COMPONENT32F;
      break;
    default:
      return {};
  }

  constexpr auto memoryHandle = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
  constexpr auto semaphoreHandle = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
  VkPhysicalDeviceExternalSemaphoreInfo semaphoreQuery{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO, nullptr,
      semaphoreHandle};
  VkExternalSemaphoreProperties semaphoreProperties{
      VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
  instance.vkGetPhysicalDeviceExternalSemaphoreProperties(physical, &semaphoreQuery,
                                                          &semaphoreProperties);
  if (!(semaphoreProperties.externalSemaphoreFeatures &
        VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT))
    return {};

  GLint tilingCount = 0;
  glGetInternalformativ(GL_TEXTURE_2D, glFormat, GL_NUM_TILING_TYPES_EXT, 1,
                        &tilingCount);
  if (tilingCount <= 0) return {};
  std::vector<GLint> tilings(tilingCount);
  glGetInternalformativ(GL_TEXTURE_2D, glFormat, GL_TILING_TYPES_EXT, tilingCount,
                        tilings.data());
  const bool optimalAvailable =
      std::find(tilings.begin(), tilings.end(), GL_OPTIMAL_TILING_EXT) != tilings.end();
  const auto glTiling = copyTarget && !std::getenv("WOLFI_FORCE_GPU_COPY")
                            ? GL_LINEAR_TILING_EXT
                            : GL_OPTIMAL_TILING_EXT;
  if (glTiling == GL_OPTIMAL_TILING_EXT
          ? !optimalAvailable
          : std::find(tilings.begin(), tilings.end(), glTiling) == tilings.end())
    return {};
  const auto tiling = glTiling == GL_OPTIMAL_TILING_EXT ? VK_IMAGE_TILING_OPTIMAL
                                                        : VK_IMAGE_TILING_LINEAR;

  VkFormatProperties properties{};
  instance.vkGetPhysicalDeviceFormatProperties(physical, format, &properties);
  const auto features = tiling == VK_IMAGE_TILING_OPTIMAL
                            ? properties.optimalTilingFeatures
                            : properties.linearTilingFeatures;
  for (auto [feature, flag] :
       {std::pair{VK_FORMAT_FEATURE_TRANSFER_SRC_BIT, VK_IMAGE_USAGE_TRANSFER_SRC_BIT},
        std::pair{VK_FORMAT_FEATURE_TRANSFER_DST_BIT, VK_IMAGE_USAGE_TRANSFER_DST_BIT},
        std::pair{VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, VK_IMAGE_USAGE_SAMPLED_BIT},
        std::pair{VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT, VK_IMAGE_USAGE_STORAGE_BIT},
        std::pair{VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT,
                  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT},
        std::pair{VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT,
                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT}}) {
    if (features & feature) usage |= flag;
  }
  if (usage &
      (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))
    usage |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;

  VkPhysicalDeviceExternalImageFormatInfo externalQuery{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO, nullptr,
      memoryHandle};
  VkPhysicalDeviceImageFormatInfo2 query{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &externalQuery};
  query.format = format;
  query.type = VK_IMAGE_TYPE_2D;
  query.tiling = tiling;
  query.usage = usage;
  query.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
  VkExternalImageFormatProperties externalProperties{
      VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
  VkImageFormatProperties2 imageProperties{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
                                           &externalProperties};
  if (instance.vkGetPhysicalDeviceImageFormatProperties2(
          physical, &query, &imageProperties) != VK_SUCCESS ||
      !(externalProperties.externalMemoryProperties.externalMemoryFeatures &
        VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT))
    return {};

  auto shared =
      std::shared_ptr<HdWolfiSharedImage>(new HdWolfiSharedImage(context, desc));
  shared->_glContext = CurrentGLContext();
  VkExternalMemoryImageCreateInfo externalImage{
      VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr, memoryHandle};
  VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &externalImage};
  image.flags = query.flags;
  image.imageType = query.type;
  image.format = format;
  image.extent = {uint32_t(desc.dimensions[0]), uint32_t(desc.dimensions[1]), 1};
  image.mipLevels = image.arrayLayers = 1;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  image.tiling = query.tiling;
  image.usage = usage;
  if (vk.vkCreateImage(device, &image, nullptr, &shared->_image) != VK_SUCCESS) return {};

  VkMemoryRequirements requirements{};
  vk.vkGetImageMemoryRequirements(device, shared->_image, &requirements);
  VkPhysicalDeviceMemoryProperties memoryProperties{};
  instance.vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties);
  uint32_t type = 0;
  for (; type < memoryProperties.memoryTypeCount; ++type)
    if ((requirements.memoryTypeBits & (1u << type)) &&
        (memoryProperties.memoryTypes[type].propertyFlags &
         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
      break;
  if (type == memoryProperties.memoryTypeCount) return {};
  VkMemoryDedicatedAllocateInfo dedicated{
      VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
  dedicated.image = shared->_image;
  VkExportMemoryAllocateInfo exportMemory{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
                                          &dedicated, memoryHandle};
  VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exportMemory,
                                  requirements.size, type};
  if (vk.vkAllocateMemory(device, &allocation, nullptr, &shared->_memory) != VK_SUCCESS ||
      vk.vkBindImageMemory(device, shared->_image, shared->_memory, 0) != VK_SUCCESS)
    return {};

  int fd = -1;
  VkMemoryGetFdInfoKHR memoryFd{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr,
                                shared->_memory, memoryHandle};
  if (vk.vkGetMemoryFdKHR(device, &memoryFd, &fd) != VK_SUCCESS) return {};
  glCreateMemoryObjectsEXT(1, &shared->_glMemory);
  const GLint dedicatedMemory = GL_TRUE;
  glMemoryObjectParameterivEXT(shared->_glMemory, GL_DEDICATED_MEMORY_OBJECT_EXT,
                               &dedicatedMemory);
  glImportMemoryFdEXT(shared->_glMemory, requirements.size, GL_HANDLE_TYPE_OPAQUE_FD_EXT,
                      fd);
  if (glGetError() != GL_NO_ERROR) {
    close(fd);
    return {};
  }
  glCreateTextures(GL_TEXTURE_2D, 1, &shared->_glTexture);
  glTextureParameteri(shared->_glTexture, GL_TEXTURE_TILING_EXT, glTiling);
  glTextureStorageMem2DEXT(shared->_glTexture, 1, glFormat, desc.dimensions[0],
                           desc.dimensions[1], shared->_glMemory, 0);
  glTextureParameteri(shared->_glTexture, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTextureParameteri(shared->_glTexture, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  if (glGetError() != GL_NO_ERROR) return {};

  auto importSemaphore = [&](VkSemaphore& semaphore, GLuint& glSemaphore) {
    VkExportSemaphoreCreateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
                                           nullptr, semaphoreHandle};
    VkSemaphoreCreateInfo create{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &exportInfo};
    if (vk.vkCreateSemaphore(device, &create, nullptr, &semaphore) != VK_SUCCESS)
      return false;
    VkSemaphoreGetFdInfoKHR handle{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, nullptr,
                                   semaphore, semaphoreHandle};
    int semaphoreFd = -1;
    if (vk.vkGetSemaphoreFdKHR(device, &handle, &semaphoreFd) != VK_SUCCESS) return false;
    glGenSemaphoresEXT(1, &glSemaphore);
    glImportSemaphoreFdEXT(glSemaphore, GL_HANDLE_TYPE_OPAQUE_FD_EXT, semaphoreFd);
    if (glGetError() == GL_NO_ERROR) return true;
    close(semaphoreFd);
    return false;
  };
  if (!importSemaphore(shared->_ready, shared->_glReady) ||
      !importSemaphore(shared->_returned, shared->_glReturned))
    return {};
  shared->_texture = std::make_unique<whzcore::Texture>(*context, device, shared->_image,
                                                        format, image.extent);
  shared->_bytes = requirements.size;
  return shared;
#else
  return {};
#endif
}

HdWolfiSharedImage::~HdWolfiSharedImage() {
#if defined(__linux__)
  if (_glContext && CurrentGLContext() == _glContext) {
    if (_glTexture) glDeleteTextures(1, &_glTexture);
    if (_glMemory) glDeleteMemoryObjectsEXT(1, &_glMemory);
    if (_glReady) glDeleteSemaphoresEXT(1, &_glReady);
    if (_glReturned) glDeleteSemaphoresEXT(1, &_glReturned);
  }
#endif
  const auto& vk = _context->vk();
  auto device = _context->device();
  _texture.reset();
  if (_image) vk.vkDestroyImage(device, _image, nullptr);
  if (_memory) vk.vkFreeMemory(device, _memory, nullptr);
  if (_ready) vk.vkDestroySemaphore(device, _ready, nullptr);
  if (_returned) vk.vkDestroySemaphore(device, _returned, nullptr);
}

bool HdWolfiSharedImage::CanPresent() const {
#if defined(__linux__)
  return _usable && _glContext && CurrentGLContext() == _glContext;
#else
  return false;
#endif
}

bool HdWolfiSharedImage::WaitGL() {
  glGetError();
  const GLenum layout = GL_LAYOUT_GENERAL_EXT;
  glWaitSemaphoreEXT(_glReady, 0, nullptr, 1, &_glTexture, &layout);
  return _usable = glGetError() == GL_NO_ERROR;
}

bool HdWolfiSharedImage::ReleaseGL() {
  glGetError();
  const GLenum layout = GL_LAYOUT_GENERAL_EXT;
  glSignalSemaphoreEXT(_glReturned, 0, nullptr, 1, &_glTexture, &layout);
  _usable = glGetError() == GL_NO_ERROR;
  if (!_usable) glFinish();
  return _usable;
}
PXR_NAMESPACE_CLOSE_SCOPE
