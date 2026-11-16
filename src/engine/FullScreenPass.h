#pragma once

#include "core/Context.h"
#include "core/DynamicRendering.h"
#include "core/FrameBuffer.h"
#include "core/Pipeline.h"
#include "core/RenderPass.h"

namespace whzengine {

class FullScreenPass {
 public:
  FullScreenPass(bool useDynamicRendering = false);

  void init(whzcore::Context* ctx, std::vector<VkFormat> colorTextureFormats,
            const std::string& shaderDirectory);
  void render(VkCommandBuffer cmdBuf, uint32_t index, bool showAsDepth = false);

  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }
  std::shared_ptr<whzcore::RenderPass> renderPass() const { return _renderPass; }

  VkFramebuffer framebuffer(int index) const {
    return _frameBuffers[index]->vkFramebuffer();
  }

 private:
  whzcore::Context* _context;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<whzcore::RenderPass> _renderPass;
  std::vector<std::shared_ptr<whzcore::FrameBuffer>> _frameBuffers;

  uint32_t _width = 0;
  uint32_t _height = 0;

  bool _useDynamicRendering = false;
};

}  // namespace whzengine