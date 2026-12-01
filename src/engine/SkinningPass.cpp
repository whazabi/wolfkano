#include "SkinningPass.h"

#include <array>
#include <filesystem>

namespace whzengine {

SkinningPass::Set::~Set() {
  if (pipeline && set) pipeline->freeDescriptorSet(set);
}

void SkinningPass::ensure(whzcore::Context& context, const std::string& directory) {
  if (_pipeline) return;
  _context = &context;
  constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
  constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  const auto shader = context.createShaderModule(
      (std::filesystem::path(directory) / "skinning.slang").string(), compute, "main");
  _pipeline = context.createComputePipeline({
      .sets = {
          {POSE_SET, {{0, storage, 1, compute}}},
          {SKIN_SET, {{0, storage, 1, compute}}},
          {VERTEX_SET, {{0, storage, 1, compute}}},
      },
      .computeShader = shader,
      .pushConstants = {{compute, 0, sizeof(Constants)}},
      .descriptorSetMode = whzcore::Pipeline::DescriptorSetMode::Recyclable,
  });
}

std::shared_ptr<SkinningPass::Set> SkinningPass::makeSet(
    DescriptorSet set, std::shared_ptr<whzcore::Buffer> buffer) {
  auto result = std::make_shared<Set>();
  result->pipeline = _pipeline;
  result->set = _pipeline->allocateDescriptorSet(set);
  result->buffer = std::move(buffer);
  _pipeline->updateBufferDescriptor(result->set, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                    *result->buffer);
  return result;
}

void SkinningPass::begin(VkCommandBuffer cmd) {
  // Batch vertices are shared by frames in flight: wait for the previous
  // frame's vertex and culling reads, and for patch copies of rest vertices.
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                          VK_ACCESS_HOST_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  _context->vk().vkCmdPipelineBarrier(
      cmd,
      VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
      VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
  _pipeline->bind(cmd);
}

void SkinningPass::dispatch(VkCommandBuffer cmd, const Set& pose, const Set& skin,
                            const Set& vertices, const Constants& constants) {
  if (!constants.count) return;
  const std::array sets{pose.set, skin.set, vertices.set};
  _pipeline->bindDescriptorSets(cmd, sets);
  _pipeline->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(constants),
                                 &constants);
  _context->vk().vkCmdDispatch(cmd, (constants.count + 63) / 64, 1, 1);
}

void SkinningPass::end(VkCommandBuffer cmd) {
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  _context->vk().vkCmdPipelineBarrier(
      cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
      VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
      &barrier, 0, nullptr, 0, nullptr);
}

}  // namespace whzengine
