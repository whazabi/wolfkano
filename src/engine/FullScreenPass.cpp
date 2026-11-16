#include "FullScreenPass.h"

#include "core/Utils.h"

namespace whzengine {

struct FullScreenPushConst {
  uint32_t showAsDepth;
};

FullScreenPass::FullScreenPass(bool useDynamicRendering)
    : _useDynamicRendering(useDynamicRendering) {}

void FullScreenPass::init(whzcore::Context* ctx,
                          std::vector<VkFormat> colorTextureFormats,
                          const std::string& shaderDirectory) {
  _context = ctx;
  _width = _context->swapchain()->extent().width;
  _height = _context->swapchain()->extent().height;

  if (!_useDynamicRendering) {
    _renderPass = _context->createRenderPass(
        {_context->swapchain()->texture(0)}, {VK_ATTACHMENT_LOAD_OP_CLEAR},
        {VK_ATTACHMENT_STORE_OP_STORE}, {VK_IMAGE_LAYOUT_PRESENT_SRC_KHR},
        VK_PIPELINE_BIND_POINT_GRAPHICS, {}, "fullscreen render pass");

    _frameBuffers.resize(_context->swapchain()->imageCount());
    for (uint32_t index = 0; index < _context->swapchain()->imageCount(); ++index) {
      _frameBuffers[index] = _context->createFramebuffer(
          _renderPass->vkRenderPass(), {_context->swapchain()->texture(index)}, nullptr,
          nullptr, "swapchain framebuffer");
    }
  }

  const std::filesystem::path resourcesPath(shaderDirectory);

  auto vertexShader =
      _context->createSlangShaderModule((resourcesPath / "fullscreen.slang").string(),
                                        VK_SHADER_STAGE_VERTEX_BIT, "vertexMain");
  auto fragmentShader =
      _context->createSlangShaderModule((resourcesPath / "fullscreen.slang").string(),
                                        VK_SHADER_STAGE_FRAGMENT_BIT, "fragmentMain");

  const std::vector<whzcore::Pipeline::SetDescriptor> setLayout = {
      {
          .set = 0,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{0,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_FRAGMENT_BIT},
              },
      },
  };

  std::vector<VkPushConstantRange> pushConstants = {
      VkPushConstantRange{
          .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
          .offset = 0,
          .size = sizeof(FullScreenPushConst),
      },
  };

  const whzcore::Pipeline::GraphicsPipelineDescriptor gpDesc = {
      .sets = setLayout,
      .vertexShader = vertexShader,
      .fragmentShader = fragmentShader,
      .pushConstants = pushConstants,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .useDynamicRendering = _useDynamicRendering ? true : false,
      .colorTextureFormats = colorTextureFormats,
      .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
      .sampleCount = VK_SAMPLE_COUNT_1_BIT,
      .cullMode = VK_CULL_MODE_NONE,
      .viewport = _context->swapchain()->extent(),
      .depthTestEnabled = false,
  };

  _pipeline = _context->createGraphicsPipeline(
      gpDesc, _useDynamicRendering ? VK_NULL_HANDLE : _renderPass->vkRenderPass(),
      "fullscreen pass pipeline");

  _pipeline->allocateDescriptors({
      {.set = 0, .count = 1},
  });
}

void FullScreenPass::render(VkCommandBuffer cmdBuf, uint32_t index, bool showAsDepth) {
  const std::array<VkClearValue, 1> clearValues = {
      VkClearValue{.color = {0.0, 1.0, 0.0, 0.0f}}};

  if (!_useDynamicRendering) {
    const VkRenderPassBeginInfo renderPassInfo = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = _renderPass->vkRenderPass(),
        .framebuffer = _frameBuffers[index]->vkFramebuffer(),
        .renderArea = {.offset = {0, 0},
                       .extent =
                           {
                               .width = _width,
                               .height = _height,
                           }},
        .clearValueCount = static_cast<uint32_t>(clearValues.size()),
        .pClearValues = clearValues.data(),
    };

    vkCmdBeginRenderPass(cmdBuf, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
  } else {
    const whzcore::DynamicRendering::AttachmentDescription colorAttachmentDesc{
        .imageView = _context->swapchain()->texture(index)->vkImageView(),
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .resolveModeFlagBits = VK_RESOLVE_MODE_NONE,
        .resolveImageView = VK_NULL_HANDLE,
        .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = clearValues[0],
    };

    whzcore::DynamicRendering::beginRenderingCmd(
        cmdBuf, _context->swapchain()->texture(index)->vkImage(), 0,
        {{0, 0},
         {_context->swapchain()->texture(index)->vkExtents().width,
          _context->swapchain()->texture(index)->vkExtents().height}},
        1, 0, {colorAttachmentDesc}, nullptr, nullptr);
  }

  const VkViewport viewport = {
      .x = 0.0f,
      .y = static_cast<float>(_height),
      .width = static_cast<float>(_width),
      .height = -static_cast<float>(_height),
      .minDepth = 0.0f,
      .maxDepth = 1.0f,
  };

  vkCmdSetViewport(cmdBuf, 0, 1, &viewport);
  const VkRect2D scissor = {
      .offset =
          {
              0,
              0,
          },
      .extent = VkExtent2D{_width, _height},
  };

  vkCmdSetScissor(cmdBuf, 0, 1, &scissor);

  FullScreenPushConst pushConst;
  pushConst.showAsDepth = showAsDepth;
  _pipeline->updatePushConstants(cmdBuf, VK_SHADER_STAGE_FRAGMENT_BIT,
                                 sizeof(FullScreenPushConst), &pushConst);

  _pipeline->bind(cmdBuf);
  _pipeline->bindDescriptorSets(cmdBuf, {
                                            {.set = 0, .bindIdx = (uint32_t)0},
                                        });
  _pipeline->updateDescriptorSets();
  vkCmdDraw(cmdBuf, 4, 1, 0, 0);

  if (!_useDynamicRendering) {
    vkCmdEndRenderPass(cmdBuf);
  } else {
    whzcore::DynamicRendering::endRenderingCmd(
        cmdBuf, _context->swapchain()->texture(index)->vkImage(),
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_UNDEFINED);
  }
}
}  // namespace whzengine
