#pragma once

#include <memory>
#include <vector>

#include "core/Context.h"
#include "core/FrameBuffer.h"
#include "core/Pipeline.h"
#include "core/RenderPass.h"
#include "core/Texture.h"

namespace whzengine {
class DeferredShading {
 public:
  struct DeferredPushConstants {
    uint32_t applyJitter;
  };

  DeferredShading() = default;
  void init(whzcore::Context* context, uint32_t width, uint32_t height);

  void render(VkCommandBuffer cmd, int frameId,
              const std::vector<whzcore::Pipeline::SetAndBindIndex>& sets,
              VkBuffer indexBuffer, VkBuffer indirectDrawBuffer,
              VkBuffer indirectDrawCountBuffer, uint32_t numMeshes, uint32_t bufferSize,
              bool applyJitter = false);

  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }

  std::shared_ptr<whzcore::Texture> baseColorTexture() const { return _baseColorTexture; }
  std::shared_ptr<whzcore::Texture> positionTexture() const { return _positionTexture; }
  std::shared_ptr<whzcore::Texture> normalTexture() const { return _normalTexture; }
  std::shared_ptr<whzcore::Texture> emissiveTexture() const { return _emissiveTexture; }
  std::shared_ptr<whzcore::Texture> specularTexture() const { return _specularTexture; }
  std::shared_ptr<whzcore::Texture> velocityTexture() const { return _velocityTexture; }
  std::shared_ptr<whzcore::Texture> depthTexture() const { return _depthTexture; }

 private:
  void initTextures(whzcore::Context* context, uint32_t width, uint32_t height);

  whzcore::Context* _context = nullptr;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<whzcore::Texture> _baseColorTexture;
  std::shared_ptr<whzcore::Texture> _positionTexture;
  std::shared_ptr<whzcore::Texture> _normalTexture;
  std::shared_ptr<whzcore::Texture> _emissiveTexture;
  std::shared_ptr<whzcore::Texture> _specularTexture;
  std::shared_ptr<whzcore::Texture> _velocityTexture;
  std::shared_ptr<whzcore::Texture> _depthTexture;

  std::shared_ptr<whzcore::RenderPass> _renderPass;
  std::unique_ptr<whzcore::FrameBuffer> _frameBuffer;
};
}  // namespace whzengine