#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace whzengine::detail {
struct TextureQueueStats {
  size_t peakWorkingBytes = 0;
  double decodeSpanMs = 0;
};

// Decode on workers; consume completed results on the calling (Hgi) thread.
// Reservations cover decoding and queued results until consumption finishes.
// Oversized requests run alone. Every exit cancels and joins all workers.
template <class Weight, class Decode, class Consume>
TextureQueueStats RunTextureLoadQueue(size_t count, size_t workerCount, size_t budget,
                                      Weight weight, Decode decode, Consume consume) {
  TextureQueueStats stats;
  const auto start = std::chrono::steady_clock::now();
  if (workerCount == 0) {
    for (size_t i = 0; i < count; ++i) {
      stats.peakWorkingBytes = std::max(stats.peakWorkingBytes, weight(i));
      consume(i, decode(i));
    }
    stats.decodeSpanMs = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    return stats;
  }
  using Result = std::invoke_result_t<Decode, size_t>;
  struct Ready {
    size_t index;
    Result pixels;
  };
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<Ready> ready;
  size_t next = 0, workingBytes = 0;
  bool cancelled = false;
  std::exception_ptr error;
  auto lastDecode = start;
  {
    std::vector<std::jthread> workers;
    struct Cancel {
      std::mutex& mutex;
      std::condition_variable& changed;
      bool& cancelled;
      ~Cancel() {
        {
          std::lock_guard lock(mutex);
          cancelled = true;
        }
        changed.notify_all();
      }
    } cancel{mutex, changed, cancelled};
    for (size_t worker = 0; worker < std::min(count, workerCount); ++worker)
      workers.emplace_back([&] {
        try {
          while (true) {
            size_t index;
            {
              std::unique_lock lock(mutex);
              changed.wait(lock, [&] {
                return cancelled || next == count || workingBytes == 0 ||
                       (workingBytes <= budget && weight(next) <= budget - workingBytes);
              });
              if (cancelled || next == count) return;
              index = next++;
              workingBytes += weight(index);
              stats.peakWorkingBytes = std::max(stats.peakWorkingBytes, workingBytes);
            }
            auto pixels = decode(index);
            {
              std::lock_guard lock(mutex);
              lastDecode = std::chrono::steady_clock::now();
              ready.push_back({index, std::move(pixels)});
            }
            changed.notify_all();
          }
        } catch (...) {
          {
            std::lock_guard lock(mutex);
            if (!error) error = std::current_exception();
            cancelled = true;
          }
          changed.notify_all();
        }
      });
    for (size_t complete = 0; complete < count; ++complete) {
      Ready item;
      {
        std::unique_lock lock(mutex);
        changed.wait(lock, [&] { return error || !ready.empty(); });
        if (error) std::rethrow_exception(error);
        item = std::move(ready.front());
        ready.pop_front();
      }
      consume(item.index, std::move(item.pixels));
      // Release the result before its memory reservation can be reused.
      item.pixels = Result();
      {
        std::lock_guard lock(mutex);
        workingBytes -= weight(item.index);
      }
      changed.notify_all();
    }
  }
  stats.decodeSpanMs =
      std::chrono::duration<double, std::milli>(lastDecode - start).count();
  return stats;
}
}  // namespace whzengine::detail
