#include "Utils.h"

#include <algorithm>
#include <cassert>
#include <iterator>
#include <string>
#include <unordered_set>
#include <vector>

namespace utils {

std::unordered_set<std::string> filterExtensions(
    std::vector<std::string> availableExtensions,
    std::vector<std::string> requestedExtensions) {
  std::sort(availableExtensions.begin(), availableExtensions.end());
  std::sort(requestedExtensions.begin(), requestedExtensions.end());
  std::vector<std::string> result;
  std::set_intersection(availableExtensions.begin(), availableExtensions.end(),
                        requestedExtensions.begin(), requestedExtensions.end(),
                        std::back_inserter(result));
  return std::unordered_set<std::string>(result.begin(), result.end());
}

VkImageViewType imageTypeToImageViewType(VkImageType imageType, VkImageCreateFlags flags,
                                         bool multiView) {
  switch (imageType) {
    case VK_IMAGE_TYPE_1D:
      return multiView ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
    case VK_IMAGE_TYPE_2D:
      if (flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) {
        return VK_IMAGE_VIEW_TYPE_CUBE;
      }
      return multiView ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    case VK_IMAGE_TYPE_3D:
      return VK_IMAGE_VIEW_TYPE_3D;
    case VK_IMAGE_TYPE_MAX_ENUM:
      return VK_IMAGE_VIEW_TYPE_MAX_ENUM;
    default:
      break;
  }
  assert(false);
  return VK_IMAGE_VIEW_TYPE_2D;
}

}  // namespace utils