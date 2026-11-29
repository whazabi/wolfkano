#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace whzengine {
struct TextureBinding;

struct DecodedImage {
  int width = 1, height = 1;
  bool floatingPoint = false;
  std::vector<unsigned char> bytes;
  std::vector<float> floats;
  double readMs = 0, convertMs = 0;
  // Adopt a decoder's RGBA8 allocation without copying it into a vector.
  std::shared_ptr<const unsigned char> rgba8;

  std::span<const unsigned char> BytePixels() const {
    if (rgba8) return {rgba8.get(), std::size_t(width) * height * 4};
    return bytes;
  }
};

struct ImageProvider {
  std::function<DecodedImage(const TextureBinding&, int)> decode;
  std::function<std::size_t(const TextureBinding&)> estimate;
  std::size_t concurrency = 1;
  // Opt in when bindings for the same file can share decoded pixels.
  bool decodeByFile = false;
};
}  // namespace whzengine
