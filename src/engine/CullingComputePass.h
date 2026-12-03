#pragma once

#include <array>
#include <glm/glm.hpp>
#include <memory>
#include <span>

#include "core/Buffer.h"
#include "core/CommandQueueManager.h"
#include "core/Context.h"
#include "engine/Camera.h"
#include "engine/RingBuffer.h"

namespace whzengine {

class CullingComputePass {
 public:
  enum DescriptorSet : uint32_t {
    MESH_BBOX_SET,
    INPUT_INDIRECT_BUFFER_SET,
    OUTPUT_INDIRECT_BUFFER_SET,
    OUTPUT_INDIRECT_COUNT_BUFFER_SET,
    CAMERA_FRUSTUM_SET,
    DESCRIPTOR_SET_COUNT,
  };
  using DescriptorSets = std::array<VkDescriptorSet, DESCRIPTOR_SET_COUNT>;

  void initPipeline(whzcore::Context& context, const std::string& shaderDirectory);
  // Compacts visible draws (SurfaceDrawCommand) per bin: bin b's draws start
  // at slot binFirst[b] and its count is drawCount[b]. drawCount holds the
  // bins' counts followed by their first slots (2 * bins uints), rewritten
  // here; binFirst has bins + 1 entries (the last is the candidate count).
  void record(VkCommandBuffer cmd, const DescriptorSets& sets,
              const whzcore::Buffer& drawCount, uint32_t candidateCount,
              std::span<const uint32_t> binFirst);
  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }
  struct MeshBBoxBuffer {
    glm::vec4 center;
    glm::vec4 extents;
  };

  struct ViewBuffer {
    alignas(16) std::array<glm::vec4, 6> frustumPlanes;
  };

  CullingComputePass() = default;

  void init(whzcore::Context* context, Camera* camera, std::vector<MeshBBoxBuffer> bounds,
            std::shared_ptr<whzcore::Buffer> inputIndirectBuffer,
            const std::string& shaderDirectory);

  void upload(whzcore::CommandQueueManager& cmdMgr);

  void cull(VkCommandBuffer cmd, int frameId);

  std::shared_ptr<whzcore::Buffer> culledIndirectDrawBuffer() {
    return _outputIndirectDrawBuffer;
  }
  std::shared_ptr<whzcore::Buffer> culledIndirectDrawCountBuffer() {
    return _outputIndirectDrawCountBuffer;
  }

 private:
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  whzcore::Context* _context = nullptr;
  Camera* _camera = nullptr;

  std::shared_ptr<RingBuffer> _camFrustumBuffer;
  std::vector<DescriptorSets> _windowSets;
  std::shared_ptr<whzcore::Buffer> _meshBBoxBuffer;
  std::shared_ptr<whzcore::Buffer> _inputIndirectDrawBuffer;
  std::shared_ptr<whzcore::Buffer> _outputIndirectDrawBuffer;
  std::shared_ptr<whzcore::Buffer> _outputIndirectDrawCountBuffer;

  std::vector<MeshBBoxBuffer> _meshesBBoxData;
};

}  // namespace whzengine
