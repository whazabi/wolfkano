#include "HierarchicalDepthBufferPass.h"

#include "core/Utils.h"

namespace whzengine {

constexpr uint32_t HIERARCHICALDEPTH_SET = 0;
constexpr uint32_t BINDING_OUT_HIER_DEPTH_TEXTURE = 0;
constexpr uint32_t BINDING_DEPTH_TEXTURE = 1;
constexpr uint32_t BINDING_PREV_HIER_DEPTH_TEXTURE = 2;

struct HierarchicalDepthPushConst {
  glm::uvec2 currMipDimensions;
  glm::uvec2 prevMipDimensions;
  int32_t mipLevelIndex;
};

void HierarchicalDepthBufferPass::init(whzcore::Context* ctx,
                                       std::shared_ptr<whzcore::Texture> depthTexture) {
  _context = ctx;
  _depthTexture = depthTexture;

  _sampler = _context->createSampler(
      VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      100.0f, "default sampler");

  _outDepthTexture =
      _context->createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_R32G32_SFLOAT, 0,
                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                              VkExtent3D{.width = _context->swapchain()->extent().width,
                                         .height = _context->swapchain()->extent().height,
                                         .depth = 1},
                              1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true,
                              VK_SAMPLE_COUNT_1_BIT, "Hierarchical Depth Texture");

  auto resourcesPath = utils::getExecutablePath();
  resourcesPath = resourcesPath.parent_path() / "resources/shaders";

  auto shader = _context->createShaderModule(
      (resourcesPath / "hierarchicaldepthgen.comp").string(), VK_SHADER_STAGE_COMPUTE_BIT,
      "hierarchical depth compute shader");

  const std::vector<whzcore::Pipeline::SetDescriptor> setLayout = {
      {
          .set = HIERARCHICALDEPTH_SET,
          .bindings =
              {
                  VkDescriptorSetLayoutBinding{
                      BINDING_OUT_HIER_DEPTH_TEXTURE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                      _outDepthTexture->numMipLevels(), VK_SHADER_STAGE_COMPUTE_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_DEPTH_TEXTURE,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_COMPUTE_BIT},
                  VkDescriptorSetLayoutBinding{BINDING_PREV_HIER_DEPTH_TEXTURE,
                                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               1, VK_SHADER_STAGE_COMPUTE_BIT},
              },
      },
  };

  std::vector<VkPushConstantRange> pushConstants = {
      VkPushConstantRange{
          .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
          .offset = 0,
          .size = sizeof(HierarchicalDepthPushConst),
      },
  };

  const VkSpecializationMapEntry specMap = {
      .constantID = 0, .offset = 0, .size = sizeof(int32_t)};

  int32_t numMips = _outDepthTexture->numMipLevels();

  const whzcore::Pipeline::ComputePipelineDescriptor desc = {
      .sets = setLayout,
      .computeShader = shader,
      .pushConstants = pushConstants,
      .specializationConstants = {specMap},
      .specializationData = &numMips,
  };

  _pipeline = _context->createComputePipeline(desc, "main");

  _pipeline->allocateDescriptors({
      {.set = HIERARCHICALDEPTH_SET, .count = 1},
  });

  _depthTexturePerMipImageViews = _outDepthTexture->generateViewForMips();

  _pipeline->bindResource(
      HIERARCHICALDEPTH_SET, BINDING_OUT_HIER_DEPTH_TEXTURE, 0,
      std::span<std::shared_ptr<VkImageView>>(_depthTexturePerMipImageViews),
      VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);

  _pipeline->bindResource(HIERARCHICALDEPTH_SET, BINDING_DEPTH_TEXTURE, 0, _depthTexture,
                          _sampler);

  _pipeline->bindResource(HIERARCHICALDEPTH_SET, BINDING_PREV_HIER_DEPTH_TEXTURE, 0,
                          _outDepthTexture, _sampler);
}

void HierarchicalDepthBufferPass::generateHierarchicalDepthBuffer(VkCommandBuffer cmd) {
  _pipeline->bind(cmd);

  _pipeline->bindDescriptorSets(
      cmd, {
               {.set = HIERARCHICALDEPTH_SET, .bindIdx = BINDING_OUT_HIER_DEPTH_TEXTURE},
           });
  _pipeline->updateDescriptorSets();

  _outDepthTexture->transitionImageLayout(cmd, VK_IMAGE_LAYOUT_GENERAL);

  glm::uvec2 currMipDim(_outDepthTexture->vkExtents().width,
                        _outDepthTexture->vkExtents().height);

  auto prevMipDim = currMipDim;

  for (int32_t i = 0; i < _outDepthTexture->numMipLevels(); ++i) {
    HierarchicalDepthPushConst pushConst{
        .currMipDimensions = currMipDim,
        .prevMipDimensions = prevMipDim,
        .mipLevelIndex = i,
    };

    if (i != 0) {
      prevMipDim /= 2;
      prevMipDim.x = std::max(prevMipDim.x, 1u);
      prevMipDim.y = std::max(prevMipDim.y, 1u);
    }

    currMipDim /= 2;
    currMipDim.x = std::max(currMipDim.x, 1u);
    currMipDim.y = std::max(currMipDim.y, 1u);

    _pipeline->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT,
                                   sizeof(HierarchicalDepthPushConst), &pushConst);

    vkCmdDispatch(cmd, pushConst.currMipDimensions.x / 16 + 1,
                  pushConst.currMipDimensions.y / 16 + 1, 1);

    if (i != _outDepthTexture->numMipLevels() - 1) {
      // insert barrier since we need to access  previous mip level

      VkImageMemoryBarrier barrier{
          .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
          .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
          .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
          .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
          .newLayout = VK_IMAGE_LAYOUT_GENERAL,
          .image = _outDepthTexture->vkImage(),
          .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                               .baseMipLevel = uint32_t(i),
                               .levelCount = 1,
                               .baseArrayLayer = 0,
                               .layerCount = 1},
      };

      vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &barrier);
    }
  }

  _outDepthTexture->transitionImageLayout(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

}  // namespace whzengine