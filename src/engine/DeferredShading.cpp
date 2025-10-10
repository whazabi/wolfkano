#include "DeferredShading.h"

#include "core/Context.h"
#include "core/Utils.h"

constexpr uint32_t CAMERA_SET = 0;
constexpr uint32_t TEXTURES_SET = 1;
constexpr uint32_t SAMPLER_SET = 2;
constexpr uint32_t STORAGE_BUFFER_SET = 3;

constexpr uint32_t BINDING_0 = 0;
constexpr uint32_t BINDING_1 = 1;
constexpr uint32_t BINDING_2 = 2;
constexpr uint32_t BINDING_3 = 3;
constexpr uint32_t BINDING_4 = 4;

namespace whzengine {

void DeferredShading::init(whzcore::Context* context, uint32_t width, uint32_t height) {
  _context = context;

  initTextures(context, width, height);
  _renderPass = context->createRenderPass(
      {_baseColorTexture, _normalTexture, _emissiveTexture, _specularTexture,
       _positionTexture, _velocityTexture, _depthTexture},
      {VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_CLEAR,
       VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_CLEAR,
       VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_CLEAR,
       VK_ATTACHMENT_LOAD_OP_CLEAR},
      {VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_STORE,
       VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_STORE,
       VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_STORE,
       VK_ATTACHMENT_STORE_OP_STORE},
      {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      VK_PIPELINE_BIND_POINT_GRAPHICS, {}, "Deferred RenderPass");

  _frameBuffer = context->createFramebuffer(
      _renderPass->vkRenderPass(),
      {_baseColorTexture, _normalTexture, _emissiveTexture, _specularTexture,
       _positionTexture, _velocityTexture, _depthTexture},
      nullptr, nullptr, "Deferred Framebuffer");

  const auto exePath = utils::getExecutablePath();
  const auto shaderPath = exePath.parent_path() / "resources/shaders/";

  auto vertexShader =
      context->createShaderModule((shaderPath / "deferred.vert").string(),
                                  VK_SHADER_STAGE_VERTEX_BIT, "deferred.vert");
  auto fragmentShader =
      context->createShaderModule((shaderPath / "deferred.frag").string(),
                                  VK_SHADER_STAGE_FRAGMENT_BIT, "deferred.frag");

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

  std::vector<VkPushConstantRange> pushConstants = {
      VkPushConstantRange{
          .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
          .offset = 0,
          .size = sizeof(DeferredPushConstants),
      },
  };

  const whzcore::Pipeline::GraphicsPipelineDescriptor gDesc = {
      .sets = setLayout,
      .vertexShader = vertexShader,
      .fragmentShader = fragmentShader,
      .pushConstants = pushConstants,
      .dynamicStates =
          {
              VK_DYNAMIC_STATE_VIEWPORT,
              VK_DYNAMIC_STATE_SCISSOR,
          },
      .colorTextureFormats = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT,
                              VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM,
                              VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32G32_SFLOAT},
      .depthTextureFormat = VK_FORMAT_D24_UNORM_S8_UINT,
      .sampleCount = VK_SAMPLE_COUNT_1_BIT,
      .cullMode = VK_CULL_MODE_NONE,
      .viewport = context->swapchain()->extent(),
      .depthTestEnabled = true,
      .depthWriteEnabled = true,
      .depthCompareOp = VK_COMPARE_OP_LESS,
  };

  _pipeline = context->createGraphicsPipeline(gDesc, _renderPass->vkRenderPass(),
                                              "Deferred pipeline");

  _pipeline->allocateDescriptors({{.set = CAMERA_SET, .count = 3},
                                  {.set = TEXTURES_SET, .count = 1},
                                  {.set = SAMPLER_SET, .count = 1},
                                  {.set = STORAGE_BUFFER_SET, .count = 1}});
}

void DeferredShading::render(VkCommandBuffer cmdBuffer, int frameId,
                             const std::vector<whzcore::Pipeline::SetAndBindIndex>& sets,
                             VkBuffer indexBuffer, VkBuffer indirectDrawBuffer,
                             VkBuffer indirectDrawCountBuffer, uint32_t numMeshes,
                             uint32_t bufferSize, bool applyJitter) {
  const std::array<VkClearValue, 7> clearValues = {
      VkClearValue{.color = {0.2f, 0.6f, 0.8f, 1.0f}},
      VkClearValue{.color = {0.0f, 0.0f, 0.0f, 1.0f}},
      VkClearValue{.color = {0.0f, 0.0f, 0.0f, 1.0f}},
      VkClearValue{.color = {0.0f, 0.0f, 0.0f, 1.0f}},
      VkClearValue{.color = {0.0f, 0.0f, 0.0f, 1.0f}},
      VkClearValue{.color = {0.0f, 0.0f, 0.0f, 1.0f}},
      VkClearValue{.depthStencil = {1.0f}},
  };

  const VkRenderPassBeginInfo renderPassInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
      .renderPass = _renderPass->vkRenderPass(),
      .framebuffer = _frameBuffer->vkFramebuffer(),
      .renderArea = {.offset = {0, 0},
                     .extent = {.width = _baseColorTexture->vkExtents().width,
                                .height = _baseColorTexture->vkExtents().height}},
      .clearValueCount = static_cast<uint32_t>(clearValues.size()),
      .pClearValues = clearValues.data(),
  };

  vkCmdBeginRenderPass(cmdBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

  const VkViewport viewport = {
      .x = 0.0f,
      .y = static_cast<float>(_baseColorTexture->vkExtents().height),
      .width = static_cast<float>(_baseColorTexture->vkExtents().width),
      .height = static_cast<float>(_baseColorTexture->vkExtents().height),
      .minDepth = 0.0f,
      .maxDepth = 1.0f};

  vkCmdSetViewport(cmdBuffer, 0, 1, &viewport);
  const VkRect2D scissor = {
      .offset = {0, 0},
      .extent = VkExtent2D{_baseColorTexture->vkExtents().width,
                           _baseColorTexture->vkExtents().height},
  };

  vkCmdSetScissor(cmdBuffer, 0, 1, &scissor);

  DeferredPushConstants pushConstants = {
      .applyJitter = static_cast<uint32_t>(applyJitter),
  };

  _pipeline->bind(cmdBuffer);
  _pipeline->updatePushConstants(cmdBuffer, VK_SHADER_STAGE_VERTEX_BIT,
                                 sizeof(DeferredPushConstants), &pushConstants);
  _pipeline->bindDescriptorSets(cmdBuffer, sets);
  _pipeline->updateDescriptorSets();

  vkCmdBindIndexBuffer(cmdBuffer, indexBuffer, 0, VK_INDEX_TYPE_UINT32);

  vkCmdDrawIndexedIndirectCount(cmdBuffer, indirectDrawBuffer, 0, indirectDrawCountBuffer,
                                0, numMeshes, bufferSize);

  vkCmdEndRenderPass(cmdBuffer);

  _baseColorTexture->setImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  _normalTexture->setImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  _emissiveTexture->setImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  _specularTexture->setImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  _velocityTexture->setImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  _positionTexture->setImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  _depthTexture->setImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void DeferredShading::initTextures(whzcore::Context* context, uint32_t width,
                                   uint32_t height) {
  _baseColorTexture = context->createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
          VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      {
          .width = width,
          .height = height,
          .depth = 1,
      },
      1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT,
      "Deferred BaseColorTexture");

  _normalTexture = context->createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, 0,
      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
          VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      {
          .width = width,
          .height = height,
          .depth = 1,
      },
      1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT,
      "Deferred NormalTexture");

  _emissiveTexture = context->createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, 0,
      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
          VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      {
          .width = width,
          .height = height,
          .depth = 1,
      },
      1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT,
      "Deferred EmissiveTexture");

  _specularTexture = context->createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
          VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      {
          .width = context->swapchain()->extent().width,
          .height = context->swapchain()->extent().height,
          .depth = 1,
      },
      1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT,
      "Deferred SpecularTexture");

  _positionTexture = context->createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, 0,
      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
          VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      {
          .width = width,
          .height = height,
          .depth = 1,
      },
      1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT,
      "Deferred PositionTexture");

  _velocityTexture = context->createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R32G32_SFLOAT, 0,
      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
          VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      {
          .width = width,
          .height = height,
          .depth = 1,
      },
      1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT,
      "Deferred VelocityTexture");

  _depthTexture = context->createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, 0,
                                         VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                             VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                             VK_IMAGE_USAGE_SAMPLED_BIT,
                                         {
                                             .width = width,
                                             .height = height,
                                             .depth = 1,
                                         },
                                         1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
                                         VK_SAMPLE_COUNT_1_BIT, "Deferred DepthTexture");
}
}  // namespace whzengine