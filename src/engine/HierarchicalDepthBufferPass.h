#pragma once

#include <memory>
#include <vector>

#include "core/Context.h"
#include "core/Pipeline.h"
#include "core/Sampler.h"
#include "core/Texture.h"

namespace whzengine {

class HierarchicalDepthBufferPass {
 public:
  HierarchicalDepthBufferPass() = default;
  ~HierarchicalDepthBufferPass() = default;

  void init(whzcore::Context* context, std::shared_ptr<whzcore::Texture> depthTexture);
  void generateHierarchicalDepthBuffer(VkCommandBuffer cmdBuf);

  std::shared_ptr<whzcore::Texture> hierarchicalDepthTexture() {
    return _outDepthTexture;
  }

 private:
  whzcore::Context* _context = nullptr;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<whzcore::Texture> _outDepthTexture;
  std::vector<std::shared_ptr<VkImageView>> _depthTexturePerMipImageViews;
  std::shared_ptr<whzcore::Texture> _depthTexture;
  std::shared_ptr<whzcore::Sampler> _sampler;
};

}  // namespace whzengine