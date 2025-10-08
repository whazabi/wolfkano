#pragma once

#include <glm/glm.hpp>
#include <memory>

#include "core/Buffer.h"
#include "core/CommandQueueManager.h"
#include "core/Context.h"
#include "engine/Camera.h"
#include "engine/Model.h"
#include "engine/RingBuffer.h"

namespace whzengine {

class CullingComputePass {
 public:
  struct MeshBBoxBuffer {
    glm::vec4 center;
    glm::vec4 extents;
  };

  struct GPUCullingPassPushConstants {
    uint32_t drawCount;
  };

  struct IndirectDrawCount {
    uint32_t count;
  };

  struct ViewBuffer {
    alignas(16) glm::vec4 frustumPlanes[6];
  };

  CullingComputePass() = default;

  void init(whzcore::Context* context, Camera* camera, const Model& model,
            std::shared_ptr<whzcore::Buffer> inputIndirectBuffer);

  void upload(whzcore::CommandQueueManager& cmdMgr);

  void cull(VkCommandBuffer cmd, int frameId);

  void addBarrierForCulledBuffers(VkCommandBuffer cmd, VkPipelineStageFlags dstStage,
                                  uint32_t computeFamilyIndex,
                                  uint32_t graphicsFamilyIndex);

  std::shared_ptr<whzcore::Buffer> culledIndirectDrawBuffer() {
    return _outputIndirectDrawBuffer;
  }

  std::shared_ptr<whzcore::Buffer> culledIndirectDrawCountBuffer() {
    return _outputIndirectDrawCountBuffer;
  }

 private:
  whzcore::Context* _context = nullptr;
  Camera* _camera = nullptr;

  std::shared_ptr<whzcore::Pipeline> _pipeline;
  std::shared_ptr<RingBuffer> _camFrustumBuffer;
  std::shared_ptr<whzcore::Buffer> _meshBBoxBuffer;
  std::shared_ptr<whzcore::Buffer> _inputIndirectDrawBuffer;
  std::shared_ptr<whzcore::Buffer> _outputIndirectDrawBuffer;
  std::shared_ptr<whzcore::Buffer> _outputIndirectDrawCountBuffer;

  std::vector<MeshBBoxBuffer> _meshesBBoxData;
  ViewBuffer _frustum;
};

}  // namespace whzengine