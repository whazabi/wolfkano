#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "core/Buffer.h"
#include "core/Context.h"
#include "core/Pipeline.h"

namespace whzengine {

// Compute pass that writes skinned positions, normals and tangents of skinned
// groups into the batch vertex buffers, before culling, shadows and G-buffer.
class SkinningPass {
 public:
  enum DescriptorSet : uint32_t { POSE_SET, SKIN_SET, VERTEX_SET, DESCRIPTOR_SET_COUNT };
  // The skinning.slang parameter of each set; ensure checks the numbers.
  static constexpr std::array<const char*, DESCRIPTOR_SET_COUNT> setParameters{
      "pose", "skin", "vertices"};
  // Matches SkinningConstants in shaders/skinning.slang.
  struct Constants {
    uint32_t count = 0, source = 0, destination = 0, stride = 0, flags = 0;
    uint32_t poseOffset = 0, weightOffset = 0, weightCount = 0;
    uint32_t vertexPointsOffset = 0, influencesOffset = 0, rangesOffset = 0, rangeCount = 0;
    uint32_t offsetsOffset = 0, jointCount = 0;
    uint32_t restAttributesOffset = 0, attributesOffset = 0;
  };
  static_assert(sizeof(Constants) == 64);
  static constexpr size_t jointBytes = 112;  // Object matrix + normal matrix columns.

  // A descriptor set freed with its last owner. Owners outlive GPU use through
  // the frame lifetime (groups, batches and frame slots).
  struct Set {
    std::shared_ptr<whzcore::Pipeline> pipeline;
    VkDescriptorSet set = VK_NULL_HANDLE;
    std::shared_ptr<whzcore::Buffer> buffer;
    ~Set();
  };

  // Creates the pipeline on first use.
  void ensure(whzcore::Context& context, const std::string& shaderDirectory);
  bool ready() const { return _pipeline != nullptr; }
  std::shared_ptr<Set> makeSet(DescriptorSet set, std::shared_ptr<whzcore::Buffer> buffer);

  // Waits for earlier reads and writes of batch vertices, then binds the pipeline.
  void begin(VkCommandBuffer cmd);
  void dispatch(VkCommandBuffer cmd, const Set& pose, const Set& skin, const Set& vertices,
                const Constants& constants);
  // Makes the skinned vertices visible to culling, shadow and G-buffer passes.
  void end(VkCommandBuffer cmd);

 private:
  whzcore::Context* _context = nullptr;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
};

}  // namespace whzengine
