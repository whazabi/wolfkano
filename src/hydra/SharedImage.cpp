#include "SharedImage.h"

#include <pxr/imaging/garch/glApi.h>

#include "GLContext.h"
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

class ExportedFd {
 public:
  ExportedFd() = default;
  ~ExportedFd() {
    if (value >= 0) close(value);
  }
  ExportedFd(const ExportedFd&) = delete;
  ExportedFd& operator=(const ExportedFd&) = delete;
  void Transferred() { value = -1; }
  int value = -1;
};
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
    const std::shared_ptr<whzcore::Context>& context,
    const std::shared_ptr<HdWolfiGLContext>& glContext, VkFormat format,
    VkImageUsageFlags usage, const HgiTextureDesc& desc, bool copyTarget,
    std::string& reason) {
#if defined(__linux__)
  const auto reject = [&](const char* message) {
    reason = message;
    return std::shared_ptr<HdWolfiSharedImage>{};
  };
  if (std::getenv("WOLFI_FORCE_STAGING")) return reject("staging forced");
  if (!copyTarget && std::getenv("WOLFI_FORCE_GPU_COPY"))
    return reject("GPU copy forced");
  if (!glContext || !glContext->IsCurrent()) return reject("no current OpenGL context");
  if (!HasInterop())
    return reject("OpenGL external memory or semaphore extensions unavailable");
  if (!MatchesCurrentGL(context->physicalDevice().vkPhysicalDevice(),
                        context->instanceVk()))
    return reject("Vulkan and OpenGL GPU or driver UUIDs differ");
  const auto& vk = context->vk();
  const auto& instance = context->instanceVk();
  const auto physical = context->physicalDevice().vkPhysicalDevice();
  if (!vk.vkGetMemoryFdKHR || !vk.vkGetSemaphoreFdKHR)
    return reject("Vulkan external file descriptor extensions unavailable");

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
      return reject("format unavailable for external sharing");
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
        VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT) ||
      !(semaphoreProperties.compatibleHandleTypes & semaphoreHandle))
    return reject("Vulkan cannot export opaque binary semaphores");

  GLint tilingCount = 0;
  glGetInternalformativ(GL_TEXTURE_2D, glFormat, GL_NUM_TILING_TYPES_EXT, 1,
                        &tilingCount);
  if (tilingCount <= 0) return reject("OpenGL reports no external tiling for the format");
  std::vector<GLint> tilings(tilingCount);
  glGetInternalformativ(GL_TEXTURE_2D, glFormat, GL_TILING_TYPES_EXT, tilingCount,
                        tilings.data());
  VkPhysicalDeviceExternalImageFormatInfo externalQuery{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO, nullptr,
      memoryHandle};
  VkPhysicalDeviceImageFormatInfo2 query{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &externalQuery};
  query.format = format;
  query.type = VK_IMAGE_TYPE_2D;
  query.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
  VkExternalImageFormatProperties externalProperties{
      VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
  VkImageFormatProperties2 imageProperties{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
                                           &externalProperties};
  VkFormatProperties properties{};
  instance.vkGetPhysicalDeviceFormatProperties(physical, format, &properties);
  reason = "no exportable tiling for the Vulkan image format and usage";
  for (GLint candidate : {GL_OPTIMAL_TILING_EXT, GL_LINEAR_TILING_EXT}) {
    if (std::find(tilings.begin(), tilings.end(), candidate) == tilings.end()) continue;
    query.tiling = candidate == GL_OPTIMAL_TILING_EXT ? VK_IMAGE_TILING_OPTIMAL
                                                      : VK_IMAGE_TILING_LINEAR;
    const auto features = query.tiling == VK_IMAGE_TILING_OPTIMAL
                              ? properties.optimalTilingFeatures
                              : properties.linearTilingFeatures;
    // glTextureStorageMem2DEXT requires the image usage implied by the GL format.
    query.usage = usage;
    for (auto [feature, flag] :
         {std::pair{VK_FORMAT_FEATURE_TRANSFER_SRC_BIT, VK_IMAGE_USAGE_TRANSFER_SRC_BIT},
          std::pair{VK_FORMAT_FEATURE_TRANSFER_DST_BIT, VK_IMAGE_USAGE_TRANSFER_DST_BIT},
          std::pair{VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, VK_IMAGE_USAGE_SAMPLED_BIT},
          std::pair{VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT, VK_IMAGE_USAGE_STORAGE_BIT},
          std::pair{VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT},
          std::pair{VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT,
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT}}) {
      if (features & feature) query.usage |= flag;
    }
    if (query.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                       VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))
      query.usage |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    if (instance.vkGetPhysicalDeviceImageFormatProperties2(
            physical, &query, &imageProperties) != VK_SUCCESS)
      continue;
    const auto& external = externalProperties.externalMemoryProperties;
    const auto& limits = imageProperties.imageFormatProperties;
    if ((external.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) &&
        (external.compatibleHandleTypes & memoryHandle) &&
        uint32_t(desc.dimensions[0]) <= limits.maxExtent.width &&
        uint32_t(desc.dimensions[1]) <= limits.maxExtent.height) {
      if (auto shared =
              Import(context, glContext, desc, query, glFormat, candidate, reason))
        return shared;
    }
  }
  return {};
#else
  reason = "external sharing unavailable on this platform";
  return {};
#endif
}

#if defined(__linux__)
std::shared_ptr<HdWolfiSharedImage> HdWolfiSharedImage::Import(
    const std::shared_ptr<whzcore::Context>& context,
    const std::shared_ptr<HdWolfiGLContext>& glContext, const HgiTextureDesc& desc,
    const VkPhysicalDeviceImageFormatInfo2& query, uint32_t glFormat, int glTiling,
    std::string& reason) {
  const auto reject = [&](const char* message) {
    reason = message;
    return std::shared_ptr<HdWolfiSharedImage>{};
  };
  constexpr auto memoryHandle = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
  constexpr auto semaphoreHandle = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
  const auto& vk = context->vk();
  const auto& instance = context->instanceVk();
  const auto device = context->device();
  const auto physical = context->physicalDevice().vkPhysicalDevice();
  auto shared =
      std::shared_ptr<HdWolfiSharedImage>(new HdWolfiSharedImage(context, desc));
  shared->_glContext = glContext;
  VkExternalMemoryImageCreateInfo externalImage{
      VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr, memoryHandle};
  VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &externalImage};
  image.flags = query.flags;
  image.imageType = query.type;
  image.format = query.format;
  image.extent = {uint32_t(desc.dimensions[0]), uint32_t(desc.dimensions[1]), 1};
  image.mipLevels = image.arrayLayers = 1;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  image.tiling = query.tiling;
  image.usage = query.usage;
  if (vk.vkCreateImage(device, &image, nullptr, &shared->_image) != VK_SUCCESS)
    return reject("Vulkan external image creation failed");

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
  if (type == memoryProperties.memoryTypeCount)
    return reject("no device-local exportable memory type");
  VkMemoryDedicatedAllocateInfo dedicated{
      VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
  dedicated.image = shared->_image;
  VkExportMemoryAllocateInfo exportMemory{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
                                          &dedicated, memoryHandle};
  VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exportMemory,
                                  requirements.size, type};
  if (vk.vkAllocateMemory(device, &allocation, nullptr, &shared->_memory) != VK_SUCCESS ||
      vk.vkBindImageMemory(device, shared->_image, shared->_memory, 0) != VK_SUCCESS)
    return reject("Vulkan dedicated external allocation failed");

  ExportedFd fd;
  VkMemoryGetFdInfoKHR memoryFd{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr,
                                shared->_memory, memoryHandle};
  if (vk.vkGetMemoryFdKHR(device, &memoryFd, &fd.value) != VK_SUCCESS)
    return reject("Vulkan memory export failed");
  if (std::getenv("WOLFI_TEST_FAIL_SHARED_IMPORT"))
    return reject("OpenGL memory import failure forced");
  glCreateMemoryObjectsEXT(1, &shared->_glMemory);
  const GLint dedicatedMemory = GL_TRUE;
  glMemoryObjectParameterivEXT(shared->_glMemory, GL_DEDICATED_MEMORY_OBJECT_EXT,
                               &dedicatedMemory);
  if (glGetError() != GL_NO_ERROR)
    return reject("OpenGL external memory object creation failed");
  glImportMemoryFdEXT(shared->_glMemory, requirements.size, GL_HANDLE_TYPE_OPAQUE_FD_EXT,
                      fd.value);
  if (glGetError() != GL_NO_ERROR) return reject("OpenGL memory import failed");
  fd.Transferred();
  glCreateTextures(GL_TEXTURE_2D, 1, &shared->_glTexture);
  glTextureParameteri(shared->_glTexture, GL_TEXTURE_TILING_EXT, glTiling);
  glTextureStorageMem2DEXT(shared->_glTexture, 1, glFormat, desc.dimensions[0],
                           desc.dimensions[1], shared->_glMemory, 0);
  glTextureParameteri(shared->_glTexture, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTextureParameteri(shared->_glTexture, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  if (glGetError() != GL_NO_ERROR)
    return reject("OpenGL external texture storage failed");

  auto importSemaphore = [&](VkSemaphore& semaphore, GLuint& glSemaphore) {
    VkExportSemaphoreCreateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
                                           nullptr, semaphoreHandle};
    VkSemaphoreCreateInfo create{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &exportInfo};
    if (vk.vkCreateSemaphore(device, &create, nullptr, &semaphore) != VK_SUCCESS)
      return false;
    VkSemaphoreGetFdInfoKHR handle{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, nullptr,
                                   semaphore, semaphoreHandle};
    ExportedFd semaphoreFd;
    if (vk.vkGetSemaphoreFdKHR(device, &handle, &semaphoreFd.value) != VK_SUCCESS)
      return false;
    glGenSemaphoresEXT(1, &glSemaphore);
    if (glGetError() != GL_NO_ERROR) return false;
    glImportSemaphoreFdEXT(glSemaphore, GL_HANDLE_TYPE_OPAQUE_FD_EXT, semaphoreFd.value);
    if (glGetError() != GL_NO_ERROR) return false;
    semaphoreFd.Transferred();
    return true;
  };
  if (!importSemaphore(shared->_ready, shared->_glReady) ||
      !importSemaphore(shared->_returned, shared->_glReturned))
    return reject("external binary semaphore export or import failed");
  shared->_texture = std::make_unique<whzcore::Texture>(*context, device, shared->_image,
                                                        query.format, image.extent);
  shared->_bytes = requirements.size;
  reason = glTiling == GL_OPTIMAL_TILING_EXT ? "optimal tiling" : "linear tiling";
  return shared;
}
#endif

HdWolfiSharedImage::~HdWolfiSharedImage() {
#if defined(__linux__)
  if (_glContext && (_glTexture || _glMemory || _glReady || _glReturned))
    _glContext->WithCurrent([&] {
      if (_glTexture) glDeleteTextures(1, &_glTexture);
      if (_glMemory) glDeleteMemoryObjectsEXT(1, &_glMemory);
      if (_glReady) glDeleteSemaphoresEXT(1, &_glReady);
      if (_glReturned) glDeleteSemaphoresEXT(1, &_glReturned);
    });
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
  return _state == State::Vulkan && _glContext->IsCurrent();
#else
  return false;
#endif
}

void HdWolfiSharedImage::ReleasedToGL() { _state = State::Released; }

bool HdWolfiSharedImage::WaitGL() {
  if (_state != State::Released) return false;
  if (std::getenv("WOLFI_TEST_FAIL_SHARED_WAIT")) {
    _state = State::Retired;
    return false;
  }
  glGetError();
  const GLenum layout = GL_LAYOUT_GENERAL_EXT;
  glWaitSemaphoreEXT(_glReady, 0, nullptr, 1, &_glTexture, &layout);
  _state = glGetError() == GL_NO_ERROR ? State::Sampling : State::Retired;
  return _state == State::Sampling;
}

bool HdWolfiSharedImage::ReleaseGL() {
  if (_state != State::Sampling) return false;
  glGetError();
  const GLenum layout = GL_LAYOUT_GENERAL_EXT;
  if (!std::getenv("WOLFI_TEST_FAIL_SHARED_SIGNAL")) {
    glSignalSemaphoreEXT(_glReturned, 0, nullptr, 1, &_glTexture, &layout);
    if (glGetError() == GL_NO_ERROR) {
      _state = State::Returning;
      return true;
    }
  }
  // There is no return signal to wait on. Complete any GL sampling before retiring.
  glFinish();
  _state = State::Retired;
  return false;
}

void HdWolfiSharedImage::Reacquired() { _state = State::Vulkan; }
PXR_NAMESPACE_CLOSE_SCOPE
