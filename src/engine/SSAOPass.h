#pragma once

#include <memory>

#include "Camera.h"
#include "core/Context.h"
#include "core/Pipeline.h"
#include "core/Sampler.h"
#include "core/Texture.h"

namespace whzengine {

class SSAOPass {
 public:
  SSAOPass() = default;
  ~SSAOPass() = default;

  void init(whzcore::Context* ctx, std::shared_ptr<whzcore::Texture> depthTexture,
            std::shared_ptr<whzcore::Texture> positionTexture,
            std::shared_ptr<whzcore::Texture> normalTexture);
  void run(VkCommandBuffer cmdBuffer, const glm::aligned_mat4& projViewMatrix);

  std::shared_ptr<whzcore::Texture> texture() const { return _outSSAOTexture; }

 private:
  whzcore::Context* _context = nullptr;
  Camera* _camera = nullptr;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<whzcore::Texture> _outSSAOTexture;
  std::shared_ptr<whzcore::Texture> _gbufferDepth;
  std::shared_ptr<whzcore::Texture> _gbufferPosition;
  std::shared_ptr<whzcore::Texture> _gbufferNormal;
  std::shared_ptr<whzcore::Sampler> _sampler;
};

}  // namespace whzengine
