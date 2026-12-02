#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "Buffer.h"
#include "Utils.h"

namespace whzcore {

class Context;

class CommandQueueManager {
 public:
  explicit CommandQueueManager(
      const Context& ctx, VkDevice device, uint32_t count, uint32_t concurrentCmdCount,
      uint32_t queueFamIdx, VkQueue queue,
      VkCommandPoolCreateFlags flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
      const std::string& name = "");
  ~CommandQueueManager();

  void submit(const VkSubmitInfo* submitInfo);

  void disposeWhenSubmitCompletes(std::shared_ptr<Buffer> buffer);
  void disposeWhenSubmitCompletes(std::function<void()>&& deallocator);

  VkCommandBuffer startRecordCommands();
  void endRecordCommands(VkCommandBuffer commandBuffer);

  void goToNextCmdBuffer();

  bool hasPendingCommands() const;

  void waitForCompletion();

  void waitForAllCompletions();

  VkCommandBuffer getCmdBufferToBegin();

  void endCmdBuffer(VkCommandBuffer cmdBuffer);

  uint32_t queueFamilyIndex() const { return _queueFamilyIndex; }

  VkCommandBuffer getCmdBuffer();

 private:
  void deallocateResources();
  uint32_t _concurrentCommands = 1;
  uint32_t _queueFamilyIndex = 0;
  VkQueue _queue = VK_NULL_HANDLE;
  const VolkDeviceTable* _dispatch = nullptr;
  VkDevice _device = VK_NULL_HANDLE;
  VkCommandPool _commandPool = VK_NULL_HANDLE;
  std::vector<VkCommandBuffer> _commandBuffers;
  uint32_t _commandBufferCurrentIndex = 0;
  std::vector<VkFence> _fences;
  uint32_t _fenceCurrentIndex = 0;
  std::vector<bool> _isSubmitted;
  std::vector<std::vector<std::shared_ptr<Buffer>>> _bufferToDispose;
  std::vector<std::vector<std::function<void()>>> _deallocators;
};
}  // namespace whzcore