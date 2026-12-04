#include "ShadowNearestPass.h"

#include <algorithm>
#include <array>
#include <span>

#include "core/Utils.h"

namespace whzengine {
namespace {
using whzcore::Pipeline;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto general = VK_IMAGE_LAYOUT_GENERAL;

struct Constants {
  uint32_t level, size, pad[2];
};
static_assert(sizeof(Constants) == 16);

void PyramidBarrier(const whzcore::Context& c, VkCommandBuffer cmd, whzcore::Texture& t,
                    VkImageLayout from, VkAccessFlags srcAccess, VkPipelineStageFlags srcStage,
                    VkPipelineStageFlags dstStage, uint32_t baseLevel, uint32_t levels) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.oldLayout = from;
  b.newLayout = general;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = t.vkImage();
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, baseLevel, levels, 0, t.numLayers()};
  b.srcAccessMask = srcAccess;
  b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  c.vk().vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
  t.setImageLayout(general);
}
}  // namespace

ShadowNearestPass::Pyramid::~Pyramid() {
  if (!context) return;
  for (auto set : sets) pipeline->freeDescriptorSet(set);
  for (auto view : levelViews) context->vk().vkDestroyImageView(context->device(), view, nullptr);
  if (sampledView) context->vk().vkDestroyImageView(context->device(), sampledView, nullptr);
}

void ShadowNearestPass::init(const std::shared_ptr<whzcore::Context>& context,
                             const std::string& directory) {
  _context = context;
  constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  _pipeline = context->createComputePipeline({
      .sets = {{0,
                {{0, sampled, 1, compute},
                 {1, sampled, 1, compute},
                 {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute}}}},
      .computeShader =
          context->createShaderModule(directory + "/shadow_nearest.slang", compute, "main"),
      .pushConstants = {{compute, 0, sizeof(Constants)}},
      .descriptorSetMode = Pipeline::DescriptorSetMode::Recyclable,
  });
  constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  _sampler = context->createSampler(VK_FILTER_NEAREST, VK_FILTER_NEAREST, clamp, clamp, clamp,
                                    VK_LOD_CLAMP_NONE, "Shadow nearest pyramid");
}

std::shared_ptr<ShadowNearestPass::Pyramid> ShadowNearestPass::create(
    const std::shared_ptr<whzcore::Texture>& shadow) const {
  auto p = std::make_shared<Pyramid>();
  p->context = _context;
  p->pipeline = _pipeline;
  p->shadow = shadow;
  auto& c = *_context;
  const uint32_t size = std::max(1u, shadow->vkExtents().width / 2);
  uint32_t levels = 1;
  while ((size >> levels) > 0) ++levels;
  p->texture = c.createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_R32_SFLOAT, 0,
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                               {size, size, 1}, levels, shadow->numLayers(),
                               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
                               VK_SAMPLE_COUNT_1_BIT, "Shadow nearest pyramid");

  auto view = [&](uint32_t baseLevel, uint32_t count) {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = p->texture->vkImage();
    info.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    info.format = VK_FORMAT_R32_SFLOAT;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, baseLevel, count, 0,
                             shadow->numLayers()};
    VkImageView created = VK_NULL_HANDLE;
    VK_CHECK(c.vk().vkCreateImageView(c.device(), &info, nullptr, &created));
    return created;
  };
  p->sampledView = view(0, levels);
  // The shadow maps as a 2D array without depth comparison, like the PCSS view.
  const VkDescriptorImageInfo depth{_sampler->vkSampler(), shadow->vkImageView(),
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
  const VkDescriptorImageInfo pyramid{_sampler->vkSampler(), p->sampledView, general};
  for (uint32_t level = 0; level < levels; ++level) {
    p->levelViews.push_back(view(level, 1));
    auto set = _pipeline->allocateDescriptorSet();
    p->sets.push_back(set);
    const VkDescriptorImageInfo output{VK_NULL_HANDLE, p->levelViews.back(), general};
    const std::array writes{
        Pipeline::imageDescriptorWrite(set, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       std::span(&depth, 1)),
        Pipeline::imageDescriptorWrite(set, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       std::span(&pyramid, 1)),
        Pipeline::imageDescriptorWrite(set, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                       std::span(&output, 1))};
    _pipeline->updateDescriptorSets(writes);
  }
  return p;
}

void ShadowNearestPass::record(VkCommandBuffer cmd, Pyramid& p, bool build) const {
  auto& c = *_context;
  auto& texture = *p.texture;
  const uint32_t levels = texture.numMipLevels();
  if (texture.vkLayout() != general)
    PyramidBarrier(c, cmd, texture, texture.vkLayout(), 0, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                   0, levels);
  if (!build) return;
  // Earlier frames' lighting reads finish before the levels are overwritten.
  PyramidBarrier(c, cmd, texture, general, VK_ACCESS_SHADER_READ_BIT,
                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                 levels);
  _pipeline->bind(cmd);
  uint32_t size = texture.vkExtents().width;
  for (uint32_t level = 0; level < levels; ++level, size = std::max(1u, size / 2)) {
    _pipeline->bindDescriptorSets(cmd, std::span(&p.sets[level], 1));
    const Constants constants{level, size, {0, 0}};
    _pipeline->updatePushConstants(cmd, compute, sizeof(constants), &constants);
    c.vk().vkCmdDispatch(cmd, (size + 7) / 8, (size + 7) / 8, texture.numLayers());
    // The next level reads this one; lighting reads all of them.
    PyramidBarrier(c, cmd, texture, general, VK_ACCESS_SHADER_WRITE_BIT,
                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                   level, 1);
  }
}
}  // namespace whzengine
