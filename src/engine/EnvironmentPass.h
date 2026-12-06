#pragma once

#include <array>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <vector>

#include "TextureLoading.h"
#include "core/Context.h"
#include "core/Pipeline.h"
#include "core/Sampler.h"

namespace whzengine {
// Dome lights, split world lighting:
// - Sun extraction: the radiance above a threshold in the brightest spots
//   becomes up to five infinitely distant, shadowed directional suns.
// - World probe: the remaining (residual) image becomes band-two spherical
//   harmonics for diffuse irradiance and a GGX-prefiltered cube for specular.
// - Background: the full image becomes a mipmapped cube
//   whose faces are a quarter of the image width, sampled trilinearly.
class EnvironmentPass {
 public:
  static constexpr size_t maxSuns = 5;
  // A sun pixel is at least this many times brighter than the image's mean luminance.
  static constexpr float sunThreshold = 8.f;
  // Angular radius, in radians, gathered into one sun around its brightest pixel.
  static constexpr float sunRadius = .199f;
  // A sun must deliver this fraction of the strongest sun's irradiance and of
  // the irradiance of a uniform world with the image's mean luminance.
  static constexpr float minSunFraction = .05f;
  // Images are analyzed at this width or less.
  static constexpr int analysisWidth = 1024;
  // Roughness levels of the specular probe, from smooth to fully rough.
  static constexpr uint32_t probeMips = 6;

  // A direction in dome space toward the spot, and the irradiance the spot
  // delivers at normal incidence (excess radiance integrated over its solid angle).
  struct Sun {
    glm::vec3 direction{0, 1, 0}, irradiance{0};
  };
  struct Lighting {
    std::vector<Sun> suns;  // Strongest irradiance first
    // Luminance above which sun texels give their excess to the sun.
    float threshold = 0;
    // Cosine-convolved spherical harmonics of the residual image, in dome
    // space: irradiance(n) = sum(irradiance[k] * basis_k(n)).
    std::array<glm::vec3, 9> irradiance{};
    // Linear RGBA residual image; create() releases it after staging.
    std::vector<float> residual;
    int width = 0, height = 0;
  };
  // Split a linear RGBA latlong image with +Y at the top row into suns and residual.
  static Lighting Extract(const std::vector<float>& rgba, int width, int height);
  // Evaluate the residual irradiance for a dome-space direction.
  static glm::vec3 Irradiance(const Lighting& lighting, glm::vec3 direction);

  // GPU resources for one dome image. Descriptor sets and views stay alive
  // until destruction, so keep the environment until its frames complete.
  struct Environment {
    ~Environment();
    std::shared_ptr<whzcore::Context> context;
    // Full latlong image and its mipmapped background cube; residual image,
    // its cube and the probe.
    std::shared_ptr<whzcore::Texture> source, background, residual, cube, probe;
    // Pending uploads; record() hands them to the caller's frame lifetime.
    std::vector<std::shared_ptr<whzcore::Buffer>> staging;
    std::vector<VkImageView> views;
    std::vector<std::pair<std::shared_ptr<whzcore::Pipeline>, VkDescriptorSet>> sets;
    // Shared pipelines and samplers, so frame lifetimes outlive the pass.
    std::vector<std::shared_ptr<const void>> shared;
    Lighting lighting;
    bool ready = false;
  };

  void init(const std::shared_ptr<whzcore::Context>& context,
            const std::string& directory);
  bool initialized() const { return _latLong != nullptr; }
  // Analyze the pixels and stage their upload. Missing pixels fall back to white.
  std::shared_ptr<Environment> create(const DecodedImage& pixels) const;
  // Record the uploads and probe filtering. Afterwards every image is shader-readable.
  void record(VkCommandBuffer cmd, Environment& environment,
              std::vector<std::shared_ptr<whzcore::Buffer>>& transient) const;
  VkSampler latLongSampler() const { return _latLong->vkSampler(); }
  VkSampler cubeSampler() const { return _cubeSampler->vkSampler(); }

 private:
  VkImageView StorageView(Environment& environment, whzcore::Texture& texture,
                          uint32_t mip) const;
  VkDescriptorSet Set(Environment& environment,
                      const std::shared_ptr<whzcore::Pipeline>& pipeline) const;
  // Fill mip 0 of a cube from a latlong image, then box-filter its mip chain.
  // Afterwards the cube is shader-readable.
  void CubeFromLatLong(VkCommandBuffer cmd, Environment& environment,
                       whzcore::Texture& latLong, whzcore::Texture& cube) const;

  std::shared_ptr<whzcore::Context> _context;
  std::shared_ptr<whzcore::Pipeline> _cube, _prefilter;
  std::shared_ptr<whzcore::Sampler> _latLong, _cubeSampler;
};
}  // namespace whzengine
