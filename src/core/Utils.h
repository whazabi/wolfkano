#pragma once

#ifdef _WIN32
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define NOMINMAX
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#elif defined(USE_X11)
#ifndef VK_USE_PLATFORM_XLIB_KHR
#define VK_USE_PLATFORM_XLIB_KHR
#endif
#elif defined(USE_WAYLAND)
#ifndef VK_USE_PLATFORM_WAYLAND_KHR
#define VK_USE_PLATFORM_WAYLAND_KHR
#endif
#endif

#include <cassert>
#include <filesystem>
#include <iostream>
#include <string>
#include <unordered_set>
#include <vector>

#define VK_NO_PROTOTYPES
#include <volk.h>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/glm.hpp>

#define ASSERT(expr, msg) \
  {                       \
    void(msg);            \
    assert(expr);         \
  }

#define VK_CHECK(func)                                                             \
  {                                                                                \
    const VkResult result = func;                                                  \
    if (result != VK_SUCCESS) {                                                    \
      std::cerr << "Error calling function " << #func << " at " << __FILE__ << ":" \
                << __LINE__ << ". Result is " << result << std::endl;              \
      assert(false);                                                               \
    }                                                                              \
  }

namespace utils {

std::filesystem::path getExecutablePath();
std::unordered_set<std::string> filterExtensions(
    std::vector<std::string> availableExtensions,
    std::vector<std::string> requestedExtensions);

VkImageViewType imageTypeToImageViewType(VkImageType imageType, VkImageCreateFlags flags,
                                         bool multiview);
uint32_t bytesPerPixel(VkFormat format);

int endsWith(const char* s, const char* suffix);

std::vector<char> readFile(const std::string& filePath, bool isBinary = false);

}  // namespace utils