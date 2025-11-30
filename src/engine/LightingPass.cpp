#include "LightingPass.h"

#include <glm/glm.hpp>
#include <glm/gtx/type_aligned.hpp>

#include "core/Utils.h"

namespace whzengine {

constexpr uint32_t GBUFFERDATA_SET = 0;

constexpr uint32_t BINDING_WORLDNORMAL = 0;
constexpr uint32_t BINDING_SPECULAR = 1;
constexpr uint32_t BINDING_BASECOLOR = 2;
constexpr uint32_t BINDING_DEPTH = 3;
constexpr uint32_t BINDING_POSITION = 4;
constexpr uint32_t BINDING_AMBIENTOCCLUSION = 5;
constexpr uint32_t BINDING_SHADOWDEPTH = 6;

constexpr uint32_t TRANSFORM_LIGHT_DATA_SET = 1;
constexpr uint32_t BINDING_TRANSFORM = 0;
constexpr uint32_t BINDING_LIGHT = 1;

struct Transforms {
  glm::aligned_mat4 viewProj;
  glm::aligned_mat4 viewProjInv;
  glm::aligned_mat4 viewInv;
};

void LightingPass::init(whzcore::Context* ctx,
                        std::shared_ptr<whzcore::Texture> gBufferNormal,
                        std::shared_ptr<whzcore::Texture> gBufferSpecular,
                        std::shared_ptr<whzcore::Texture> gBufferBaseColor,
                        std::shared_ptr<whzcore::Texture> gBufferPosition,
                        std::shared_ptr<whzcore::Texture> gBufferDepth,
                        std::shared_ptr<whzcore::Texture> ambientOcclusion,
                        std::shared_ptr<whzcore::Texture> shadowDepth) {
  _context = ctx;
  _gBufferNormal = gBufferNormal;
  _gBufferSpecular = gBufferSpecular;
  _gBufferBaseColor = gBufferBaseColor;
  _gBufferPosition = gBufferPosition;
  _gBufferDepth = gBufferDepth;
  _ambientOcclusion = ambientOcclusion;
  _shadowDepth = shadowDepth;
  _width = _context->swapchain()->extent().width;
  _height = _context->swapchain()->extent().height;

  _sampler = _context->createSampler(
      VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      100.0f, "lighting pass default sampler");

  _samplerShadowMap = _context->createSampler(
      VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      1.0f,  // enable these parameter if using sampler2DShadow
      true, VK_COMPARE_OP_LESS, "lighting pass shadow sampler");

  _outLightingTexture =
      _context->createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_B8G8R8A8_UNORM, 0,
                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                  VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                              {
                                  .width = _context->swapchain()->extent().width,
                                  .height = _context->swapchain()->extent().height,
                                  .depth = 1,
                              },
                              1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
                              VK_SAMPLE_COUNT_1_BIT, "LightingPass HDR Buffer");

  _camBuffer = _context->createPersistentBuffer(
      sizeof(Transforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
      "LightingPass LightCamData Uniform Buffer");
  _lightBuffer =
      _context->createPersistentBuffer(sizeof(Light), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                       "LightingPass LightData Uniform Buffer");

  _renderPass = _context->createRenderPass(
      {_outLightingTexture}, {VK_ATTACHMENT_LOAD_OP_CLEAR},
      {VK_ATTACHMENT_STORE_OP_STORE},
      // final layout for all attachments
      {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, VK_PIPELINE_BIND_POINT_GRAPHICS, {},
      "LightingPass RenderPass");

  _frameBuffer =
      _context->createFramebuffer(_renderPass->vkRenderPass(), {_outLightingTexture},
                                  nullptr, nullptr, "LightingPass Framebuffer");

  auto resourcesPath = utils::getExecutablePath();
  resourcesPath = resourcesPath.parent_path() / "resources/shaders";

  //   auto vertex_shader =
  //       _context->createShaderModule((resourcesPath / "fullscreen.vert").string(),
  //                                    VK_SHADER_STAGE_VERTEX_BIT, "fullscreen vertex");
  //   auto fragment_shader =
  //       _context->createShaderModule((resourcesPath / "lighting.frag").string(),
  //                                    VK_SHADER_STAGE_FRAGMENT_BIT, "lighting
  //                                    fragment");

  auto vertex_shader =
      _context->createSlangShaderModule((resourcesPath / "fullscreen.slang").string(),
                                        VK_SHADER_STAGE_VERTEX_BIT, "fullscreen vertex");
  auto fragment_shader = _context->createSlangShaderModule(
      (resourcesPath / "lighting.slang").string(), VK_SHADER_STAGE_FRAGMENT_BIT,
      "lighting fragment");

  const std::vector<whzcore::Pipeline::SetDescriptor> setLayout = {
      {
          .set = GBUFFERDATA_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{BINDING_WORLDNORMAL,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_FRAGMENT_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_SPECULAR,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_FRAGMENT_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_BASECOLOR,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_FRAGMENT_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_DEPTH,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_FRAGMENT_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_POSITION,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_FRAGMENT_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_AMBIENTOCCLUSION,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_FRAGMENT_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_SHADOWDEPTH,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_FRAGMENT_BIT},
              },
      },
      {
          .set = TRANSFORM_LIGHT_DATA_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{BINDING_TRANSFORM,
                                               VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
                                               VK_SHADER_STAGE_FRAGMENT_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_LIGHT,
                                               VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
                                               VK_SHADER_STAGE_FRAGMENT_BIT},
              },
      },
  };

  const whzcore::Pipeline::GraphicsPipelineDescriptor gpDesc = {
      .sets = setLayout,
      .vertexShader = vertex_shader,
      .fragmentShader = fragment_shader,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .colorTextureFormats = {VK_FORMAT_B8G8R8A8_UNORM},
      .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
      .sampleCount = VK_SAMPLE_COUNT_1_BIT,
      .cullMode = VK_CULL_MODE_NONE,
      .viewport = _context->swapchain()->extent(),
      .depthTestEnabled = false,
      .depthWriteEnabled = false,
      .depthCompareOp = VK_COMPARE_OP_ALWAYS,
  };

  _pipeline = _context->createGraphicsPipeline(gpDesc, _renderPass->vkRenderPass(),
                                               "LightingPass Pipeline");

  _pipeline->allocateDescriptors({
      {.set = GBUFFERDATA_SET, .count = 1},
      {.set = TRANSFORM_LIGHT_DATA_SET, .count = 1},
  });
  _pipeline->bindResource(GBUFFERDATA_SET, BINDING_WORLDNORMAL, 0, _gBufferNormal,
                          _sampler);
  _pipeline->bindResource(GBUFFERDATA_SET, BINDING_SPECULAR, 0, _gBufferSpecular,
                          _sampler);
  _pipeline->bindResource(GBUFFERDATA_SET, BINDING_BASECOLOR, 0, _gBufferBaseColor,
                          _sampler);
  _pipeline->bindResource(GBUFFERDATA_SET, BINDING_DEPTH, 0, _gBufferDepth, _sampler);
  _pipeline->bindResource(GBUFFERDATA_SET, BINDING_POSITION, 0, _gBufferPosition,
                          _sampler);
  _pipeline->bindResource(GBUFFERDATA_SET, BINDING_AMBIENTOCCLUSION, 0, _ambientOcclusion,
                          _sampler);

  const bool useSampler2DForShadows = false;

  _pipeline->bindResource(GBUFFERDATA_SET, BINDING_SHADOWDEPTH, 0, _shadowDepth,
                          useSampler2DForShadows ? _sampler : _samplerShadowMap);
  _pipeline->bindResource(TRANSFORM_LIGHT_DATA_SET, BINDING_TRANSFORM, 0, _camBuffer, 0,
                          sizeof(Transforms), VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  _pipeline->bindResource(TRANSFORM_LIGHT_DATA_SET, BINDING_LIGHT, 0, _lightBuffer, 0,
                          sizeof(Light), VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
}

void LightingPass::render(VkCommandBuffer cmdBuf, uint32_t index, const Light& data,
                          const glm::mat4& viewMat, const glm::mat4& projMat) {
  glm::mat4 viewProjMat = projMat * viewMat;
  Transforms transform;
  transform.viewProj = viewProjMat;
  transform.viewProjInv = glm::inverse(viewProjMat);
  transform.viewInv = glm::inverse(viewMat);

  _camBuffer->copyDataToBuffer(&transform, sizeof(Transforms));
  _lightBuffer->copyDataToBuffer(&data, sizeof(Light));

  const std::array<VkClearValue, 1> clearValues = {
      VkClearValue{.color = {0.0f, 1.0f, 0.0f, 1.0f}}};
  const VkRenderPassBeginInfo renderPassInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
      .renderPass = _renderPass->vkRenderPass(),
      .framebuffer = _frameBuffer->vkFramebuffer(),
      .renderArea = {.offset = {0, 0}, .extent = {.width = _width, .height = _height}},
      .clearValueCount = static_cast<uint32_t>(clearValues.size()),
      .pClearValues = clearValues.data(),
  };

  vkCmdBeginRenderPass(cmdBuf, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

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
      .offset = {0, 0},
      .extent = VkExtent2D{_width, _height},
  };

  vkCmdSetScissor(cmdBuf, 0, 1, &scissor);

  _pipeline->bind(cmdBuf);
  _pipeline->bindDescriptorSets(
      cmdBuf, {
                  {.set = GBUFFERDATA_SET, .bindIdx = (uint32_t)0},
                  {.set = TRANSFORM_LIGHT_DATA_SET, .bindIdx = (uint32_t)0},
              });
  _pipeline->updateDescriptorSets();
  vkCmdDraw(cmdBuf, 4, 1, 0, 0);

  vkCmdEndRenderPass(cmdBuf);
  _outLightingTexture->setImageLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

}  // namespace whzengine
