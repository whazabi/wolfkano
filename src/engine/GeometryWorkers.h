#pragma once

#include <BS_thread_pool.hpp>
#include <algorithm>
#include <atomic>
#include <future>
#include <memory>
#include <vector>

namespace whzengine::detail {
// Invoked on the render thread. All jobs finish before their captures can expire.
class GeometryWorkers {
 public:
  explicit GeometryWorkers(size_t limit) : _limit(std::max<size_t>(1, limit)) {}

  template <class Function>
  void Run(size_t jobs, size_t corners, Function&& function) {
    const size_t workers = std::min(jobs, _limit);
    if (workers <= 1 || corners < 8192) {
      for (size_t i = 0; i < jobs; ++i) function(i);
      return;
    }
    if (!_pool) _pool = std::make_unique<BS::thread_pool<>>(_limit - 1);
    std::atomic<size_t> next{0};
    auto run = [&] {
      for (;;) {
        const size_t job = next.fetch_add(1, std::memory_order_relaxed);
        if (job >= jobs) return;
        function(job);
      }
    };
    std::vector<std::future<void>> futures;
    futures.reserve(workers - 1);
    try {
      for (size_t i = 1; i < workers; ++i) futures.push_back(_pool->submit_task(run));
      run();
      for (auto& future : futures) future.get();
    } catch (...) {
      _pool->wait();
      throw;
    }
  }

 private:
  size_t _limit;
  std::unique_ptr<BS::thread_pool<>> _pool;
};
}  // namespace whzengine::detail
