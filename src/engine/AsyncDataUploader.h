#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

#include "core/CommandQueueManager.h"
#include "core/Context.h"
#include "core/Texture.h"
#include "core/Utils.h"
#include "TextureLoading.h"

namespace whzengine {

template <typename T>
class SharedQueue {
 public:
  SharedQueue() = default;
  ~SharedQueue() = default;

  T& front();
  void pop_front();

  void push_back(const T& item);
  void push_back(T&& item);

  int size();

 private:
  std::deque<T> _queue;
  std::mutex _mutex;
  std::condition_variable _condVar;
};

class AsyncDataUploader {
 public:
  AsyncDataUploader(whzcore::Context& ctx,
                    std::function<void(int, int)> textureReadyCallback);

  ~AsyncDataUploader();

  struct TextureLoadTask {
    whzcore::Texture* texture;
    DecodedImage pixels;
    int index;
  };

  struct TextureMipGenTask {
    whzcore::Texture* texture;
    VkSemaphore graphicsSemaphore;
    int index;
  };

  void startProcessing();

  void queueTextureUploadTasks(TextureLoadTask task);

 private:
  whzcore::Context& _context;
  whzcore::CommandQueueManager _transferManager;
  whzcore::CommandQueueManager _graphicsManager;

  SharedQueue<TextureLoadTask> _textureLoadTasks;
  SharedQueue<TextureMipGenTask> _mipGenerationTasks;

  std::function<void(int, int)> _textureReadyCallback;

  std::atomic_bool _closeThreads = false;
  std::thread _textureUploadThread;
  std::thread _mipGenThread;
  std::vector<VkSemaphore> _semaphores;
};

}  // namespace whzengine
