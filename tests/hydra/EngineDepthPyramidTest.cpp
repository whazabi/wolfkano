#include <cmath>
#include <iostream>
#include <stdexcept>

#include "core/Buffer.h"
#include "core/Texture.h"
#include "engine/HierarchicalDepthBufferPass.h"
#include "engine/RenderScene.h"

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
  for (auto extent : {glm::uvec2(1, 1), glm::uvec2(1, 17), glm::uvec2(19, 1),
                      glm::uvec2(17, 13), glm::uvec2(32, 16)}) {
    std::vector<float> depth(extent.x * extent.y);
    for (size_t i = 0; i < depth.size(); ++i) depth[i] = float(i % 23) / 23;
    auto source = context->createTexture(
        VK_IMAGE_TYPE_2D, VK_FORMAT_R32_SFLOAT, 0,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        {extent.x, extent.y, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    auto staging =
        context->createStagingBuffer(depth.size() * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    staging->copyDataToBuffer(depth.data(), depth.size() * 4);
    staging->upload();
    submit([&](VkCommandBuffer cmd) {
      whzengine::ExternalImageDesc image{source->vkImage(),
                                         source->vkImageView(),
                                         source->vkFormat(),
                                         {extent.x, extent.y},
                                         VK_IMAGE_LAYOUT_UNDEFINED};
      whzengine::TransitionExternalImage(*context, cmd, image,
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {extent.x, extent.y, 1};
      context->vk().vkCmdCopyBufferToImage(cmd, staging->vkBuffer(), source->vkImage(),
                                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                           &copy);
      image.layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      whzengine::TransitionExternalImage(*context, cmd, image,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    });
    source->setImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    whzengine::HierarchicalDepthBufferPass pass;
    pass.init(context.get(), source, ENGINE_TEST_SHADERS);
    auto pyramid = pass.hierarchicalDepthTexture();
    size_t values = 0;
    auto size = extent;
    std::vector<VkBufferImageCopy> copies;
    std::vector<std::vector<glm::vec2>> expected;
    for (uint32_t mip = 0; mip < pyramid->numMipLevels(); ++mip) {
      VkBufferImageCopy copy{};
      copy.bufferOffset = values * sizeof(glm::vec2);
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
      copy.imageExtent = {size.x, size.y, 1};
      copies.push_back(copy);
      std::vector<glm::vec2> level(size.x * size.y);
      if (!mip) {
        for (size_t i = 0; i < depth.size(); ++i) level[i] = glm::vec2(1 - depth[i]);
      } else {
        const auto previous = copies[mip - 1].imageExtent;
        for (uint32_t y = 0; y < size.y; ++y)
          for (uint32_t x = 0; x < size.x; ++x) {
            glm::vec2 range(1, 0);
            // Include an odd trailing row/column in the overlapping edge footprint.
            for (uint32_t dy = 0; dy < 2 + previous.height % 2; ++dy)
              for (uint32_t dx = 0; dx < 2 + previous.width % 2; ++dx) {
                auto px = std::min(x * 2 + dx, previous.width - 1);
                auto py = std::min(y * 2 + dy, previous.height - 1);
                auto tap = expected.back()[py * previous.width + px];
                range.x = std::min(range.x, tap.x);
                range.y = std::max(range.y, tap.y);
              }
            level[y * size.x + x] = range;
          }
      }
      expected.push_back(std::move(level));
      values += size.x * size.y;
      size = glm::max(size / 2u, glm::uvec2(1));
    }
    auto readback = context->createReadbackBuffer(values * sizeof(glm::vec2),
                                                  VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    // Regenerate the same resource to exercise barriers after previous readers.
    for (int iteration = 0; iteration < 2; ++iteration) {
      submit([&](VkCommandBuffer cmd) {
        pass.generateHierarchicalDepthBuffer(cmd);
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex =
            VK_QUEUE_FAMILY_IGNORED;
        barrier.image = pyramid->vkImage();
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, pyramid->numMipLevels(),
                                    0, 1};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        context->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                                           0, nullptr, 1, &barrier);
        context->vk().vkCmdCopyImageToBuffer(
            cmd, pyramid->vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            readback->vkBuffer(), copies.size(), copies.data());
        pyramid->setImageLayout(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      });
      readback->invalidate();
      auto actual = static_cast<const glm::vec2*>(readback->map());
      size_t offset = 0;
      for (const auto& level : expected)
        for (const auto& value : level) {
          if (glm::any(
                  glm::greaterThan(glm::abs(actual[offset++] - value), glm::vec2(1e-6))))
            throw std::runtime_error("Depth pyramid differs from CPU min/max reference");
        }
    }
    std::cout << "PASS: depth pyramid " << extent.x << "x" << extent.y << "\n";
  }
}
