#include "CullingComputePass.h"

#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <utility>
#include <vector>


namespace whzengine {

void CullingComputePass::initPipeline(whzcore::Context& context,
                                      const std::string& directory) {
  _context = &context;
  constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
  // The layout comes from the shader's reflection, one set per buffer.
  const auto shader = context.createShaderModule(
      (std::filesystem::path(directory) / "culling.slang").string(), compute, "main");
  _pipeline = whzcore::Pipeline::createCompute(context, {
      .computeShader = shader,
  }, "Culling");
  _pipeline->requirePushConstants<std::array<uint32_t, 2>>();  // Count, bins
  for (uint32_t set = 0; set < DESCRIPTOR_SET_COUNT; ++set)
    if (_pipeline->setOf(setParameters[set]) != set)
      throw std::logic_error(std::string("culling.slang moved ") + setParameters[set] +
                             " out of set " + std::to_string(set));
}

void CullingComputePass::record(VkCommandBuffer cmd, const DescriptorSets& sets,
                                const whzcore::Buffer& drawCount,
                                uint32_t candidateCount,
                                std::span<const uint32_t> binFirst) {
  const auto& vk = _context->vk();
  constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
  if (binFirst.size() < 2)
    throw std::invalid_argument("Culling needs at least one bin");
  const auto bins = static_cast<uint32_t>(binFirst.size() - 1);
  // Zero counts, then each bin's first slot.
  std::vector<uint32_t> counters(2 * bins, 0);
  std::copy(binFirst.begin(), binFirst.end() - 1, counters.begin() + bins);
  vk.vkCmdUpdateBuffer(cmd, drawCount.vkBuffer(), 0, counters.size() * sizeof(uint32_t),
                       counters.data());

  if (candidateCount) {
    VkMemoryBarrier reset{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    reset.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    reset.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vk.vkCmdPipelineBarrier(cmd, transfer, compute, 0, 1, &reset, 0, nullptr, 0, nullptr);

    _pipeline->bind(cmd);
    _pipeline->bindDescriptorSets(cmd, sets);
    const std::array<uint32_t, 2> constants{candidateCount, bins};
    _pipeline->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(constants),
                                   constants.data());
    vk.vkCmdDispatch(cmd, (candidateCount - 1) / 256 + 1, 1, 1);
  }

  VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  ready.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
  vk.vkCmdPipelineBarrier(cmd, transfer | compute,
                          VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
                          0, 1, &ready, 0, nullptr, 0, nullptr);
}
}  // namespace whzengine
