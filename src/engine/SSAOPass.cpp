#include "SSAOPass.h"

#include <glm/glm.hpp>

#include "core/Utils.h"

namespace whzengine {

constexpr uint32_t SSAO_OUTPUT_SET = 0;
constexpr uint32_t BINDING_OUT_SSAO = 0;

constexpr uint32_t INPUT_TEXTURES_SET = 1;
constexpr uint32_t BINDING_GBUFFER_DEPTH = 0;
constexpr uint32_t BINDING_GBUFFER_POS = 1;
constexpr uint32_t BINDING_GBUFFER_NORMAL = 2;

struct PushConstant {
  glm::aligned_mat4 viewProj;
  glm::uvec2 resolution;
  uint32_t frameIdx;
};

void SSAOPass::init(whzcore::Context* ctx, std::shared_ptr<whzcore::Texture> depthTexture,
                    std::shared_ptr<whzcore::Texture> positionTexture,
                    std::shared_ptr<whzcore::Texture> normalTexture) {
  _context = ctx;
  _gbufferDepth = depthTexture;
  _gbufferPosition = positionTexture;
  _gbufferNormal = normalTexture;

  _sampler = _context->createSampler(
      VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      100.0f, "ssao pass default sampler");

  _outSSAOTexture =
      _context->createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                              VkExtent3D{
                                  .width = _context->swapchain()->extent().width,
                                  .height = _context->swapchain()->extent().height,
                                  .depth = 1,
                              },
                              1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true,
                              VK_SAMPLE_COUNT_1_BIT, "SSAO texture");

  auto resourcesPath = utils::getExecutablePath();
  resourcesPath = resourcesPath.parent_path() / "resources/shaders";

  auto shader = _context->createSlangShaderModule((resourcesPath / "ssao.slang").string(),
                                                  VK_SHADER_STAGE_COMPUTE_BIT, "main");

  const std::vector<whzcore::Pipeline::SetDescriptor> setLayout = {
      {
          .set = SSAO_OUTPUT_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{BINDING_OUT_SSAO,
                                               VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
                                               VK_SHADER_STAGE_COMPUTE_BIT},
              },
      },
      {
          .set = INPUT_TEXTURES_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{BINDING_GBUFFER_DEPTH,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_COMPUTE_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_GBUFFER_POS,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_COMPUTE_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_GBUFFER_NORMAL,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_COMPUTE_BIT},
              },
      },
  };

  std::vector<VkPushConstantRange> pushConstants = {
      VkPushConstantRange{
          .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
          .offset = 0,
          .size = sizeof(PushConstant),
      },
  };

  const whzcore::Pipeline::ComputePipelineDescriptor cpDesc = {
      .sets = setLayout,
      .computeShader = shader,
      .pushConstants = pushConstants,
  };

  _pipeline = _context->createComputePipeline(cpDesc, "SSAO Pass Pipeline");

  _pipeline->allocateDescriptors({
      {.set = SSAO_OUTPUT_SET, .count = 1},
      {.set = INPUT_TEXTURES_SET, .count = 1},
  });

  _pipeline->bindResource(SSAO_OUTPUT_SET, BINDING_OUT_SSAO, 0, _outSSAOTexture,
                          VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
  _pipeline->bindResource(INPUT_TEXTURES_SET, BINDING_GBUFFER_DEPTH, 0, _gbufferDepth,
                          _sampler);
  _pipeline->bindResource(INPUT_TEXTURES_SET, BINDING_GBUFFER_POS, 0, _gbufferPosition,
                          _sampler);
  _pipeline->bindResource(INPUT_TEXTURES_SET, BINDING_GBUFFER_NORMAL, 0, _gbufferNormal,
                          _sampler);
}

void SSAOPass::run(VkCommandBuffer cmdBuffer, const glm::aligned_mat4& projMatrix) {
  _pipeline->bind(cmdBuffer);
  PushConstant pc{
      .viewProj = projMatrix,
      .resolution =
          glm::uvec2{
              _context->swapchain()->extent().width,
              _context->swapchain()->extent().height,
          },
      .frameIdx = 0,
  };
  _pipeline->updatePushConstants(cmdBuffer, VK_SHADER_STAGE_COMPUTE_BIT,
                                 sizeof(PushConstant), &pc);

  _pipeline->bindDescriptorSets(
      cmdBuffer, {
                     {.set = SSAO_OUTPUT_SET, .bindIdx = BINDING_OUT_SSAO},
                     {.set = INPUT_TEXTURES_SET, .bindIdx = BINDING_GBUFFER_DEPTH},
                 });

  _pipeline->updateDescriptorSets();

  _outSSAOTexture->transitionImageLayout(cmdBuffer, VK_IMAGE_LAYOUT_GENERAL);

  vkCmdDispatch(cmdBuffer, pc.resolution.x / 16 + 1, pc.resolution.y / 16 + 1, 1);

  _outSSAOTexture->transitionImageLayout(cmdBuffer,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}
}  // namespace whzengine
