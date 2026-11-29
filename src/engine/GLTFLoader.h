#pragma once

#include <cstddef>
#include <optional>
#include <string>

#include "RenderScene.h"
#include "TextureLoading.h"

namespace whzengine {

struct GLTFScene {
  RenderScene scene;
  ImageProvider images;
  std::size_t imageCount = 0;
};

class GLTFLoader {
 public:
  std::optional<GLTFScene> loadForRendering(const std::string& filePath);
};

}  // namespace whzengine
