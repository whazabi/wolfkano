#pragma once

#include <any>
#include <array>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <filesystem>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "CommandQueueManager.h"
#include "PhysicalDevice.h"
#include "Pipeline.h"
#include "ShaderModule.h"
#include "SlangInclude.h"
#include "Swapchain.h"
#include "Utils.h"

namespace whzcore {

class FrameBuffer;
class RenderPass;
class Sampler;
class Texture;

template <size_t CHAIN_SIZE = 10>
class VkFeatureChain {
 public:
  VkFeatureChain() = default;
  VkFeatureChain(const VkFeatureChain&) = delete;
  VkFeatureChain& operator=(const VkFeatureChain&) = delete;
  VkFeatureChain(VkFeatureChain&&) noexcept = default;
  VkFeatureChain& operator=(VkFeatureChain&&) noexcept = default;

  auto& push_back(auto nextChainStruct) {
    ASSERT(_currentIdx < CHAIN_SIZE, "Chain is full");
    _data[_currentIdx] = nextChainStruct;

    auto& next = std::any_cast<decltype(nextChainStruct)&>(_data[_currentIdx]);

    next.pNext = std::exchange(_firstNext, &next);
    ++_currentIdx;

    return next;
  }

  [[nodiscard]] void* firstNextPtr() const { return _firstNext; };

 private:
  std::array<std::any, CHAIN_SIZE> _data;
  VkBaseInStructure* _root = nullptr;
  int _currentIdx = 0;
  void* _firstNext = VK_NULL_HANDLE;
};

class Context final {
 public:
  Context(const Context&) = delete;
  Context& operator=(const Context&) = delete;
  Context(Context&&) noexcept = delete;
  Context& operator=(Context&&) noexcept = delete;

  explicit Context(void* window, const std::vector<std::string>& requestedLayers,
                   const std::vector<std::string>& requestedInstanceExts,
                   const std::vector<std::string>& requestedDeviceExts,
                   VkQueueFlags requestedQueueTypes, const std::string& name = "",
                   void* nativeDisplay = nullptr,
                   const std::function<bool(VkPhysicalDevice, const VolkInstanceTable&)>&
                       preferredDevice = {});

  ~Context();
  const VolkDeviceTable& vk() const { return _deviceDispatch; }
  const VolkInstanceTable& instanceVk() const { return _instanceDispatch; }
  uint32_t graphicsQueueFamily() const { return _graphicsQueueFamily; }
  bool drawIndirectCountEnabled() const { return _drawIndirectCountEnabled; }

  static bool _enableMultiViewFlag;
  static void enableDefaultFeatures();
  static void enableMultiView();

  static void enableBufferDeviceAddressFeature();

  static void enableSwapchainMaintenance1Feature();

  static bool isMultiviewEnabled();

  static void enableFragmentDensityMapFeatures();

  static void enableFragmentDensityMapOffsetFeatures();
  static void enableIndirectRenderingFeature();
  static void enableSynchronization2Feature();

  void createSwapchain(VkFormat format, VkColorSpaceKHR colorSpace,
                       VkPresentModeKHR presentMode, const VkExtent2D& extent);

  VkDevice device() const { return _device; }
  const PhysicalDevice& physicalDevice() const { return _physicalDevice; }

  [[nodiscard]] inline VmaAllocator memoryAllocator() const { return _allocator; }

  Swapchain* swapchain() const;

  VkQueue graphicsQueue(int idx = 0) const { return _gfxQueues[idx]; }

  std::shared_ptr<Buffer> createBuffer(size_t size, VkBufferUsageFlags flags,
                                       VmaMemoryUsage memoryUsage,
                                       const std::string& name = "") const;

  std::shared_ptr<Buffer> createPersistentBuffer(size_t size, VkBufferUsageFlags flags,
                                                 const std::string& name = "") const;
  std::shared_ptr<Buffer> createReadbackBuffer(size_t size, VkBufferUsageFlags flags,
                                               const std::string& name = "") const;

  std::shared_ptr<Buffer> createStagingBuffer(VkDeviceSize size, VkBufferUsageFlags flags,
                                              const std::string& name = "") const;

  std::shared_ptr<Buffer> createStagingBuffer(VkDeviceSize size, VkBufferUsageFlags flags,
                                              Buffer* actualBuffer,
                                              const std::string& name = "") const;

  void uploadToGPUBuffer(CommandQueueManager& cmdManager, VkCommandBuffer commandBuffer,
                         Buffer* gpuBuffer, const void* data, long totalSize,
                         uint64_t gpuBufferOffset = 0) const;

  CommandQueueManager createGraphicsCommandQueue(uint32_t count,
                                                 uint32_t concurrentNumCmds,
                                                 const std::string& name = "",
                                                 int graphicsQueueIdx = -1);

  CommandQueueManager createTransferCommandQueue(uint32_t count,
                                                 uint32_t concurrentNumCmds,
                                                 const std::string& name = "",
                                                 int transferQueueIdx = -1);

  std::shared_ptr<RenderPass> createRenderPass(
      const std::vector<std::shared_ptr<Texture>>& attachments,
      const std::vector<VkAttachmentLoadOp>& loadOp,
      const std::vector<VkAttachmentStoreOp>& storeOp,
      const std::vector<VkImageLayout>& layout, VkPipelineBindPoint bindPoint,
      const std::vector<std::shared_ptr<Texture>>& resolveAttachments = {},
      const std::string& name = "") const;

  std::unique_ptr<FrameBuffer> createFramebuffer(
      VkRenderPass renderPass,
      const std::vector<std::shared_ptr<Texture>>& colorAttachments,
      std::shared_ptr<Texture> depthAttachment,
      std::shared_ptr<Texture> stencilAttachment, const std::string& name = "") const;

  std::shared_ptr<ShaderModule> createShaderModule(const std::string& filePath,
                                                   VkShaderStageFlagBits stages,
                                                   const std::string& entryPoint);
  // From SPIR-V produced by a ShaderCompiler (generated material shaders).
  std::shared_ptr<ShaderModule> createShaderModule(std::span<const uint32_t> spirv,
                                                   VkShaderStageFlagBits stages,
                                                   const std::string& entryPoint) const;

  std::shared_ptr<Texture> createTexture(
      VkImageType type, VkFormat format, VkImageCreateFlags createFlags,
      VkImageUsageFlags usageFlags, VkExtent3D extents, uint32_t numMipLevels,
      uint32_t layerCount, VkMemoryPropertyFlags memoryFlags, bool generateMips = false,
      VkSampleCountFlagBits msaaSamples = VK_SAMPLE_COUNT_1_BIT,
      const std::string& name = "") const;

  std::shared_ptr<Sampler> createSampler(VkFilter minFilter, VkFilter magFilter,
                                         VkSamplerAddressMode addressModeU,
                                         VkSamplerAddressMode addressModeV,
                                         VkSamplerAddressMode addressModeW, float maxLod,
                                         const std::string& name = "") const;

  std::shared_ptr<Sampler> createSampler(VkFilter minFilter, VkFilter magFilter,
                                         VkSamplerAddressMode addressModeU,
                                         VkSamplerAddressMode addressModeV,
                                         VkSamplerAddressMode addressModeW, float maxLod,
                                         bool compareEnable, VkCompareOp compareOp,
                                         const std::string& name = "") const;

  std::shared_ptr<Pipeline> createGraphicsPipeline(
      const Pipeline::GraphicsPipelineDescriptor& desc,
      const std::string& name = "") const;
  std::shared_ptr<Pipeline> createComputePipeline(
      const Pipeline::ComputePipelineDescriptor& desc,
      const std::string& name = "") const;

  // Used for every pipeline this context creates. Vulkan synchronizes access
  // to it, so worker threads may create pipelines concurrently.
  VkPipelineCache pipelineCache() const { return _pipelineCache; }
  // Seeds the cache from a file written by savePipelineCache. Data from
  // another driver, device or cache version is ignored. Call before other
  // threads create pipelines. Returns whether the file's data was used.
  bool loadPipelineCache(const std::filesystem::path& file);
  // Writes the cache, e.g. at shutdown. Returns false on I/O errors.
  bool savePipelineCache(const std::filesystem::path& file) const;

  template <typename T>
  void setVkObjectName(T handle, VkObjectType type, const std::string& name) const {
    (void)handle;
    (void)type;
    (void)name;
  }

  void beginDebugUtilsLabel(VkCommandBuffer cmdBuffer, const std::string& name,
                            const glm::vec4& color) const;

  void endDebugUtilsLabel(VkCommandBuffer cmdBuffer) const;

  void createMemoryAllocator();

 private:
  void destroyVulkan();

  [[nodiscard]] static std::vector<std::string> enumerateInstanceLayers(
      bool print = false);

  [[nodiscard]] std::vector<std::string> enumerateInstanceExtensions(bool print = false);

  [[nodiscard]] std::vector<PhysicalDevice> enumerateRenderDevices(
      const std::vector<std::string>& requestedExts, bool print = false) const;

  [[nodiscard]] PhysicalDevice chooseRenderDevice(
      std::vector<PhysicalDevice>&& devices,
      const std::vector<std::string>& requestedExts) const;

  const VkApplicationInfo _applicationInfo = {
      .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
      .pApplicationName = "Whazabi Engine",
      .applicationVersion = VK_MAKE_VERSION(0, 0, 1),
      .apiVersion = VK_API_VERSION_1_4,
  };
  uint32_t _graphicsQueueFamily = 0;
  bool _drawIndirectCountEnabled = false;
  VolkDeviceTable _deviceDispatch{};
  VolkInstanceTable _instanceDispatch{};
  VkInstance _instance = VK_NULL_HANDLE;
  PhysicalDevice _physicalDevice;
  VkDevice _device = VK_NULL_HANDLE;
  VmaAllocator _allocator = nullptr;
  VkPipelineCache _pipelineCache = VK_NULL_HANDLE;
  VkSurfaceKHR _surface = VK_NULL_HANDLE;
  Slang::ComPtr<slang::IGlobalSession> _slangGlobalSession;
  std::map<std::string, Slang::ComPtr<slang::ISession>> _slangSessions;
  std::mutex _slangMutex;

  VkQueue _presentQueue = VK_NULL_HANDLE;
  std::vector<VkQueue> _gfxQueues;
  std::vector<VkQueue> _compQueues;
  std::vector<VkQueue> _transferQueues;
  std::vector<VkQueue> _sparseQueues;

  std::unique_ptr<Swapchain> _swapchain;
  std::unordered_set<std::string> _enabledLayers;
  std::unordered_set<std::string> _enabledInstanceExtensions;

  static VkPhysicalDeviceFeatures _physicalDeviceFeatures;
  static VkPhysicalDeviceVulkan11Features _enable11Features;
  static VkPhysicalDeviceVulkan12Features _enable12Features;
  static VkPhysicalDeviceVulkan13Features _enable13Features;
  static VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR _swapchainMaintenance1Features;

  static VkPhysicalDeviceAccelerationStructureFeaturesKHR _accelStructFeatures;
  static VkPhysicalDeviceRayTracingPipelineFeaturesKHR _rayTracingPipelineFeatures;
  static VkPhysicalDeviceRayQueryFeaturesKHR _rayQueryFeatures;
  static VkPhysicalDeviceMultiviewFeatures _multiviewFeatures;
  static VkPhysicalDeviceFragmentDensityMapFeaturesEXT _fragmentDensityMapFeatures;
  static VkPhysicalDeviceFragmentDensityMapOffsetFeaturesQCOM
      _fragmentDensityMapOffsetFeatures;
};
}  // namespace whzcore
