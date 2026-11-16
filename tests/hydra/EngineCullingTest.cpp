#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>

#include "core/Pipeline.h"
#include "core/ShaderModule.h"
#include "engine/OffscreenPass.h"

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
  uint32_t visible = 0;
  for (uint32_t i = 0; i < count; ++i) {
    bounds[i] = {glm::vec4(centers[i % 8], 1), glm::vec4(.1f)};
    visible += i % 8 == 0 || i % 8 == 7;
  }
  auto upload = [&](const void* data, size_t bytes, VkBufferUsageFlags usage) {
    auto buffer = context->createPersistentBuffer(bytes, usage);
    buffer->copyDataToBuffer(data, bytes);
    buffer->upload();
    return buffer;
  };
  auto boxes = upload(bounds.data(), bounds.size() * sizeof(Bounds),
                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  for (bool compact : {false, true}) {
    uint32_t stride = compact ? 7 : 5;
    std::vector<uint32_t> commands(count * stride);
    for (uint32_t i = 0; i < count; ++i) {
      commands[i * stride] = i + 1;
      commands[i * stride + 1] = 1;
      commands[i * stride + 2] = i;  // Distinct payload for order-independent checking.
    }
    auto input =
        upload(commands.data(), commands.size() * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    auto output = context->createReadbackBuffer(commands.size() * 4,
                                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    auto counter = context->createReadbackBuffer(
        4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    std::shared_ptr<whzcore::Pipeline> pipeline;
    std::unique_ptr<whzengine::OffscreenPass> fixed;
    std::shared_ptr<whzcore::Buffer> uniform;
    VkDescriptorSet set{};
    if (compact) {
      std::array<glm::vec4, 6> planes{{{1, 0, 0, 1},
                                       {0, 1, 0, 1},
                                       {-1, 0, 0, 1},
                                       {0, -1, 0, 1},
                                       {0, 0, 1, 0},
                                       {0, 0, -1, 1}}};
      uniform = upload(planes.data(), sizeof(planes), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
      auto shader = context->createSlangShaderModule(
          std::string(ENGINE_TEST_SHADERS) + "/cullingCompact.slang",
          VK_SHADER_STAGE_COMPUTE_BIT, "compactMain");
      whzcore::Pipeline::ComputePipelineDescriptor desc;
      desc.computeShader = shader;
      desc.pushConstants = {{VK_SHADER_STAGE_COMPUTE_BIT, 0, 4}};
      for (uint32_t i = 0; i < 5; ++i)
        desc.sets.push_back({i,
                             {{0,
                               i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                      : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                               1, VK_SHADER_STAGE_COMPUTE_BIT}}});
      pipeline = context->createComputePipeline(desc);
      std::array buffers{boxes, input, output, counter, uniform};
      for (uint32_t i = 0; i < buffers.size(); ++i) {
        pipeline->allocateDescriptors({{i, 1}});
        pipeline->bindResource(i, 0, 0, buffers[i], 0, buffers[i]->size(),
                               i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                      : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
      }
      pipeline->updateDescriptorSets();
    } else {
      std::array<unsigned char, 768> frame{};
      const glm::mat4 identity(1);
      const glm::vec4 viewport(0, 0, count, 0);
      std::memcpy(frame.data(), &identity, sizeof(identity));
      std::memcpy(frame.data() + 208, &viewport, sizeof(viewport));
      uniform = upload(frame.data(), frame.size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
      fixed = std::make_unique<whzengine::OffscreenPass>(*context);
      fixed->InitCompute(
          std::string(ENGINE_TEST_SHADERS) + "/culling.slang",
          {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT},
           {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT},
           {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT},
           {7, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT}});
      set = fixed->Allocate();
      fixed->Buffer(set, 0, *input);
      fixed->Buffer(set, 1, *boxes);
      fixed->Buffer(set, 2, *output);
      fixed->Buffer(set, 7, *uniform);
    }
    for (int repeat = 0; repeat < 3; ++repeat) {
      submit([&](VkCommandBuffer cmd) {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        if (compact) {
          context->vk().vkCmdFillBuffer(cmd, counter->vkBuffer(), 0, 4, 0);
          barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
          barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
          context->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                                             &barrier, 0, nullptr, 0, nullptr);
          pipeline->bind(cmd);
          pipeline->bindDescriptorSets(cmd, {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}});
          pipeline->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT, 4, &count);
        } else
          fixed->Bind(cmd, set);
        context->vk().vkCmdDispatch(cmd, (count + 255) / 256, 1, 1);
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        context->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                           VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0,
                                           nullptr, 0, nullptr);
      });
      output->invalidate();
      counter->invalidate();
      auto actual = static_cast<const uint32_t*>(output->map());
      auto actualCount = compact ? *static_cast<const uint32_t*>(counter->map()) : count;
      if (compact && actualCount != visible)
        throw std::runtime_error("Compacted draw count is incorrect");
      std::vector<bool> seen(count);
      for (uint32_t i = 0; i < actualCount; ++i) {
        uint32_t id = actual[i * stride + 2];
        if (id >= count || seen[id])
          throw std::runtime_error("Invalid or duplicate culled command");
        seen[id] = true;
        bool expected = id % 8 == 0 || id % 8 == 7;
        if ((actual[i * stride + 1] != 0) != expected || actual[i * stride] != id + 1)
          throw std::runtime_error(
              "Culled visible set differs from the six-plane reference");
      }
    }
    if (fixed) fixed->Free(set);
    std::cout << "PASS: " << (compact ? "compact" : "fixed-slot")
              << " multi-workgroup culling\n";
  }
}
