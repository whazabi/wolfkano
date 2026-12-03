#include "CullingComputePass.h"

#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <utility>
#include <vector>


namespace whzengine {

void CullingComputePass::init(whzcore::Context* context, Camera* camera,
                              std::vector<MeshBBoxBuffer> bounds,
                              std::shared_ptr<whzcore::Buffer> inputIndirectBuffer,
                              const std::string& shaderDirectory) {
  initPipeline(*context, shaderDirectory);
  _camera = camera;
  _inputIndirectDrawBuffer = std::move(inputIndirectBuffer);
  const uint32_t frameCount = _context->swapchain()->imageCount();
  _camFrustumBuffer =
      std::make_shared<RingBuffer>(frameCount, *_context, sizeof(ViewBuffer));

  _meshesBBoxData = std::move(bounds);

  _meshBBoxBuffer = _context->createBuffer(
      sizeof(MeshBBoxBuffer) * _meshesBBoxData.size(),
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
          VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
      VMA_MEMORY_USAGE_GPU_ONLY, "meshBBoxBuffer");
  _outputIndirectDrawBuffer = _context->createBuffer(
      _inputIndirectDrawBuffer->size(),
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
          VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
      VMA_MEMORY_USAGE_GPU_ONLY, "outputIndirectDrawBuffer");
  // One bin: its count, then its first slot (record()).
  _outputIndirectDrawCountBuffer = _context->createBuffer(
      2 * sizeof(uint32_t),
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
          VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
      VMA_MEMORY_USAGE_GPU_ONLY, "outputIndirectDrawCountBuffer");

  std::array buffers{_meshBBoxBuffer, _inputIndirectDrawBuffer, _outputIndirectDrawBuffer,
                     _outputIndirectDrawCountBuffer};
  DescriptorSets sets{};
  for (uint32_t i = 0; i < buffers.size(); ++i) {
    sets[i] = _pipeline->allocateDescriptorSet(i);
    _pipeline->updateBufferDescriptor(sets[i], 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                      *buffers[i]);
  }
  _windowSets.assign(frameCount, sets);
  for (uint32_t frame = 0; frame < frameCount; ++frame) {
    auto& frustum = _windowSets[frame][CAMERA_FRUSTUM_SET];
    frustum = _pipeline->allocateDescriptorSet(CAMERA_FRUSTUM_SET);
    _pipeline->updateBufferDescriptor(frustum, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                      *_camFrustumBuffer->buffer(frame));
  }
}

void CullingComputePass::upload(whzcore::CommandQueueManager& cmdMgr) {
  const auto cmdBuffer = cmdMgr.getCmdBufferToBegin();
  _context->uploadToGPUBuffer(cmdMgr, cmdBuffer, _meshBBoxBuffer.get(),
                              _meshesBBoxData.data(),
                              sizeof(MeshBBoxBuffer) * _meshesBBoxData.size());
  cmdMgr.endCmdBuffer(cmdBuffer);

  VkPipelineStageFlags flags = VK_PIPELINE_STAGE_TRANSFER_BIT;
  const auto submitInfo =
      _context->swapchain()->createSubmitInfo(&cmdBuffer, &flags, false, false);
  cmdMgr.submit(&submitInfo);
  cmdMgr.waitForCompletion();
}

void CullingComputePass::cull(VkCommandBuffer cmd, int frameId) {
  const ViewBuffer frustum{_camera->calcFrustumPlanes()};
  const auto& uniform = _camFrustumBuffer->buffer(frameId);
  uniform->copyDataToBuffer(&frustum, sizeof(frustum));
  uniform->upload();

  // The windowed example shares its count and command buffers across frames.
  VkMemoryBarrier reuse{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  reuse.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  reuse.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  constexpr auto writes =
      VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
  _context->vk().vkCmdPipelineBarrier(cmd,
                                      writes | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                                          VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
                                      writes, 0, 1, &reuse, 0, nullptr, 0, nullptr);

  const auto count = static_cast<uint32_t>(_meshesBBoxData.size());
  const std::array<uint32_t, 2> oneBin{0, count};
  record(cmd, _windowSets[frameId], *_outputIndirectDrawCountBuffer, count, oneBin);
}

void CullingComputePass::initPipeline(whzcore::Context& context,
                                      const std::string& directory) {
  _context = &context;
  constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
  constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  const auto shader = context.createShaderModule(
      (std::filesystem::path(directory) / "culling.slang").string(), compute, "main");
  _pipeline = context.createComputePipeline({
      .sets = {
          {MESH_BBOX_SET, {{0, storage, 1, compute}}},
          {INPUT_INDIRECT_BUFFER_SET, {{0, storage, 1, compute}}},
          {OUTPUT_INDIRECT_BUFFER_SET, {{0, storage, 1, compute}}},
          {OUTPUT_INDIRECT_COUNT_BUFFER_SET, {{0, storage, 1, compute}}},
          {CAMERA_FRUSTUM_SET, {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, compute}}},
      },
      .computeShader = shader,
      .pushConstants = {{compute, 0, 2 * sizeof(uint32_t)}},
      .descriptorSetMode = whzcore::Pipeline::DescriptorSetMode::Recyclable,
  });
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
