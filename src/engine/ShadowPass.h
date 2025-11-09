#pragma once

#include <memory>
#include <vector>

#include "Camera.h"
#include "Model.h"
#include "core/Context.h"
#include "core/FrameBuffer.h"
#include "core/Pipeline.h"
#include "core/RenderPass.h"
#include "core/Texture.h"

namespace whzengine {

class ShadowPass {
 public:
  ShadowPass() = default;

  void init(whzcore::Context* ctx);

  void render(VkCommandBuffer cmd, int frameId,
              const std::vector<whzcore::Pipeline::SetAndBindIndex>& sets,
              VkBuffer indexBuffer, VkBuffer indirectDrawBuffer, uint32_t numMeshes,
              uint32_t bufferSize);

  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }

  std::shared_ptr<whzcore::Texture> shadowDepthTexture() const { return _depthTexture; }

 private:
  void initTextures(whzcore::Context* ctx);

  whzcore::Context* _context = nullptr;
  std::shared_ptr<whzcore::Texture> _depthTexture;
  std::shared_ptr<whzcore::RenderPass> _renderPass;
  std::shared_ptr<whzcore::FrameBuffer> _frameBuffer;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
};

}  // namespace whzengine