#include "LightingPass.h"

namespace whzengine {
void LightingPass::initPipeline(whzcore::Context& context, const std::string& directory,
                                VkFormat output, VkFormat depth) {
  std::vector<VkDescriptorSetLayoutBinding> bindings;
  for (uint32_t i = 0; i < 8; ++i)
    bindings.push_back(
        {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT});
  bindings.push_back(
      {8, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT});
  // Dome light latlong background.
  bindings.push_back(
      {9, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT});

  const auto vertexShader = context.createShaderModule(
      directory + "/fullscreen.slang", VK_SHADER_STAGE_VERTEX_BIT, "vertexMain");
  const auto fragmentShader = context.createShaderModule(
      directory + "/lighting.slang", VK_SHADER_STAGE_FRAGMENT_BIT, "fragmentMain");
  _pipeline = context.createGraphicsPipeline({
      .sets = {{0, std::move(bindings)}},
      .vertexShader = vertexShader,
      .fragmentShader = fragmentShader,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .colorTextureFormats = {output},
      .depthTextureFormat = depth,
      .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
      .cullMode = VK_CULL_MODE_NONE,
      .depthTestEnabled = true,
      .depthWriteEnabled = true,
      .depthCompareOp = VK_COMPARE_OP_ALWAYS,
      .descriptorSetMode = whzcore::Pipeline::DescriptorSetMode::Recyclable,
  });
}
}  // namespace whzengine
