#pragma once

#include <memory>

#include "Light.h"
#include "core/Context.h"
#include "core/FrameBuffer.h"
#include "core/Pipeline.h"
#include "core/RenderPass.h"
#include "core/Sampler.h"
#include "core/Texture.h"

namespace whzengine {

class LightingPass {
 public:
  LightingPass() = default;
  void init(whzcore::Context* context, std::shared_ptr<whzcore::Texture> gBufferNormal,
            std::shared_ptr<whzcore::Texture> specular,
            std::shared_ptr<whzcore::Texture> baseColor,
            std::shared_ptr<whzcore::Texture> position,
            std::shared_ptr<whzcore::Texture> depth,
            std::shared_ptr<whzcore::Texture> ambientOcclusion,
            std::shared_ptr<whzcore::Texture> shadowDepth,
            std::shared_ptr<whzcore::Texture> emissive);

  void render(VkCommandBuffer cmdBuf, uint32_t index, const Light& lights,
              const glm::mat4& viewMat, const glm::mat4& projMat);

  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }
  std::shared_ptr<whzcore::RenderPass> renderPass() const { return _renderPass; }
  std::shared_ptr<whzcore::Texture> texture() const { return _outLightingTexture; }

 private:
  whzcore::Context* _context = nullptr;
  std::shared_ptr<whzcore::Texture> _outLightingTexture;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<whzcore::RenderPass> _renderPass;
  std::shared_ptr<whzcore::FrameBuffer> _frameBuffer;

  std::shared_ptr<whzcore::Texture> _gBufferNormal;
  std::shared_ptr<whzcore::Texture> _gBufferSpecular;
  std::shared_ptr<whzcore::Texture> _gBufferBaseColor;
  std::shared_ptr<whzcore::Texture> _gBufferPosition;
  std::shared_ptr<whzcore::Texture> _gBufferDepth;
  std::shared_ptr<whzcore::Texture> _ambientOcclusion;
  std::shared_ptr<whzcore::Texture> _shadowDepth;
  std::shared_ptr<whzcore::Sampler> _sampler;
  std::shared_ptr<whzcore::Sampler> _samplerShadowMap;
  std::shared_ptr<whzcore::Texture> _emissive;

  std::shared_ptr<whzcore::Buffer> _camBuffer;
  std::shared_ptr<whzcore::Buffer> _lightBuffer;

  uint32_t _width = 0;
  uint32_t _height = 0;
};

}  // namespace whzengine
