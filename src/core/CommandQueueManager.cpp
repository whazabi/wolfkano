#include "CommandQueueManager.h"

#include "Context.h"

namespace whzcore {
CommandQueueManager::CommandQueueManager(const Context& ctx, VkDevice device,
                                         uint32_t count, uint32_t concurrentCmdCount,
                                         uint32_t queueFamIdx, VkQueue queue,
                                         VkCommandPoolCreateFlags flags,
                                         const std::string& name)
    : _dispatch(&ctx.vk()),
      _concurrentCommands(concurrentCmdCount),
      _queueFamilyIndex(queueFamIdx),
      _queue(queue),
      _device(device) {
  _fences.reserve(_concurrentCommands);
  _isSubmitted.reserve(_concurrentCommands);
  _bufferToDispose.resize(_concurrentCommands);
  _deallocators.reserve(_concurrentCommands);

  const VkCommandPoolCreateInfo poolInfo = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .flags = flags,
      .queueFamilyIndex = _queueFamilyIndex,
  };
  VK_CHECK(_dispatch->vkCreateCommandPool(_device, &poolInfo, nullptr, &_commandPool));
  ctx.setVkObjectName(_commandPool, VK_OBJECT_TYPE_COMMAND_POOL, "Command pool: " + name);

  const VkCommandBufferAllocateInfo allocInfo = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .commandPool = _commandPool,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
      .commandBufferCount = 1,
  };
  for (size_t i = 0; i < count; ++i) {
    VkCommandBuffer cmdBuffer;
    VK_CHECK(_dispatch->vkAllocateCommandBuffers(_device, &allocInfo, &cmdBuffer));
    ctx.setVkObjectName(cmdBuffer, VK_OBJECT_TYPE_COMMAND_BUFFER,
                        "Command buffer: " + name + " [" + std::to_string(i) + "]");
    _commandBuffers.push_back(cmdBuffer);
  }

  for (size_t i = 0; i < _concurrentCommands; ++i) {
    VkFence fence;
    const VkFenceCreateInfo fenceInfo = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    VK_CHECK(_dispatch->vkCreateFence(_device, &fenceInfo, nullptr, &fence));
    _fences.push_back(std::move(fence));
    _isSubmitted.push_back(false);
  }
}

CommandQueueManager::~CommandQueueManager() {
  deallocateResources();

  for (size_t i = 0; i < _concurrentCommands; ++i) {
    _dispatch->vkDestroyFence(_device, _fences[i], nullptr);
  }

  for (size_t i = 0; i < _commandBuffers.size(); ++i) {
    _dispatch->vkFreeCommandBuffers(_device, _commandPool, 1, &_commandBuffers[i]);
  }

  _dispatch->vkDestroyCommandPool(_device, _commandPool, nullptr);
}

void CommandQueueManager::submit(const VkSubmitInfo* info) {
  VK_CHECK(_dispatch->vkResetFences(_device, 1, &_fences[_fenceCurrentIndex]));
  VK_CHECK(_dispatch->vkQueueSubmit(_queue, 1, info, _fences[_fenceCurrentIndex]));
  _isSubmitted[_fenceCurrentIndex] = true;
}

void CommandQueueManager::disposeWhenSubmitCompletes(std::shared_ptr<Buffer> buffer) {
  _bufferToDispose[_fenceCurrentIndex].push_back(std::move(buffer));
}

void CommandQueueManager::disposeWhenSubmitCompletes(
    std::function<void()>&& deallocator) {
  _deallocators[_fenceCurrentIndex].push_back(std::move(deallocator));
}

void CommandQueueManager::deallocateResources() {
  for (auto& deallocators : _deallocators) {
    for (auto& deallocator : deallocators) {
      deallocator();
    }
  }
}

bool CommandQueueManager::hasPendingCommands() const {
  return _dispatch->vkGetFenceStatus(_device, _fences[_fenceCurrentIndex]) != VK_SUCCESS;
}

VkCommandBuffer CommandQueueManager::startRecordCommands() {
  if (hasPendingCommands()) {
    VK_CHECK(_dispatch->vkWaitForFences(_device, 1, &_fences[_fenceCurrentIndex],
                                        VK_TRUE, UINT64_MAX));
  }
  VK_CHECK(
      _dispatch->vkResetCommandBuffer(_commandBuffers[_commandBufferCurrentIndex],
                                      VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT));

  const VkCommandBufferBeginInfo beginInfo = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };

  VK_CHECK(_dispatch->vkBeginCommandBuffer(_commandBuffers[_commandBufferCurrentIndex],
                                           &beginInfo));

  return _commandBuffers[_commandBufferCurrentIndex];
}

void CommandQueueManager::endRecordCommands(VkCommandBuffer commandBuffer) {
  VK_CHECK(_dispatch->vkEndCommandBuffer(commandBuffer));
}

void CommandQueueManager::goToNextCmdBuffer() {
  _commandBufferCurrentIndex =
      (_commandBufferCurrentIndex + 1) % static_cast<uint32_t>(_commandBuffers.size());
  _fenceCurrentIndex = (_fenceCurrentIndex + 1) % _concurrentCommands;
}

void CommandQueueManager::waitForCompletion() {
  if (!_isSubmitted[_fenceCurrentIndex]) {
    return;
  }

  const auto result = _dispatch->vkWaitForFences(_device, 1, &_fences[_fenceCurrentIndex],
                                                 true, UINT32_MAX);
  if (result == VK_TIMEOUT) {
    std::cerr << "Timeout! " << std::endl;
    _dispatch->vkDeviceWaitIdle(_device);
  }

  _isSubmitted[_fenceCurrentIndex] = false;
  _bufferToDispose[_fenceCurrentIndex].clear();
  deallocateResources();
}

void CommandQueueManager::waitForAllCompletions() {
  for (size_t i = 0; auto& fence : _fences) {
    VK_CHECK(_dispatch->vkWaitForFences(_device, 1, &fence, true, UINT32_MAX));
    VK_CHECK(_dispatch->vkResetFences(_device, 1, &fence));
    _isSubmitted[i++] = false;
  }
  _bufferToDispose.clear();
  deallocateResources();
}

VkCommandBuffer CommandQueueManager::getCmdBufferToBegin() {
  VK_CHECK(_dispatch->vkWaitForFences(_device, 1, &_fences[_fenceCurrentIndex], true,
                                      UINT32_MAX));
  VK_CHECK(
      _dispatch->vkResetCommandBuffer(_commandBuffers[_commandBufferCurrentIndex],
                                      VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT));

  const VkCommandBufferBeginInfo beginInfo = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
  };
  VK_CHECK(_dispatch->vkBeginCommandBuffer(_commandBuffers[_commandBufferCurrentIndex],
                                           &beginInfo));

  return _commandBuffers[_commandBufferCurrentIndex];
}

void CommandQueueManager::endCmdBuffer(VkCommandBuffer cmdBuffer) {
  VK_CHECK(_dispatch->vkEndCommandBuffer(cmdBuffer));
}

VkCommandBuffer CommandQueueManager::getCmdBuffer() {
  const VkCommandBufferAllocateInfo cmdBufferInfo = {
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .commandPool = _commandPool,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
      .commandBufferCount = 1,
  };
  VkCommandBuffer cmdBuffer = VK_NULL_HANDLE;
  VK_CHECK(_dispatch->vkAllocateCommandBuffers(_device, &cmdBufferInfo, &cmdBuffer));
  return cmdBuffer;
}

}  // namespace whzcore