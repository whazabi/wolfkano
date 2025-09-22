#include "Model.h"
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace whzengine {

Texture::Texture(const std::vector<uint8_t>& imageData, bool useFloat) {
  if (!useFloat) {
    data = stbi_load_from_memory(imageData.data(), imageData.size(), &width, &height,
                                 &channels, STBI_rgb_alpha);
  } else {
    data = stbi_loadf_from_memory(imageData.data(), imageData.size(), &width, &height,
                                  &channels, STBI_rgb_alpha);
  }
}

Texture::Texture(const std::vector<char>& imageData, bool useFloat) {
  if (!useFloat) {
    data = stbi_load_from_memory(reinterpret_cast<const uint8_t*>(imageData.data()),
                                 imageData.size(), &width, &height, &channels,
                                 STBI_rgb_alpha);
  } else {
    data = stbi_loadf_from_memory(reinterpret_cast<const uint8_t*>(imageData.data()),
                                  imageData.size(), &width, &height, &channels,
                                  STBI_rgb_alpha);
  }
}

Texture::~Texture() { stbi_image_free(data); }
}  // namespace whzengine