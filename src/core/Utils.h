#pragma once

#include <iostream>

#define VK_NO_PROTOTYPES
#include <volk.h>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/glm.hpp>

#define VK_CHECK(func)                                                             \
  {                                                                                \
    const VkResult result = func;                                                  \
    if (result != VK_SUCCESS) {                                                    \
      std::cerr << "Error calling function " << #func << " at " << __FILE__ << ":" \
                << __LINE__ << ". Result is " << result << std::endl;              \
      assert(false);                                                               \
    }                                                                              \
  }
