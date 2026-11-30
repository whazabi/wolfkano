#pragma once

#include <glm/glm.hpp>
#include <memory>
#include <vector>

#include "TextureLoading.h"
#include "core/Context.h"
#include "core/Sampler.h"

namespace whzengine {
// Dome lights. The latlong image is uploaded for the background, and its
// brightest spots become infinitely distant suns. The rest of the image
// becomes a uniform ambient fill.
class EnvironmentPass {
 public:
  static constexpr size_t maxSuns = 5;
  // A sun pixel is at least this many times brighter than the image's mean luminance.
  static constexpr float sunThreshold = 8.f;
  // Angular radius, in radians, gathered into one sun around its brightest pixel.
  static constexpr float sunRadius = .25f;
  // Images are analyzed at this width or less.
  static constexpr int analysisWidth = 1024;

  // A direction in dome space toward the spot, and the irradiance the spot
  // delivers at normal incidence (radiance integrated over its solid angle).
  struct Sun {
    glm::vec3 direction{0, 1, 0}, irradiance{0};
  };
  struct Lighting {
    std::vector<Sun> suns;  // Brightest first
    glm::vec3 ambient{0};   // Mean radiance of the image outside the suns
  };
  // Find the suns of a linear RGBA latlong image with +Y at the top row.
  static Lighting Extract(const std::vector<float>& rgba, int width, int height);

  // One dome image. Keep it alive until the frames that sample it complete.
  struct Environment {
    std::shared_ptr<whzcore::Texture> source;
    // Pending upload; record() hands it to the caller's frame lifetime.
    std::shared_ptr<whzcore::Buffer> staging;
    std::shared_ptr<const void> sampler;
    Lighting lighting;
    bool ready = false;
  };

  void init(const std::shared_ptr<whzcore::Context>& context);
  bool initialized() const { return _latLong != nullptr; }
  // Analyze the pixels and stage their upload. Missing pixels fall back to white.
  std::shared_ptr<Environment> create(const DecodedImage& pixels) const;
  // Record the upload. Afterwards the source image is shader-readable.
  void record(VkCommandBuffer cmd, Environment& environment,
              std::vector<std::shared_ptr<whzcore::Buffer>>& transient) const;
  VkSampler latLongSampler() const { return _latLong->vkSampler(); }

 private:
  std::shared_ptr<whzcore::Context> _context;
  std::shared_ptr<whzcore::Sampler> _latLong;
};
}  // namespace whzengine
