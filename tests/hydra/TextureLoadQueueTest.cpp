#include <atomic>
#include <iostream>
#include <stdexcept>

#include "engine/TextureLoadQueue.h"

int main() {
  const auto mainThread = std::this_thread::get_id();
  std::atomic<bool> wrongThread = false;
  std::vector<int> seen(24);
  auto stats = whzengine::detail::RunTextureLoadQueue(
      24, 8, 6, [](size_t) { return size_t(2); },
      [&](size_t i) {
        if (std::this_thread::get_id() == mainThread) wrongThread = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(i % 3 + 1));
        return std::vector<int>{int(i)};
      },
      [&](size_t i, std::vector<int>&& data) {
        if (std::this_thread::get_id() != mainThread || data.front() != int(i))
          wrongThread = true;
        ++seen[i];
      });
  if (wrongThread || stats.peakWorkingBytes > 6) return 1;
  for (int n : seen)
    if (n != 1) return 1;
  stats = whzengine::detail::RunTextureLoadQueue(
      10, 4, 6, [](size_t i) { return size_t(i == 0 ? 10 : 2); },
      [](size_t i) { return i; }, [](size_t, size_t) {});
  if (stats.peakWorkingBytes != 10) return 1;
  int serial = 0;
  whzengine::detail::RunTextureLoadQueue(
      5, 0, 1, [](size_t) { return size_t(1); },
      [&](size_t i) {
        if (std::this_thread::get_id() != mainThread) wrongThread = true;
        return i;
      },
      [&](size_t, size_t) { ++serial; });
  if (serial != 5 || wrongThread) return 1;
  bool workerError = false, consumerError = false;
  try {
    whzengine::detail::RunTextureLoadQueue(
        20, 8, 2, [](size_t) { return size_t(1); },
        [](size_t i) {
          if (i == 3) throw std::runtime_error("decode");
          return i;
        },
        [](size_t, size_t) {});
  } catch (const std::runtime_error&) {
    workerError = true;
  }
  try {
    whzengine::detail::RunTextureLoadQueue(
        20, 8, 1, [](size_t) { return size_t(1); }, [](size_t i) { return i; },
        [](size_t, size_t) { throw std::runtime_error("upload"); });
  } catch (const std::runtime_error&) {
    consumerError = true;
  }
  if (!workerError || !consumerError) return 1;
  std::cout << "PASS: bounded decode queue, oversized requests, main-thread commits, "
               "serial fallback, cancellation/join\n";
}
