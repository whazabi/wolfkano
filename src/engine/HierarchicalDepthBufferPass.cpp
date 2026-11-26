#include "HierarchicalDepthBufferPass.h"

#include <algorithm>
#include <array>

#include "core/Texture.h"
namespace whzengine {
struct HierarchicalDepthPushConst {
  glm::uvec2 current, previous;
  int32_t index;
};
static_assert(sizeof(HierarchicalDepthPushConst) == 20);
HierarchicalDepthBufferPass::~HierarchicalDepthBufferPass() {
  if (_pipeline)
    for (auto set : _sets) _pipeline->freeDescriptorSet(set);
}
void HierarchicalDepthBufferPass::init(whzcore::Context* ctx,
                                       std::shared_ptr<whzcore::Texture> depthTexture,
                                       const std::string& shaderDirectory) {
  using whzcore::Pipeline;
  if (_pipeline)
    for (auto set : _sets) _pipeline->freeDescriptorSet(set);
  _sets.clear();
  _views.clear();
  _context = ctx;
  _depthTexture = std::move(depthTexture);
  _sampler = ctx->createSampler(
      VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 100);
  _outDepthTexture = ctx->createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R32G32_SFLOAT, 0,
      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
          VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      _depthTexture->vkExtents(), 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true);
  constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
  const auto shader = ctx->createSlangShaderModule(
      shaderDirectory + "/hierarchicaldepthgen.slang", compute, "main");
  _pipeline = ctx->createComputePipeline({
      .sets = {{0,
                {
                    {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute},
                    {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute},
                    {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute},
                }}},
      .computeShader = shader,
      .pushConstants = {{compute, 0, sizeof(HierarchicalDepthPushConst)}},
      .descriptorSetMode = Pipeline::DescriptorSetMode::Recyclable,
  });
  _views = _outDepthTexture->generateViewForMips();
  for (const auto& view : _views) {
    auto set = _pipeline->allocateDescriptorSet();
    _sets.push_back(set);
    const VkDescriptorImageInfo mip{VK_NULL_HANDLE, *view, VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorImageInfo depth{_sampler->vkSampler(), _depthTexture->vkImageView(),
                                      _depthTexture->vkLayout()};
    const VkDescriptorImageInfo pyramid{
        _sampler->vkSampler(), _outDepthTexture->vkImageView(), VK_IMAGE_LAYOUT_GENERAL};
    const std::array writes{
        Pipeline::imageDescriptorWrite(set, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                       std::span(&mip, 1)),
        Pipeline::imageDescriptorWrite(set, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       std::span(&depth, 1)),
        Pipeline::imageDescriptorWrite(set, 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       std::span(&pyramid, 1))};
    _pipeline->updateDescriptorSets(writes);
  }
}
void HierarchicalDepthBufferPass::generateHierarchicalDepthBuffer(VkCommandBuffer cmd) {
  const auto& v = _context->vk();
  // Include previous readers/writers if regenerating the pyramid.
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.oldLayout = _outDepthTexture->vkLayout();
  barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = _outDepthTexture->vkImage();
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, uint32_t(_sets.size()), 0, 1};
  barrier.srcAccessMask = barrier.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED
                              ? 0
                              : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
  v.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &barrier);
  glm::uvec2 current(_outDepthTexture->vkExtents().width,
                     _outDepthTexture->vkExtents().height);
  auto previous = current;
  for (uint32_t i = 0; i < _sets.size(); ++i) {
    _pipeline->bind(cmd);
    _pipeline->bindDescriptorSets(cmd, std::span(&_sets[i], 1));
    HierarchicalDepthPushConst pc{current, previous, int32_t(i)};
    _pipeline->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(pc), &pc);
    v.vkCmdDispatch(cmd, (current.x + 15) / 16, (current.y + 15) / 16, 1);
    barrier.oldLayout = barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, i, 1, 0, 1};
    v.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &barrier);
    previous = current;
    current = glm::max(current / 2u, glm::uvec2(1));
  }
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, uint32_t(_sets.size()), 0, 1};
  barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  v.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1,
                         &barrier);
  _outDepthTexture->setImageLayout(barrier.newLayout);
}
}  // namespace whzengine
