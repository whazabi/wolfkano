#pragma once

#include <memory>
#include <vector>

#include "BS_thread_pool.hpp"
#include "Model.h"

namespace whzengine {

class GLTFLoader {
 public:
  GLTFLoader() = default;
  ~GLTFLoader() = default;

  std::shared_ptr<Model> load(const std::vector<char>& buffer);
  std::shared_ptr<Model> load(const std::string& filePath);
  std::shared_ptr<Model> load(const std::string& filePath, BS::thread_pool& pool,
                              std::function<void(int, int)> callback);
};

}  // namespace whzengine