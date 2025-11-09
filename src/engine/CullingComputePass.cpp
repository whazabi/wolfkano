#include "CullingComputePass.h"

#include "core/Utils.h"

namespace whzengine {

constexpr uint32_t MESH_BBOX_SET = 0;
constexpr uint32_t INPUT_INDIRECT_BUFFER_SET = 1;
constexpr uint32_t OUTPUT_INDIRECT_BUFFER_SET = 2;
constexpr uint32_t OUTPUT_INDIRECT_COUNT_BUFFER_SET = 3;
constexpr uint32_t CAMERA_FRUSTUM_SET = 4;
constexpr uint32_t BINDING_0 = 0;

void CullingComputePass::init(whzcore::Context* context, Camera* camera,
                              const Model& model,
                              std::shared_ptr<whzcore::Buffer> inputIndirectBuffer) {
  _context = context;
  _camera = camera;
  _inputIndirectDrawBuffer = inputIndirectBuffer;

  _camFrustumBuffer = std::make_shared<RingBuffer>(_context->swapchain()->imageCount(),
                                                   *_context, sizeof(ViewBuffer));

  for (auto& mesh : model.meshes) {
    _meshesBBoxData.emplace_back(MeshBBoxBuffer{.center = glm::vec4(mesh.center, 1.0),
                                                .extents = glm::vec4(mesh.extents, 1.0)});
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
      sizeof(IndirectDrawCount),
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
          VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
      VMA_MEMORY_USAGE_GPU_ONLY, "outputIndirectDrawCountBuffer");

  auto resourcesPath = utils::getExecutablePath();
  resourcesPath = resourcesPath.parent_path() / "resources/shaders";

  auto shader = context->createShaderModule((resourcesPath / "gpuCulling.comp").string(),
                                            VK_SHADER_STAGE_COMPUTE_BIT, "compute");

  const std::vector<whzcore::Pipeline::SetDescriptor> setLayout = {
      {
          .set = MESH_BBOX_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                               VK_SHADER_STAGE_COMPUTE_BIT},
              },
      },
      {
          .set = INPUT_INDIRECT_BUFFER_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                               VK_SHADER_STAGE_COMPUTE_BIT},
              },
      },
      {
          .set = OUTPUT_INDIRECT_BUFFER_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                               VK_SHADER_STAGE_COMPUTE_BIT},
              },
      },
      {
          .set = OUTPUT_INDIRECT_COUNT_BUFFER_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                               VK_SHADER_STAGE_COMPUTE_BIT},
              },
      },
      {
          .set = CAMERA_FRUSTUM_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
                                               VK_SHADER_STAGE_COMPUTE_BIT},
              },
      },
  };

  std::vector<VkPushConstantRange> pushConstants = {
      VkPushConstantRange{
          .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
          .offset = 0,
          .size = sizeof(GPUCullingPassPushConstants),
      },
  };

  const whzcore::Pipeline::ComputePipelineDescriptor desc = {
      .sets = setLayout,
      .computeShader = shader,
      .pushConstants = pushConstants,
  };

  _pipeline = _context->createComputePipeline(desc, "main");

  _pipeline->allocateDescriptors({
      {.set = MESH_BBOX_SET, .count = 1},
      {.set = INPUT_INDIRECT_BUFFER_SET, .count = 1},
      {.set = OUTPUT_INDIRECT_BUFFER_SET, .count = 1},
      {.set = OUTPUT_INDIRECT_COUNT_BUFFER_SET, .count = 1},
      {.set = CAMERA_FRUSTUM_SET, .count = _context->swapchain()->imageCount()},
  });

  _pipeline->bindResource(MESH_BBOX_SET, BINDING_0, 0, _meshBBoxBuffer, 0,
                          _meshBBoxBuffer->size(), VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
  _pipeline->bindResource(INPUT_INDIRECT_BUFFER_SET, BINDING_0, 0,
                          _inputIndirectDrawBuffer, 0, _inputIndirectDrawBuffer->size(),
                          VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
  _pipeline->bindResource(OUTPUT_INDIRECT_BUFFER_SET, BINDING_0, 0,
                          _outputIndirectDrawBuffer, 0, _outputIndirectDrawBuffer->size(),
                          VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
  _pipeline->bindResource(
      OUTPUT_INDIRECT_COUNT_BUFFER_SET, BINDING_0, 0, _outputIndirectDrawCountBuffer, 0,
      _outputIndirectDrawCountBuffer->size(), VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
  _pipeline->bindResource(CAMERA_FRUSTUM_SET, BINDING_0, 0, _camFrustumBuffer->buffer(0),
                          0, _camFrustumBuffer->buffer(0)->size(),
                          VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  _pipeline->bindResource(CAMERA_FRUSTUM_SET, BINDING_0, 1, _camFrustumBuffer->buffer(1),
                          0, _camFrustumBuffer->buffer(1)->size(),
                          VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  _pipeline->bindResource(CAMERA_FRUSTUM_SET, BINDING_0, 2, _camFrustumBuffer->buffer(2),
                          0, _camFrustumBuffer->buffer(2)->size(),
                          VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
}

void CullingComputePass::upload(whzcore::CommandQueueManager& cmdMgr) {
  const auto cmdBuffer = cmdMgr.getCmdBufferToBegin();
  _context->uploadToGPUBuffer(cmdMgr, cmdBuffer, _meshBBoxBuffer.get(),
                              reinterpret_cast<const void*>(_meshesBBoxData.data()),
                              sizeof(MeshBBoxBuffer) * _meshesBBoxData.size());
  cmdMgr.endCmdBuffer(cmdBuffer);

  VkPipelineStageFlags flags = VK_PIPELINE_STAGE_TRANSFER_BIT;
  const auto submitInfo =
      _context->swapchain()->createSubmitInfo(&cmdBuffer, &flags, false, false);
  cmdMgr.submit(&submitInfo);
  cmdMgr.waitForCompletion();
}

void CullingComputePass::cull(VkCommandBuffer cmd, int frameId) {
  GPUCullingPassPushConstants pushConst{
      .count = static_cast<uint32_t>(_meshesBBoxData.size())};

  // Reset the output draw count to 0 before dispatching (replaces barrier in shader)
  vkCmdFillBuffer(cmd, _outputIndirectDrawCountBuffer->vkBuffer(), 0, sizeof(uint32_t),
                  0);

  // Add memory barrier to ensure the fill completes before compute shader reads
  VkBufferMemoryBarrier fillBarrier{
      .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
      .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
      .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .buffer = _outputIndirectDrawCountBuffer->vkBuffer(),
      .offset = 0,
      .size = sizeof(uint32_t)};

  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1,
                       &fillBarrier, 0, nullptr);

  _pipeline->bind(cmd);

  for (uint32_t i = 0; auto& plane : _camera->calcFrustumPlanes()) {
    _frustum.frustumPlanes[i] = plane;
    ++i;
  }

  _camFrustumBuffer->buffer()->copyDataToBuffer(&_frustum, sizeof(ViewBuffer));

  _pipeline->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT,
                                 sizeof(GPUCullingPassPushConstants), &pushConst);

  _pipeline->bindDescriptorSets(
      cmd, {
               {.set = MESH_BBOX_SET, .bindIdx = 0},
               {.set = INPUT_INDIRECT_BUFFER_SET, .bindIdx = 0},
               {.set = OUTPUT_INDIRECT_BUFFER_SET, .bindIdx = 0},
               {.set = OUTPUT_INDIRECT_COUNT_BUFFER_SET, .bindIdx = 0},
               {.set = CAMERA_FRUSTUM_SET, .bindIdx = static_cast<uint32_t>(frameId)},
           });

  _pipeline->updateDescriptorSets();

  // Calculate work groups with proper ceiling division
  uint32_t workGroups = (pushConst.count + 255) / 256;
  vkCmdDispatch(cmd, workGroups, 1, 1);

  _camFrustumBuffer->nextBuffer();
}

void CullingComputePass::addBarrierForCulledBuffers(VkCommandBuffer cmd,
                                                    VkPipelineStageFlags dstStage,
                                                    uint32_t computeFamilyId,
                                                    uint32_t graphicsFamilyId) {
  std::array<VkBufferMemoryBarrier, 2> barriers{
      VkBufferMemoryBarrier{
          .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
          .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
          .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
          .srcQueueFamilyIndex = computeFamilyId,
          .dstQueueFamilyIndex = graphicsFamilyId,
          .buffer = _outputIndirectDrawBuffer->vkBuffer(),
          .size = _outputIndirectDrawBuffer->size(),
      },
      VkBufferMemoryBarrier{
          .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
          .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
          .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
          .srcQueueFamilyIndex = computeFamilyId,
          .dstQueueFamilyIndex = graphicsFamilyId,
          .buffer = _outputIndirectDrawCountBuffer->vkBuffer(),
          .size = _outputIndirectDrawCountBuffer->size(),
      },
  };

  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, dstStage, 0, 0, nullptr,
                       static_cast<uint32_t>(barriers.size()), barriers.data(), 0,
                       nullptr);
}

}  // namespace whzengine