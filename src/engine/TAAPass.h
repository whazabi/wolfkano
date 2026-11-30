#pragma once
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <string>

#include "core/Context.h"
namespace whzengine {
// Temporal anti-aliasing resolve (see shaders/taa.slang): blends the jittered
// linear HDR scene color with the reprojected, neighborhood-clipped history.
class TAAPass {
 public:
  struct Constants {
    glm::mat4 reprojection{1};  // Current to previous unjittered clip space
    glm::vec2 invResolution{0};
    float historyWeight = 0;  // 0 discards history
    float clearDepth = 0;     // Camera depth of pixels without geometry
    // Nonzero for a still frame: the current frame's weight in a running
    // average of exact history texels, without reprojection or clipping.
    float stillWeight = 0;
    glm::vec3 padding{0};
  };
  static constexpr uint32_t constantsSize = 96;
  static_assert(sizeof(Constants) == constantsSize);
  // Halton(2, 3) sub-pixel offsets in pixels, in [-0.5, 0.5), cycling every
  // `cycle` frames: jitterCount while moving, stillSamples for a still image,
  // which is final once it has accumulated that many samples.
  static constexpr uint32_t jitterCount = 8, stillSamples = 64;
  static glm::vec2 Jitter(uint32_t frame, uint32_t cycle);

  void initPipeline(whzcore::Context& context, const std::string& shaderDirectory,
                    VkFormat output);
  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }
  // Linear clamped sampler for the history image.
  std::shared_ptr<whzcore::Sampler> historySampler() const { return _sampler; }

 private:
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<whzcore::Sampler> _sampler;
};
}  // namespace whzengine
