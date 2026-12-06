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
  constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  _sampler = context.createSampler(VK_FILTER_LINEAR, VK_FILTER_LINEAR, clamp, clamp, clamp, 0,
                                   "TAA history");
  const auto vertexShader = context.createShaderModule(
      directory + "/fullscreen.slang", VK_SHADER_STAGE_VERTEX_BIT, "vertexMain");
  const auto resolveShader =
      context.createShaderModule(directory + "/taa.slang", fragment, "fragmentMain");
  _pipeline = whzcore::Pipeline::createGraphics(context, {
      // Layout from reflection: scene color, G-buffer velocity, camera depth
      // and the previous resolved color, then Constants.
      .vertexShader = vertexShader,
      .fragmentShader = resolveShader,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .colorTextureFormats = {output},
      .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
      .cullMode = VK_CULL_MODE_NONE,
      .depthTestEnabled = false,
      .depthWriteEnabled = false,
  }, "TAA resolve");
  _pipeline->requirePushConstants<Constants>();
}
}  // namespace whzengine
