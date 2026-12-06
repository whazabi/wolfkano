#pragma once

#include <array>
#include <glm/glm.hpp>
#include <memory>
#include <span>

#include "core/Buffer.h"
#include "core/Context.h"
#include "core/Pipeline.h"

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
  // The culling.slang parameter of each set; initPipeline checks the numbers.
  static constexpr std::array<const char*, DESCRIPTOR_SET_COUNT> setParameters{
      "meshBboxDatas", "inputIndirectDraws", "outputIndirectDraws", "outputDrawCount",
      "viewData"};

  void initPipeline(whzcore::Context& context, const std::string& shaderDirectory);
  // Compacts visible draws (SurfaceDrawCommand) per bin: bin b's draws start
  // at slot binFirst[b] and its count is drawCount[b]. drawCount holds the
  // bins' counts followed by their first slots (2 * bins uints), rewritten
  // here; binFirst has bins + 1 entries (the last is the candidate count).
  void record(VkCommandBuffer cmd, const DescriptorSets& sets,
              const whzcore::Buffer& drawCount, uint32_t candidateCount,
              std::span<const uint32_t> binFirst);
  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }
  // The camera frustum uniform (viewData).
  struct ViewBuffer {
    alignas(16) std::array<glm::vec4, 6> frustumPlanes;
  };

 private:
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  whzcore::Context* _context = nullptr;
};

}  // namespace whzengine
