#include "LightingPass.h"

namespace whzengine {
void LightingPass::initPipeline(whzcore::Context& context, const std::string& directory,
                                VkFormat output, VkFormat depth) {
  constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
  const auto vertexShader = context.createShaderModule(
      directory + "/fullscreen.slang", VK_SHADER_STAGE_VERTEX_BIT, "vertexMain");
  const auto lighting = directory + "/lighting.slang";
  const auto compositeShader = context.createShaderModule(lighting, fragment, "fragmentMain");
  const auto directShader = context.createShaderModule(lighting, fragment, "fragmentDirect");
  // Keep the bindings both lighting entry points need in the shared layout.
  _pipeline = whzcore::Pipeline::createGraphics(context, {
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
      .layoutOptions = {.keepUnusedBindings = true},
  }, "Lighting composite");
  _direct = whzcore::Pipeline::createGraphics(context, {
      .vertexShader = vertexShader,
      .fragmentShader = directShader,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .colorTextureFormats = {radianceFormat},
      .primTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
      .cullMode = VK_CULL_MODE_NONE,
      .depthTestEnabled = false,
      .depthWriteEnabled = false,
      .layoutFrom = _pipeline,
  }, "Lighting direct");
}
}  // namespace whzengine
