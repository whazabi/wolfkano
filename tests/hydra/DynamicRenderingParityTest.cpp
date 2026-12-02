#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <iostream>

#include "core/DynamicRendering.h"
#include "core/FrameBuffer.h"
#include "core/ShaderModule.h"
#include "engine/Renderer.h"

int main() {
  whzcore::Context context(nullptr, {}, {}, {}, VK_QUEUE_GRAPHICS_BIT);
  const auto& vk = context.vk();
  const VkExtent2D extent{32, 32};
  constexpr size_t pixels = 32 * 32;
  const std::vector<VkFormat> formats{VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R32_SINT,
                                      VK_FORMAT_D32_SFLOAT};
  const std::vector<VkImageLayout> layouts{
      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
  std::vector<std::shared_ptr<whzcore::Texture>> attachments;
  std::array<whzengine::ExternalImageDesc, 3> images;
  for (size_t i = 0; i < images.size(); ++i) {
    const uint32_t usage = i == 2 ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                  : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    auto texture = context.createTexture(
        VK_IMAGE_TYPE_2D, formats[i], 0, usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    images[i] = {texture->vkImage(), texture->vkImageView(), formats[i], extent,
                 VK_IMAGE_LAYOUT_UNDEFINED};
    texture->setImageLayout(layouts[i]);
    attachments.push_back(std::move(texture));
  }
  const std::vector<VkAttachmentStoreOp> store(3, VK_ATTACHMENT_STORE_OP_STORE);
  const auto clear =
      context.createRenderPass(attachments, {3, VK_ATTACHMENT_LOAD_OP_CLEAR}, store,
                               layouts, VK_PIPELINE_BIND_POINT_GRAPHICS);
  const auto load =
      context.createRenderPass(attachments, {3, VK_ATTACHMENT_LOAD_OP_LOAD}, store,
                               layouts, VK_PIPELINE_BIND_POINT_GRAPHICS);
  const auto framebuffer = context.createFramebuffer(
      clear->vkRenderPass(), {attachments[0], attachments[1]}, attachments[2], nullptr);
  const auto vs =
      context.createShaderModule(PARITY_SHADER, VK_SHADER_STAGE_VERTEX_BIT, "vertexMain");
  const auto fs = context.createShaderModule(PARITY_SHADER, VK_SHADER_STAGE_FRAGMENT_BIT,
                                             "fragmentMain");
  struct Draw {
    float offset, depth;
    int id;
  };
  const VkShaderStageFlags stages =
      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  whzcore::Pipeline::GraphicsPipelineDescriptor desc;
  desc.vertexShader = vs;
  desc.fragmentShader = fs;
  desc.colorTextureFormats = {formats[0], formats[1]};
  desc.depthTextureFormat = formats[2];
  desc.pushConstants = {{stages, 0, sizeof(Draw)}};
  desc.viewport = extent;
  desc.cullMode = VK_CULL_MODE_NONE;
  desc.depthCompareOp = whzengine::kDepthCompareOp;
  const auto dynamic = context.createGraphicsPipeline(desc);
  desc.renderPass = clear->vkRenderPass();
  const auto legacy = context.createGraphicsPipeline(desc);
  auto queue = context.createGraphicsCommandQueue(1, 1);
  const auto readback = context.createReadbackBuffer(pixels * 3 * sizeof(uint32_t),
                                                     VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  const std::array<VkClearValue, 3> clears{{{.color = {.float32 = {0, 0, 0, 1}}},
                                            {.color = {.int32 = {-1, 0, 0, 0}}},
                                            {.depthStencil = {whzengine::kDepthClear, 0}}}};
  const std::array<VkImageView, 2> colors{images[0].view, images[1].view};

  auto render = [&](bool useDynamic) {
    auto cmd = queue.startRecordCommands();
    for (int pass = 0; pass < 2; ++pass) {
      for (size_t i = 0; i < images.size(); ++i) {
        whzengine::TransitionExternalImage(context, cmd, images[i], layouts[i]);
        images[i].layout = layouts[i];
      }
      const auto& pipeline = useDynamic ? dynamic : legacy;
      if (useDynamic) {
        whzcore::DynamicRendering::beginRenderingCmd(
            vk, cmd, extent, colors, images[2].view, clears,
            pass == 0 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD);
      } else {
        const VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                                         nullptr,
                                         (pass == 0 ? clear : load)->vkRenderPass(),
                                         framebuffer->vkFramebuffer(),
                                         {{0, 0}, extent},
                                         clears.size(),
                                         clears.data()};
        vk.vkCmdBeginRenderPass(cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
      }
      pipeline->bind(cmd);
      const Draw draw = pass == 0 ? Draw{0.0f, 0.75f, 7} : Draw{0.40f, 0.25f, 9};
      pipeline->updatePushConstants(cmd, stages, sizeof(draw), &draw);
      vk.vkCmdDraw(cmd, 3, 1, 0, 0);
      if (useDynamic)
        vk.vkCmdEndRendering(cmd);
      else
        vk.vkCmdEndRenderPass(cmd);
    }
    for (size_t i = 0; i < images.size(); ++i) {
      whzengine::TransitionExternalImage(context, cmd, images[i],
                                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      images[i].layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      VkBufferImageCopy copy{};
      copy.bufferOffset = i * pixels * sizeof(uint32_t);
      copy.imageSubresource = {
          i == 2 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {extent.width, extent.height, 1};
      vk.vkCmdCopyImageToBuffer(cmd, images[i].image, images[i].layout,
                                readback->vkBuffer(), 1, &copy);
    }
    queue.endRecordCommands(cmd);
    const VkSubmitInfo submit{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                              .commandBufferCount = 1,
                              .pCommandBuffers = &cmd};
    queue.submit(&submit);
    queue.waitForCompletion();
    std::array<uint32_t, pixels * 3> result;
    const auto data = readback->map();
    readback->invalidate();
    std::memcpy(result.data(), data, sizeof(result));
    readback->unmap();
    return result;
  };

  const auto reference = render(false);
  const auto result = render(true);
  const size_t center = pixels / 2 + extent.width / 2;
  if (result != reference || result[pixels] != UINT32_MAX ||
      result[pixels + center] != 7 ||
      std::bit_cast<float>(result[pixels * 2 + center]) != 0.75f ||
      std::find(result.begin() + pixels, result.begin() + 2 * pixels, 9) ==
          result.begin() + 2 * pixels) {
    std::cerr
        << "Dynamic rendering differs from legacy render-pass color, depth or IDs\n";
    return 1;
  }
  std::cout << "PASS: dynamic and legacy attachment clear, load and depth produce "
               "identical images\n";
}
