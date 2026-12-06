#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core/Context.h"
#include "core/Pipeline.h"
#include "core/Sampler.h"
#include "core/Texture.h"

namespace whzengine {
// Nearest-occluder pyramid of the shadow maps (shadow_nearest.slang). PCSS
// reads it to bound how near the light any occluder around a receiver is,
// which bounds the blocker search to the area such occluders can shade.
class ShadowNearestPass {
 public:
  // The pyramid of one shadow map array. It stays in VK_IMAGE_LAYOUT_GENERAL.
  struct Pyramid {
    std::shared_ptr<whzcore::Context> context;
    std::shared_ptr<whzcore::Pipeline> pipeline;
    std::shared_ptr<whzcore::Texture> shadow, texture;
    // The sets sample with it, so pending frames that hold the pyramid keep it.
    std::shared_ptr<whzcore::Sampler> sampler;
    // All levels and layers as a sampled 2D array, then one storage view per level.
    VkImageView sampledView = VK_NULL_HANDLE;
    std::vector<VkImageView> levelViews;
    std::vector<VkDescriptorSet> sets;
    ~Pyramid();
  };

  void init(const std::shared_ptr<whzcore::Context>& context, const std::string& directory);
  std::shared_ptr<Pyramid> create(const std::shared_ptr<whzcore::Texture>& shadow) const;
  // Moves a new pyramid into its layout; with build, also reduces the shadow
  // maps, which must be readable as VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL.
  void record(VkCommandBuffer cmd, Pyramid& pyramid, bool build) const;
  const whzcore::Sampler& sampler() const { return *_sampler; }

 private:
  std::shared_ptr<whzcore::Context> _context;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<whzcore::Sampler> _sampler;
};
}  // namespace whzengine
