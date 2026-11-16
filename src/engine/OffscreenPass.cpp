#include "OffscreenPass.h"

#include <stdexcept>

#include "core/ShaderModule.h"

namespace whzengine {
OffscreenPass::~OffscreenPass() {
  const auto& v = context.vk();
  const auto d = context.device();
  if (pipeline) v.vkDestroyPipeline(d, pipeline, nullptr);
  if (layout) v.vkDestroyPipelineLayout(d, layout, nullptr);
  for (auto p : pools) v.vkDestroyDescriptorPool(d, p, nullptr);
  if (descriptorLayout) v.vkDestroyDescriptorSetLayout(d, descriptorLayout, nullptr);
  if (renderPass) v.vkDestroyRenderPass(d, renderPass, nullptr);
}
void OffscreenPass::InitLayout(const std::vector<Binding>& input, uint32_t pushBytes,
                               VkShaderStageFlags stages) {
  bindings = input;
  std::vector<VkDescriptorSetLayoutBinding> b;
  for (const auto& i : input) b.push_back({i.binding, i.type, 1, i.stages, nullptr});
  VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  dl.bindingCount = b.size();
  dl.pBindings = b.data();
  VK_CHECK(context.vk().vkCreateDescriptorSetLayout(context.device(), &dl, nullptr,
                                                    &descriptorLayout));
  VkPushConstantRange range{stages, 0,
                            pushBytes};
  VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pl.setLayoutCount = 1;
  pl.pSetLayouts = &descriptorLayout;
  pl.pushConstantRangeCount = pushBytes ? 1 : 0;
  pl.pPushConstantRanges = &range;
  VK_CHECK(context.vk().vkCreatePipelineLayout(context.device(), &pl, nullptr, &layout));
}
void OffscreenPass::Init(const std::string& vertex, const std::string& fragment,
                         const std::vector<VkFormat>& colors, VkFormat depth,
                         const std::vector<Binding>& input, uint32_t pushBytes,
                         bool vertices, bool lines, bool load,
                         const std::string& vertexEntry, const std::string& fragmentEntry) {
  InitLayout(input, pushBytes, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
  std::vector<VkAttachmentDescription> attachments;
  std::vector<VkAttachmentReference> refs;
  for (auto f : colors) {
    VkAttachmentDescription a{};
    a.format = f;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    refs.push_back({uint32_t(attachments.size()), a.initialLayout});
    attachments.push_back(a);
  }
  VkAttachmentReference depthRef{uint32_t(attachments.size()),
                                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
  if (depth != VK_FORMAT_UNDEFINED) {
    VkAttachmentDescription a{};
    a.format = depth;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = a.finalLayout = depthRef.layout;
    attachments.push_back(a);
  }
  VkSubpassDescription sub{};
  sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  sub.colorAttachmentCount = refs.size();
  sub.pColorAttachments = refs.data();
  if (depth != VK_FORMAT_UNDEFINED) sub.pDepthStencilAttachment = &depthRef;
  VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  rp.attachmentCount = attachments.size();
  rp.pAttachments = attachments.data();
  rp.subpassCount = 1;
  rp.pSubpasses = &sub;
  VK_CHECK(context.vk().vkCreateRenderPass(context.device(), &rp, nullptr, &renderPass));
  auto vs = context.createSlangShaderModule(vertex, VK_SHADER_STAGE_VERTEX_BIT, vertexEntry);
  auto fs = context.createSlangShaderModule(fragment, VK_SHADER_STAGE_FRAGMENT_BIT, fragmentEntry);
  VkPipelineShaderStageCreateInfo stages[2]{};
  for (int i = 0; i < 2; ++i) {
    stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[i].pName = i == 0 ? vertexEntry.c_str() : fragmentEntry.c_str();
  }
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vs->vkShaderModule();
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = fs->vkShaderModule();
  VkVertexInputBindingDescription vb{0, 88, VK_VERTEX_INPUT_RATE_VERTEX};
  std::vector<VkVertexInputAttributeDescription> attrs{
      {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12}};
  if (!lines) {
    attrs.push_back({2, 0, VK_FORMAT_R32G32_SFLOAT, 24});
    attrs.push_back({8, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 72});
  }
  VkPipelineVertexInputStateCreateInfo vi{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  if (vertices) {
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vb;
    vi.vertexAttributeDescriptionCount = attrs.size();
    vi.pVertexAttributeDescriptions = attrs.data();
  }
  VkPipelineInputAssemblyStateCreateInfo ia{
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology =
      lines ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
            : vertices ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
                       : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
  VkPipelineViewportStateCreateInfo viewport{
      VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = viewport.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo raster{
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.lineWidth = 1;
  VkPipelineMultisampleStateCreateInfo ms{
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo ds{
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  ds.depthTestEnable = depth != VK_FORMAT_UNDEFINED;
  ds.depthWriteEnable = depth != VK_FORMAT_UNDEFINED && !lines;
  ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
  std::vector<VkPipelineColorBlendAttachmentState> blend(colors.size());
  for (auto& b : blend) b.colorWriteMask = 0xf;
  VkPipelineColorBlendStateCreateInfo cb{
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  cb.attachmentCount = blend.size();
  cb.pAttachments = blend.data();
  VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{
      VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = states;
  VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  ci.stageCount = 2;
  ci.pStages = stages;
  ci.pVertexInputState = &vi;
  ci.pInputAssemblyState = &ia;
  ci.pViewportState = &viewport;
  ci.pRasterizationState = &raster;
  ci.pMultisampleState = &ms;
  ci.pDepthStencilState = &ds;
  ci.pColorBlendState = &cb;
  ci.pDynamicState = &dynamic;
  ci.layout = layout;
  ci.renderPass = renderPass;
  VK_CHECK(context.vk().vkCreateGraphicsPipelines(context.device(), VK_NULL_HANDLE, 1,
                                                  &ci, nullptr, &pipeline));
}
void OffscreenPass::InitCompute(const std::string& shader,
                                const std::vector<Binding>& input, uint32_t pushBytes, const std::string& entry) {
  bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
  InitLayout(input, pushBytes, VK_SHADER_STAGE_COMPUTE_BIT);
  auto cs = context.createSlangShaderModule(shader, VK_SHADER_STAGE_COMPUTE_BIT, entry);
  VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  ci.stage.module = cs->vkShaderModule();
  ci.stage.pName = entry.c_str();
  ci.layout = layout;
  VK_CHECK(context.vk().vkCreateComputePipelines(context.device(), VK_NULL_HANDLE, 1, &ci,
                                                 nullptr, &pipeline));
}
VkDescriptorSet OffscreenPass::Allocate() {
  auto createPool = [&] {
    std::vector<VkDescriptorPoolSize> sizes;
    for (const auto& b : bindings) sizes.push_back({b.type, 512});
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pi.maxSets = 512;
    pi.poolSizeCount = sizes.size();
    pi.pPoolSizes = sizes.data();
    VkDescriptorPool p;
    VK_CHECK(context.vk().vkCreateDescriptorPool(context.device(), &pi, nullptr, &p));
    pools.push_back(p);
  };
  if (pools.empty()) createPool();
  VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  ai.descriptorPool = pools.back();
  ai.descriptorSetCount = 1;
  ai.pSetLayouts = &descriptorLayout;
  VkDescriptorSet set;
  auto result = context.vk().vkAllocateDescriptorSets(context.device(), &ai, &set);
  if (result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL) {
    createPool();
    ai.descriptorPool = pools.back();
    result = context.vk().vkAllocateDescriptorSets(context.device(), &ai, &set);
  }
  if (result != VK_SUCCESS)
    throw std::runtime_error("Engine descriptor allocation failed");
  allocations[set] = pools.back();
  return set;
}
void OffscreenPass::Free(VkDescriptorSet set) {
  auto it = allocations.find(set);
  if (it != allocations.end()) {
    context.vk().vkFreeDescriptorSets(context.device(), it->second, 1, &set);
    allocations.erase(it);
  }
}
void OffscreenPass::Image(VkDescriptorSet set, uint32_t binding, whzcore::Texture& image,
                          VkSampler sampler, VkImageLayout imageLayout) {
  VkDescriptorImageInfo info{sampler, image.vkImageView(), imageLayout};
  VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  w.dstSet = set;
  w.dstBinding = binding;
  w.descriptorCount = 1;
  w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  for (const auto& b : bindings)
    if (b.binding == binding) w.descriptorType = b.type;
  w.pImageInfo = &info;
  context.vk().vkUpdateDescriptorSets(context.device(), 1, &w, 0, nullptr);
}
void OffscreenPass::Buffer(VkDescriptorSet set, uint32_t binding,
                           whzcore::Buffer& buffer) {
  VkDescriptorBufferInfo info{buffer.vkBuffer(), 0, buffer.size()};
  VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  w.dstSet = set;
  w.dstBinding = binding;
  w.descriptorCount = 1;
  for (const auto& b : bindings)
    if (b.binding == binding) w.descriptorType = b.type;
  w.pBufferInfo = &info;
  context.vk().vkUpdateDescriptorSets(context.device(), 1, &w, 0, nullptr);
}
VkFramebuffer OffscreenPass::Framebuffer(const std::vector<VkImageView>& views,
                                         VkExtent2D extent) {
  VkFramebufferCreateInfo ci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  ci.renderPass = renderPass;
  ci.attachmentCount = views.size();
  ci.pAttachments = views.data();
  ci.width = extent.width;
  ci.height = extent.height;
  ci.layers = 1;
  VkFramebuffer fb;
  VK_CHECK(context.vk().vkCreateFramebuffer(context.device(), &ci, nullptr, &fb));
  return fb;
}
void OffscreenPass::Begin(VkCommandBuffer cmd, VkFramebuffer fb, VkExtent2D extent,
                          const std::vector<VkClearValue>& clears) {
  VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  bi.renderPass = renderPass;
  bi.framebuffer = fb;
  bi.renderArea.extent = extent;
  bi.clearValueCount = clears.size();
  bi.pClearValues = clears.data();
  context.vk().vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
  VkViewport vp{0, float(extent.height), float(extent.width), -float(extent.height), 0, 1};
  VkRect2D sc{{0, 0}, extent};
  context.vk().vkCmdSetViewport(cmd, 0, 1, &vp);
  context.vk().vkCmdSetScissor(cmd, 0, 1, &sc);
  context.vk().vkCmdBindPipeline(cmd, bindPoint, pipeline);
}
void OffscreenPass::Bind(VkCommandBuffer cmd, VkDescriptorSet set) {
  context.vk().vkCmdBindPipeline(cmd, bindPoint, pipeline);
  context.vk().vkCmdBindDescriptorSets(cmd, bindPoint, layout, 0, 1, &set, 0, nullptr);
}
void OffscreenPass::End(VkCommandBuffer cmd) { context.vk().vkCmdEndRenderPass(cmd); }
}  // namespace whzengine
