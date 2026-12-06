#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

#include "engine/CullingComputePass.h"
#include "engine/MeshData.h"

int main(int argc, char**) {
  auto context = std::make_shared<whzcore::Context>(
      nullptr,
      argc > 1 ? std::vector<std::string>{"VK_LAYER_KHRONOS_validation"}
               : std::vector<std::string>{},
      std::vector<std::string>{}, std::vector<std::string>{},
      VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
  auto queue = context->createGraphicsCommandQueue(1, 1);
  auto submit = [&](auto record) {
    auto cmd = queue.getCmdBufferToBegin();
    record(cmd);
    queue.endCmdBuffer(cmd);
    VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    info.commandBufferCount = 1;
    info.pCommandBuffers = &cmd;
    queue.submit(&info);
    queue.waitForCompletion();
  };
  constexpr uint32_t count = 1025;  // Five workgroups, including a partial group.
  struct Bounds {
    glm::vec4 center, extents;
  };
  std::vector<Bounds> bounds(count);
  const std::array<glm::vec3, 8> centers{{{0, 0, .5f},
                                          {-2, 0, .5f},
                                          {2, 0, .5f},
                                          {0, -2, .5f},
                                          {0, 2, .5f},
                                          {0, 0, -2},
                                          {0, 0, 2},
                                          {1.05f, 0, .5f}}};
  for (uint32_t i = 0; i < count; ++i) {
    bounds[i] = {glm::vec4(centers[i % 8], 1), glm::vec4(.1f)};
  }
  auto upload = [&](const void* data, size_t bytes, VkBufferUsageFlags usage) {
    auto buffer = context->createPersistentBuffer(bytes, usage);
    buffer->copyDataToBuffer(data, bytes);
    buffer->upload();
    return buffer;
  };
  auto boxes = upload(bounds.data(), bounds.size() * sizeof(Bounds),
                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  // SurfaceDrawCommand: indirect command, meshId, material, bin. Bounds are
  // indexed by meshId, which is a permutation of the command index here, and
  // the commands are spread over three bins in no particular order.
  using DrawRecord = std::array<uint32_t, 8>;
  static_assert(sizeof(DrawRecord) == sizeof(whzengine::SurfaceDrawCommand));
  constexpr uint32_t bins = 3;
  std::vector<DrawRecord> commands(count);
  std::vector<uint32_t> commandOfMesh(count);
  std::array<uint32_t, bins + 1> binFirst{};
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t mesh = i * 7 % count, bin = i * i % bins;
    commands[i] = {i + 1, i == 0 ? 0u : 2u, i * 3, i * 4, i * 5, mesh, i % 3, bin};
    commandOfMesh[mesh] = i;
    ++binFirst[bin + 1];
  }
  for (uint32_t b = 1; b <= bins; ++b) binFirst[b] += binFirst[b - 1];
  const size_t commandBytes = commands.size() * sizeof(DrawRecord);
  auto input = upload(commands.data(), commandBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  auto output = context->createReadbackBuffer(commandBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  auto counter = context->createReadbackBuffer(
      2 * bins * sizeof(uint32_t),
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  whzengine::CullingComputePass culling;
  culling.initPipeline(*context, ENGINE_TEST_SHADERS);
  auto pipeline = culling.pipeline();
  std::array<glm::vec4, 6> planes{{{1, 0, 0, 1},
                                  {0, 1, 0, 1},
                                  {-1, 0, 0, 1},
                                  {0, -1, 0, 1},
                                  {0, 0, 1, 0},
                                  {0, 0, -1, 1}}};
  auto uniform = upload(planes.data(), sizeof(planes), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
  std::array buffers{boxes, input, output, counter, uniform};
  whzengine::CullingComputePass::DescriptorSets sets{};
  constexpr auto frustumSet = whzengine::CullingComputePass::CAMERA_FRUSTUM_SET;
  for (uint32_t i = 0; i < sets.size(); ++i) {
    sets[i] = pipeline->allocateDescriptorSet(i);
    const auto type = i == frustumSet ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                      : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    pipeline->updateBufferDescriptor(sets[i], 0, type, *buffers[i]);
  }

  auto expectInvalidWrite = [](auto&& write, std::string_view message) {
    try {
      write();
    } catch (const std::invalid_argument& error) {
      if (std::string_view(error.what()).find(message) != std::string_view::npos) return;
      throw;
    }
    throw std::runtime_error("Invalid descriptor write was accepted");
  };
  using whzengine::CullingComputePass;
  const VkDescriptorBufferInfo boxInfo{boxes->vkBuffer(), 0, boxes->size()};
  const auto boxInfos = std::span(&boxInfo, 1);
  const char* boxName = CullingComputePass::setParameters[CullingComputePass::MESH_BBOX_SET];
  expectInvalidWrite([&] {
    // Both sets have a storage buffer at binding 0, so the set number matters.
    pipeline->descriptorWrite(sets[CullingComputePass::INPUT_INDIRECT_BUFFER_SET], boxName,
                              boxInfos);
  }, "written to a set 1");
  expectInvalidWrite([&] {
    const auto write = pipeline->descriptorWrite(sets[CullingComputePass::MESH_BBOX_SET], boxName,
                                                 boxInfos, std::numeric_limits<uint32_t>::max());
    pipeline->updateDescriptorSets(std::span(&write, 1));
  }, "write past the 1 elements of 'meshBboxDatas'");

  // Fill two pools (16 frustum sets each, including the original set), then
  // make room in the older pool while keeping the newer one full.
  std::array<VkDescriptorSet, 31> extraFrustums{};
  for (auto& set : extraFrustums) set = pipeline->allocateDescriptorSet(frustumSet);
  const auto recycled = std::span(extraFrustums).first<8>();
  for (auto set : recycled) pipeline->freeDescriptorSet(set);
  for (auto& set : recycled) set = pipeline->allocateDescriptorSet(frustumSet);
  for (auto set : {extraFrustums.front(), extraFrustums.back()})
    pipeline->updateBufferDescriptor(set, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, *uniform);
  size_t iteration = 0;
  for (float leftPlane : {1.f, -.5f, -4.f, 1.f}) {
    // Reuse the counter across dispatches with different visible counts, including zero.
    planes[0].w = leftPlane;
    uniform->copyDataToBuffer(planes.data(), sizeof(planes));
    uniform->upload();
    auto dispatchSets = sets;
    dispatchSets[frustumSet] = iteration++ % 2 ? extraFrustums.front() : extraFrustums.back();
    submit([&](VkCommandBuffer cmd) {
      culling.record(cmd, dispatchSets, *counter, count, binFirst);
      VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      context->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                                 VK_PIPELINE_STAGE_TRANSFER_BIT,
                                         VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0,
                                         nullptr, 0, nullptr);
    });
    counter->invalidate();
    std::array<uint32_t, bins> expectedCount{};
    std::vector<bool> expected(count);  // Indexed by meshId.
    for (uint32_t mesh = 0; mesh < count; ++mesh) {
      const uint32_t i = commandOfMesh[mesh];
      expected[mesh] = i != 0 && leftPlane > -4.f &&
                       (mesh % 8 == 7 || (leftPlane > 0.f && mesh % 8 == 0));
      expectedCount[commands[i][7]] += expected[mesh];
    }
    const auto* counts = static_cast<const uint32_t*>(counter->map());
    for (uint32_t b = 0; b < bins; ++b)
      if (counts[b] != expectedCount[b] || counts[bins + b] != binFirst[b])
        throw std::runtime_error("GPU bin count differs from the frustum reference");

    output->invalidate();
    auto actual = static_cast<const DrawRecord*>(output->map());
    for (uint32_t b = 0; b < bins; ++b)
      for (uint32_t k = 0; k < expectedCount[b]; ++k) {
        const auto& record = actual[binFirst[b] + k];
        const uint32_t meshId = record[5];
        if (meshId >= count || !expected[meshId] || record[7] != b ||
            record != commands[commandOfMesh[meshId]])
          throw std::runtime_error(
              "Compacted draw or metadata differs from the frustum reference");
        expected[meshId] = false;
      }
  }
  for (auto set : extraFrustums) pipeline->freeDescriptorSet(set);
  for (auto set : sets) pipeline->freeDescriptorSet(set);
  std::cout << "PASS: binned multi-workgroup culling by meshId, counter reset and "
               "descriptor validation and recycling\n";
}
