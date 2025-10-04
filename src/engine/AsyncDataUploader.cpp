#include "AsyncDataUploader.h"

namespace whzengine {

template <typename T>
T& SharedQueue<T>::front() {
  std::unique_lock<std::mutex> lock(_mutex);
  while (_queue.empty()) {
    _condVar.wait(lock);
  }
  return _queue.front();
}

template <typename T>
void SharedQueue<T>::pop_front() {
  std::unique_lock<std::mutex> lock(_mutex);
  while (_queue.empty()) {
    _condVar.wait(lock);
  }
  _queue.pop_front();
}

template <typename T>
void SharedQueue<T>::push_back(const T& item) {
  std::unique_lock<std::mutex> lock(_mutex);
  _queue.push_back(item);
  lock.unlock();
  _condVar.notify_one();
}

template <typename T>
void SharedQueue<T>::push_back(T&& item) {
  std::unique_lock<std::mutex> lock(_mutex);
  _queue.push_back(std::move(item));
  lock.unlock();
  _condVar.notify_one();
}

template <typename T>
int SharedQueue<T>::size() {
  std::unique_lock<std::mutex> lock(_mutex);
  int size = _queue.size();
  lock.unlock();
  return size;
}

AsyncDataUploader::AsyncDataUploader(whzcore::Context& ctx,
                                     std::function<void(int, int)> textureReadyCallback)
    : _context(ctx),
      _transferManager(ctx.createTransferCommandQueue(
          1, 1, "secondary thread transfer command queue")),
      _graphicsManager(ctx.createGraphicsCommandQueue(
          1, 1, "secondary thread graphics command queue", 1)),
      _textureReadyCallback(textureReadyCallback) {}

AsyncDataUploader::~AsyncDataUploader() {
  _closeThreads = true;
  _textureUploadThread.join();
  _mipGenThread.join();

  for (auto& semaphore : _semaphores) {
    vkDestroySemaphore(_context.device(), semaphore, nullptr);
  }
}

void AsyncDataUploader::startProcessing() {
  _textureUploadThread = std::thread([this]() {
    while (!_closeThreads) {
      if (_textureLoadTasks.size() > 0) {
        std::cout << "BLUBB: upload thread" << std::this_thread::get_id() << "\n";
        auto textureLoadTask = _textureLoadTasks.front();
        _textureLoadTasks.pop_front();
        auto textureUploadStagingBuffer = _context.createStagingBuffer(
            textureLoadTask.texture->vkDeviceSize(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            "Async texture upload staging buffer");
        std::cout << "BLUBB: upload thread" << std::this_thread::get_id() << "\n";
        const auto cmdBuffer = _transferManager.getCmdBufferToBegin();

        textureLoadTask.texture->uploadOnly(cmdBuffer, textureUploadStagingBuffer.get(),
                                            textureLoadTask.data);
        textureLoadTask.texture->addReleaseBarrier(cmdBuffer,
                                                   _transferManager.queueFamilyIndex(),
                                                   _graphicsManager.queueFamilyIndex());
        _transferManager.endCmdBuffer(cmdBuffer);
        _transferManager.disposeWhenSubmitCompletes(
            std::move(textureUploadStagingBuffer));

        VkSemaphore graphicsSemaphore;
        const VkSemaphoreCreateInfo semaphoreInfo = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};

        VK_CHECK(vkCreateSemaphore(_context.device(), &semaphoreInfo, nullptr,
                                   &graphicsSemaphore));

        VkPipelineStageFlags flags = VK_PIPELINE_STAGE_TRANSFER_BIT;
        auto submitInfo =
            _context.swapchain()->createSubmitInfo(&cmdBuffer, &flags, false, false);
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores = &graphicsSemaphore;
        _transferManager.submit(&submitInfo);

        _mipGenerationTasks.push_back(
            {textureLoadTask.texture, graphicsSemaphore, textureLoadTask.index});
      }
    }
  });

  _mipGenThread = std::thread([this]() {
    while (!_closeThreads) {
      if (_mipGenerationTasks.size() > 0) {
        auto mipGenTask = _mipGenerationTasks.front();
        _mipGenerationTasks.pop_front();

        auto cmdBuffer = _graphicsManager.getCmdBufferToBegin();
        mipGenTask.texture->addAcquireBarrier(cmdBuffer,
                                              _transferManager.queueFamilyIndex(),
                                              _graphicsManager.queueFamilyIndex());
        mipGenTask.texture->generateMips(cmdBuffer);
        _graphicsManager.endCmdBuffer(cmdBuffer);

        VkPipelineStageFlags flags = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        auto submitInfo =
            _context.swapchain()->createSubmitInfo(&cmdBuffer, &flags, false, false);
        submitInfo.waitSemaphoreCount = 1;
        submitInfo.pWaitSemaphores = &mipGenTask.graphicsSemaphore;
        _graphicsManager.submit(&submitInfo);

        _semaphores.push_back(mipGenTask.graphicsSemaphore);

        _textureReadyCallback(mipGenTask.index, 0);
      }
    }
  });
}

void AsyncDataUploader::queueTextureUploadTasks(const TextureLoadTask& task) {
  std::cout << "BLUBB: queue task\n";
  _textureLoadTasks.push_back(task);
}

}  // namespace whzengine