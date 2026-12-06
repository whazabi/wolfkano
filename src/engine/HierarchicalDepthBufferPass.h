#pragma once
#include <memory>
#include <vector>

#include "core/Context.h"
#include "core/Pipeline.h"
#include "core/Sampler.h"
namespace whzengine {
class HierarchicalDepthBufferPass {
 public:
  ~HierarchicalDepthBufferPass();
  void init(whzcore::Context* context, std::shared_ptr<whzcore::Texture> depthTexture,
            const std::string& shaderDirectory);
  void generateHierarchicalDepthBuffer(VkCommandBuffer command);
  std::shared_ptr<whzcore::Texture> hierarchicalDepthTexture() {
    return _outDepthTexture;
  }

 private:
  whzcore::Context* _context = nullptr;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<whzcore::Texture> _outDepthTexture, _depthTexture;
  std::shared_ptr<whzcore::Sampler> _sampler;
  std::vector<std::shared_ptr<VkImageView>> _views;
  std::vector<VkDescriptorSet> _sets;
};
}  // namespace whzengine
