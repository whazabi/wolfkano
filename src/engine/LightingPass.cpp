#include "LightingPass.h"

namespace whzengine {
void LightingPass::initPipeline(whzcore::Context& context, const std::string& directory,
                                VkFormat output, VkFormat depth) {
  constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
  // G-buffer, horizon scan, shadow maps and emission; frame data; dome
  // background, indirect diffuse, direct radiance and world probe; shadow
  // map depths for the PCSS blocker search; the BRDF lookup table (BrdfLut);
  // the shadow maps' nearest-occluder pyramid (ShadowNearestPass).
  std::vector<VkDescriptorSetLayoutBinding> bindings;
  for (uint32_t i = 0; i < 16; ++i)
    bindings.push_back({i,
                        i == 8 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                               : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        1, fragment});

  const auto vertexShader = context.createShaderModule(
      directory + "/fullscreen.slang", VK_SHADER_STAGE_VERTEX_BIT, "vertexMain");
  const auto lighting = directory + "/lighting.slang";
  const auto compositeShader = context.createShaderModule(lighting, fragment, "fragmentMain");
  const auto directShader = context.createShaderModule(lighting, fragment, "fragmentDirect");
  _pipeline = context.createGraphicsPipeline({
      .sets = {{0, bindings}},
      .vertexShader = vertexShader,
      .fragmentShader = compositeShader,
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
  _direct = context.createGraphicsPipeline({
      .sets = {{0, std::move(bindings)}},
      .vertexShader = vertexShader,
      .fragmentShader = directShader,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .colorTextureFormats = {radianceFormat},
      .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
      .cullMode = VK_CULL_MODE_NONE,
      .depthTestEnabled = false,
      .depthWriteEnabled = false,
      .descriptorSetMode = whzcore::Pipeline::DescriptorSetMode::Recyclable,
  });
}
}  // namespace whzengine
