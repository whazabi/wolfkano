#include "Utils.h"

#include <algorithm>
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

}  // namespace utils