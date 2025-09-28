#include "Model.h"
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace whzengine {

stbTexture::stbTexture(const std::vector<uint8_t>& imageData, bool useFloat) {
  if (!useFloat) {
    data = stbi_load_from_memory(imageData.data(), imageData.size(), &width, &height,
                                 &channels, STBI_rgb_alpha);
  } else {
    data = stbi_loadf_from_memory(imageData.data(), imageData.size(), &width, &height,
                                  &channels, STBI_rgb_alpha);
  }
}

stbTexture::stbTexture(const std::vector<char>& imageData, bool useFloat) {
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

stbTexture::stbTexture(unsigned char* data, int width, int height, int channels)
    : data(data), width(width), height(height), channels(channels) {
  assert(data != nullptr);
  assert(width > 0);
  assert(height > 0);
  assert(channels > 0);
}

stbTexture::~stbTexture() { stbi_image_free(data); }
}  // namespace whzengine