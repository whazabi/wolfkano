#include "ShadowPass.h"

#include "core/Utils.h"

namespace whzengine {

constexpr uint32_t CAMERA_SET = 0;
constexpr uint32_t TEXTURES_SET = 1;
constexpr uint32_t SAMPLER_SET = 2;
constexpr uint32_t STORAGE_BUFFER_SET = 3;

constexpr uint32_t BINDING_0 = 0;
constexpr uint32_t BINDING_1 = 1;
constexpr uint32_t BINDING_2 = 2;
constexpr uint32_t BINDING_3 = 3;

void ShadowPass::init(whzcore::Context* ctx) {
  _context = ctx;
  initTextures(_context);
  _renderPass = _context->createRenderPass(
      {_depthTexture}, {VK_ATTACHMENT_LOAD_OP_CLEAR}, {VK_ATTACHMENT_STORE_OP_STORE},
      {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, VK_PIPELINE_BIND_POINT_GRAPHICS, {},
      "ShadowMapPass");
  _frameBuffer = _context->createFramebuffer(_renderPass->vkRenderPass(), {_depthTexture},
                                             nullptr, nullptr, "ShadowMap_FB");

  auto resourcesPath = utils::getExecutablePath();
  resourcesPath = resourcesPath.parent_path() / "resources/shaders";

  auto vertex_shader =
      _context->createSlangShaderModule((resourcesPath / "shadowPass.slang").string(),
                                        VK_SHADER_STAGE_VERTEX_BIT, "vertexMain");
  auto fragment_shader =
      _context->createSlangShaderModule((resourcesPath / "shadowPass.slang").string(),
                                        VK_SHADER_STAGE_FRAGMENT_BIT, "fragmentMain");

  const std::vector<whzcore::Pipeline::SetDescriptor> setLayout = {
      {
          .set = CAMERA_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{
                      0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
                      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT},
              },
      },
      {
          .set = TEXTURES_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{
                      0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000,
                      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT},
              },
      },
      {
          .set = SAMPLER_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{
                      0, VK_DESCRIPTOR_TYPE_SAMPLER, 1000,
                      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT},
              },
      },
      {
          .set = STORAGE_BUFFER_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{
                      0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4,
                      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT},
              },
      },
  };

  const whzcore::Pipeline::GraphicsPipelineDescriptor gpDesc = {
      .sets = setLayout,
      .vertexShader = vertex_shader,
      .fragmentShader = fragment_shader,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .colorTextureFormats = {},
      .depthTextureFormat = VK_FORMAT_D24_UNORM_S8_UINT,
      .sampleCount = VK_SAMPLE_COUNT_1_BIT,
      .cullMode = VK_CULL_MODE_FRONT_BIT,
      .viewport =
          VkExtent2D{_depthTexture->vkExtents().width, _depthTexture->vkExtents().height},
      .depthTestEnabled = true,
      .depthWriteEnabled = true,
      .depthCompareOp = VK_COMPARE_OP_LESS,
  };

  _pipeline = _context->createGraphicsPipeline(gpDesc, _renderPass->vkRenderPass(),
                                               "ShadowMap pipeline");

  _pipeline->allocateDescriptors({
      {.set = CAMERA_SET, .count = _context->swapchain()->imageCount()},
      {.set = TEXTURES_SET, .count = 1},
      {.set = SAMPLER_SET, .count = 1},
      {.set = STORAGE_BUFFER_SET, .count = 1},
  });
}

void ShadowPass::render(VkCommandBuffer cmdBuf, int frameId,
                        const std::vector<whzcore::Pipeline::SetAndBindIndex>& sets,
                        VkBuffer indexBuffer, VkBuffer indirectDrawBuffer,
                        uint32_t numMeshes, uint32_t bufferSize) {
  const std::array<VkClearValue, 1> clearValue = {VkClearValue{.depthStencil = {1.0f}}};
  const VkRenderPassBeginInfo renderpassInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
      .renderPass = _renderPass->vkRenderPass(),
      .framebuffer = _frameBuffer->vkFramebuffer(),
      .renderArea = {.offset =
                         {
                             0,
                             0,
                         },
                     .extent = {.width = _depthTexture->vkExtents().width,
                                .height = _depthTexture->vkExtents().height}},
      .clearValueCount = static_cast<uint32_t>(clearValue.size()),
      .pClearValues = clearValue.data(),
  };

  vkCmdBeginRenderPass(cmdBuf, &renderpassInfo, VK_SUBPASS_CONTENTS_INLINE);

  const VkViewport viewport = {
      .x = 0.0f,
      .y = static_cast<float>(_depthTexture->vkExtents().height),
      .width = static_cast<float>(_depthTexture->vkExtents().width),
      .height = -static_cast<float>(_depthTexture->vkExtents().height),
      .minDepth = 0.0f,
      .maxDepth = 1.0f,
  };

  vkCmdSetViewport(cmdBuf, 0, 1, &viewport);
  const VkRect2D scissor = {
      .offset = {0, 0},
      .extent =
          VkExtent2D{_depthTexture->vkExtents().width, _depthTexture->vkExtents().height},
  };

  vkCmdSetScissor(cmdBuf, 0, 1, &scissor);
  _pipeline->bind(cmdBuf);
  _pipeline->bindDescriptorSets(cmdBuf, sets);
  _pipeline->updateDescriptorSets();

  vkCmdBindIndexBuffer(cmdBuf, indexBuffer, 0, VK_INDEX_TYPE_UINT32);
  vkCmdDrawIndexedIndirect(cmdBuf, indirectDrawBuffer, 0, numMeshes, bufferSize);

  vkCmdEndRenderPass(cmdBuf);
  _depthTexture->setImageLayout(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
}

void ShadowPass::initTextures(whzcore::Context* ctx) {
  _depthTexture =
      ctx->createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, 0,
                         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                             VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         {
                             .width = ctx->swapchain()->extent().width * 4,
                             .height = ctx->swapchain()->extent().height * 4,
                             .depth = 1,
                         },
                         1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
                         VK_SAMPLE_COUNT_1_BIT, "ShadowMap DepthBuffer");
}
}  // namespace whzengine
