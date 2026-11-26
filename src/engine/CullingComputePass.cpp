#include "CullingComputePass.h"

#include <filesystem>
#include <stdexcept>
#include <utility>


namespace whzengine {

void CullingComputePass::init(whzcore::Context* context, Camera* camera,
                              const Model& model,
                              std::shared_ptr<whzcore::Buffer> inputIndirectBuffer,
                              const std::string& shaderDirectory) {
  initPipeline(*context, shaderDirectory);
  _camera = camera;
  _inputIndirectDrawBuffer = std::move(inputIndirectBuffer);
  const uint32_t frameCount = _context->swapchain()->imageCount();
  _camFrustumBuffer =
      std::make_shared<RingBuffer>(frameCount, *_context, sizeof(ViewBuffer));

  _meshesBBoxData.clear();
  _meshesBBoxData.reserve(model.meshes.size());
  for (const auto& mesh : model.meshes) {
    _meshesBBoxData.push_back({glm::vec4(mesh.center, 1), glm::vec4(mesh.extents, 1)});
  }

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
  _outputIndirectDrawCountBuffer = _context->createBuffer(
      sizeof(uint32_t),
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
  ViewBuffer frustum{};
  for (uint32_t i = 0; const auto& plane : _camera->calcFrustumPlanes())
    frustum.frustumPlanes[i++] = plane;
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

  record(cmd, _windowSets[frameId], *_outputIndirectDrawCountBuffer,
         static_cast<uint32_t>(_meshesBBoxData.size()));
}

void CullingComputePass::initPipeline(whzcore::Context& context,
                                      const std::string& directory) {
  _context = &context;
  constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
  constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  const auto shader = context.createSlangShaderModule(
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
      .pushConstants = {{compute, 0, sizeof(uint32_t)}},
      .descriptorSetMode = whzcore::Pipeline::DescriptorSetMode::Recyclable,
  });
}

void CullingComputePass::record(VkCommandBuffer cmd, const DescriptorSets& sets,
                                const whzcore::Buffer& drawCount,
                                uint32_t candidateCount) {
  const auto& vk = _context->vk();
  constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
  vk.vkCmdFillBuffer(cmd, drawCount.vkBuffer(), 0, sizeof(uint32_t), 0);

  if (candidateCount) {
    VkMemoryBarrier reset{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    reset.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    reset.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vk.vkCmdPipelineBarrier(cmd, transfer, compute, 0, 1, &reset, 0, nullptr, 0, nullptr);

    _pipeline->bind(cmd);
    _pipeline->bindDescriptorSets(cmd, sets);
    _pipeline->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT,
                                   sizeof(candidateCount), &candidateCount);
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
