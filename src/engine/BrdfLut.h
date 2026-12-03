#pragma once

#include <memory>
#include <string>

#include "core/Context.h"
#include "core/Pipeline.h"
#include "core/Sampler.h"
#include "core/Texture.h"

namespace whzengine {
// The directional albedo table of bsdf.slang (brdf_lut.slang): A and B of the
// split-sum DFG term and the sheen albedo, over (NdotV, perceptual roughness).
// Computed once on the GPU; sampled bilinearly at uv = (NdotV, roughness).
class BrdfLut {
 public:
  static constexpr uint32_t size = 128;
  static constexpr VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT;

  void init(whzcore::Context& context, const std::string& shaderDirectory);
  // Computes the table; it is shader-readable afterwards.
  void record(VkCommandBuffer cmd);
  bool initialized() const { return _texture != nullptr; }
  const std::shared_ptr<whzcore::Texture>& texture() const { return _texture; }
  // Linear filtering, clamped to the edge texels.
  VkSampler sampler() const { return _sampler->vkSampler(); }

 private:
  whzcore::Context* _context = nullptr;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  VkDescriptorSet _set = VK_NULL_HANDLE;
  std::shared_ptr<whzcore::Texture> _texture;
  std::shared_ptr<whzcore::Sampler> _sampler;
};
}  // namespace whzengine
