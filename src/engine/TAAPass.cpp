#include "TAAPass.h"

namespace whzengine {
namespace {
float Halton(uint32_t index, uint32_t base) {
  float result = 0, fraction = 1;
  for (; index > 0; index /= base) {
    fraction /= float(base);
    result += fraction * float(index % base);
  }
  return result;
}
}  // namespace

glm::vec2 TAAPass::Jitter(uint32_t frame, uint32_t cycle) {
  // Index from one: Halton(0) is zero in both dimensions.
  const uint32_t i = frame % cycle + 1;
  return {Halton(i, 2) - .5f, Halton(i, 3) - .5f};
}

void TAAPass::initPipeline(whzcore::Context& context, const std::string& directory,
                           VkFormat output) {
  constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
  constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  _sampler = context.createSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR, clamp, clamp, clamp, 0,
                                   "TAA history");
  const auto vertexShader = context.createShaderModule(
      directory + "/fullscreen.slang", VK_SHADER_STAGE_VERTEX_BIT, "vertexMain");
  const auto resolveShader =
      context.createShaderModule(directory + "/taa.slang", fragment, "fragmentMain");
  _pipeline = context.createGraphicsPipeline({
      .sets = {{0,
                {
                    {0, sampled, 1, fragment},  // Scene color
                    {1, sampled, 1, fragment},  // G-buffer velocity
                    {2, sampled, 1, fragment},  // Camera depth
                    {3, sampled, 1, fragment},  // Previous resolved color
                }}},
      .vertexShader = vertexShader,
      .fragmentShader = resolveShader,
      .pushConstants = {{fragment, 0, constantsSize}},
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .colorTextureFormats = {output},
      .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
      .cullMode = VK_CULL_MODE_NONE,
      .depthTestEnabled = false,
      .depthWriteEnabled = false,
      .descriptorSetMode = whzcore::Pipeline::DescriptorSetMode::Recyclable,
  });
}
}  // namespace whzengine
