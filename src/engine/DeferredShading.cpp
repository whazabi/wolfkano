#include "DeferredShading.h"
#include "Depth.h"
#include "SamplerTable.h"

#include <stdexcept>

namespace whzengine {
whzcore::PipelineLayoutDescriptor DeferredShading::layout(uint32_t textureCapacity,
                                                          bool shadow) {
  constexpr auto vertex = VK_SHADER_STAGE_VERTEX_BIT;
  constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
  return {
      .sets = {
          // Material fragment stages read the camera (wolfiCameraPosition).
          {0, {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, vertex | fragment}}},
          {1, {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, textureCapacity, fragment}}},
          {2, {{0, VK_DESCRIPTOR_TYPE_SAMPLER, kSamplerTableSize, fragment}}},
          // Positions, indices, draws, materials, attributes (common.slang).
          {3, {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5, vertex | fragment},
               {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, fragment},
               // Per-draw object-to-world transforms.
               {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, vertex}}},
      },
      // Shadows: the light's view-projection and the range's first command
      // slot (ShadowDraw in shadowPass.slang). G-buffer: the bin's first
      // command slot (GBufferDraw in gbuffer.slang).
      .pushConstants = {{vertex, 0, shadow ? kShadowPushConstantBytes : uint32_t(sizeof(uint32_t))}},
  };
}

void DeferredShading::initPipeline(whzcore::Context& context,
                                   const std::string& directory, VkFormat depth,
                                   uint32_t textureCapacity, bool shadow) {
  // Packing in gbuffer_pack.slang.
  const std::vector<VkFormat> formats{VK_FORMAT_R16G16B16A16_SFLOAT,
                                      VK_FORMAT_R16G16B16A16_SFLOAT,
                                      VK_FORMAT_R16G16B16A16_SFLOAT,
                                      VK_FORMAT_R16G16B16A16_SFLOAT,
                                      VK_FORMAT_R32G32B32A32_UINT,
                                      VK_FORMAT_R32G32_SFLOAT,
                                      VK_FORMAT_R32_SINT,
                                      VK_FORMAT_R32_SINT};
  const auto shader = directory + (shadow ? "/shadowPass.slang" : "/gbuffer.slang");
  constexpr auto vertex = VK_SHADER_STAGE_VERTEX_BIT;
  constexpr auto fragment = VK_SHADER_STAGE_FRAGMENT_BIT;
  const auto vertexShader = context.createShaderModule(shader, vertex, "vertexMain");
  _context = &context;
  _shadow = shadow;
  // Material pipelines: the G-buffer vertex stage, or for shadows the one
  // that feeds a material's fragmentShadow.
  _vertexShader =
      shadow ? context.createShaderModule(shader, vertex, "vertexMasked") : vertexShader;
  _formats = shadow ? std::vector<VkFormat>{} : formats;
  _depth = depth;
  const auto fragmentShader = context.createShaderModule(
      shader, fragment, shadow ? "fragmentMain" : "fragmentWithPicking");

  auto layout = DeferredShading::layout(textureCapacity, shadow);
  _pipeline = whzcore::Pipeline::createGraphics(context, {
      .sets = std::move(layout.sets),
      .vertexShader = vertexShader,
      .fragmentShader = fragmentShader,
      .pushConstants = std::move(layout.pushConstants),
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .colorTextureFormats = shadow ? std::vector<VkFormat>{} : formats,
      .depthTextureFormat = depth,
      .cullMode = VK_CULL_MODE_NONE,
      .depthTestEnabled = depth != VK_FORMAT_UNDEFINED,
      .depthWriteEnabled = depth != VK_FORMAT_UNDEFINED,
      .depthCompareOp = kDepthCompareOp,
  }, shadow ? "Shadow" : "G-buffer");
}

std::shared_ptr<whzcore::Pipeline> DeferredShading::materialPipeline(
    const whzcore::CompiledEntryPoint& fragment, const std::string& name) const {
  if (!_vertexShader) throw std::logic_error("materialPipeline before initPipeline");
  const char* expectedEntryPoint = _shadow ? "fragmentShadow" : "fragmentWithPicking";
  if (fragment.interface.stage != VK_SHADER_STAGE_FRAGMENT_BIT ||
      fragment.interface.entryPoint != expectedEntryPoint)
    throw std::invalid_argument("Material pipeline '" + name + "' requires fragment entry point '" +
                                expectedEntryPoint + "'");
  const auto fragmentShader = _context->createShaderModule(fragment.spirv, fragment.interface);
  return whzcore::Pipeline::createGraphics(
      *_context, {
          .vertexShader = _vertexShader,
          .fragmentShader = fragmentShader,
          .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
          .colorTextureFormats = _formats,
          .depthTextureFormat = _depth,
          .cullMode = VK_CULL_MODE_NONE,
          .depthTestEnabled = true,
          .depthWriteEnabled = true,
          .depthCompareOp = kDepthCompareOp,
          .layoutFrom = _pipeline,
      },
      name);
}
}  // namespace whzengine
