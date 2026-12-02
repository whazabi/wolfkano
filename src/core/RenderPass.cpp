#include "RenderPass.h"

#include <array>
#include <optional>
#include <vector>

#include "Context.h"
#include "Texture.h"

namespace whzcore {
RenderPass::RenderPass(const Context& ctx,
                       const std::vector<std::shared_ptr<Texture>> attachments,
                       const std::vector<std::shared_ptr<Texture>> resolveAttachments,
                       const std::vector<VkAttachmentLoadOp>& loadOp,
                       const std::vector<VkAttachmentStoreOp>& storeOp,
                       const std::vector<VkImageLayout>& layout,
                       VkPipelineBindPoint bindPoint, const std::string& name)
    : _dispatch(&ctx.vk()), _device(ctx.device()) {
  std::vector<VkAttachmentDescription> attachmentDescs;
  std::vector<VkAttachmentReference> colorReferences;
  std::vector<VkAttachmentReference> resolveReferences;
  std::optional<VkAttachmentReference> depthStencilReference;

  for (uint32_t idx = 0; idx < attachments.size(); ++idx) {
    attachmentDescs.emplace_back(VkAttachmentDescription{
        .format = attachments[idx]->vkFormat(),
        .samples = attachments[idx]->VkSampleCount(),
        .loadOp = loadOp[idx],
        .storeOp = storeOp[idx],
        .stencilLoadOp =
            attachments[idx]->isStencil() ? loadOp[idx] : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = attachments[idx]->isStencil()
                              ? storeOp[idx]
                              : VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = attachments[idx]->vkLayout(),
        .finalLayout = layout[idx],
    });

    if (attachments[idx]->isStencil() || attachments[idx]->isDepth()) {
      depthStencilReference = VkAttachmentReference{
          .attachment = static_cast<uint32_t>(idx),
          .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
      };
    } else {
      colorReferences.emplace_back(VkAttachmentReference{
          .attachment = idx,
          .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      });
    }
  }

  const uint32_t numAttachments = attachmentDescs.size();
  for (uint32_t idx = 0; idx < resolveAttachments.size(); ++idx) {
    attachmentDescs.emplace_back(VkAttachmentDescription{
        .format = resolveAttachments[idx]->vkFormat(),
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = loadOp[idx + numAttachments],
        .storeOp = storeOp[idx + numAttachments],
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = resolveAttachments[idx]->vkLayout(),
        .finalLayout = layout[idx + numAttachments],
    });

    resolveReferences.emplace_back(VkAttachmentReference{
        .attachment = static_cast<uint32_t>(attachmentDescs.size() - 1),
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    });
  }

  const VkSubpassDescription subpassDesc = {
      .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
      .colorAttachmentCount = static_cast<uint32_t>(colorReferences.size()),
      .pColorAttachments = colorReferences.data(),
      .pResolveAttachments = resolveReferences.data(),
      .pDepthStencilAttachment =
          depthStencilReference.has_value() ? &depthStencilReference.value() : nullptr,
  };

  std::array<VkSubpassDependency, 2> deps;
  deps[0] = {
      .srcSubpass = VK_SUBPASS_EXTERNAL,
      .dstSubpass = 0,
      .srcStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
      .srcAccessMask = VK_ACCESS_MEMORY_READ_BIT,
      .dstAccessMask =
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
  };

  deps[1] = {
      .srcSubpass = 0,
      .dstSubpass = VK_SUBPASS_EXTERNAL,
      .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
      .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
      .dstAccessMask =
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
  };

  const VkRenderPassCreateInfo renderPassInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
      .attachmentCount = static_cast<uint32_t>(attachmentDescs.size()),
      .pAttachments = attachmentDescs.data(),
      .subpassCount = 1,
      .pSubpasses = &subpassDesc,
      .dependencyCount = static_cast<uint32_t>(deps.size()),
      .pDependencies = deps.data(),
  };

  VK_CHECK(
      _dispatch->vkCreateRenderPass(_device, &renderPassInfo, nullptr, &_renderPass));
  ctx.setVkObjectName(_renderPass, VK_OBJECT_TYPE_RENDER_PASS, "Render pass: " + name);
}

RenderPass::RenderPass(const Context& ctx, const std::vector<VkFormat> formats,
                       const std::vector<VkImageLayout>& initialLayouts,
                       const std::vector<VkImageLayout>& finalLayouts,
                       const std::vector<VkAttachmentLoadOp>& loadOp,
                       const std::vector<VkAttachmentStoreOp>& storeOp,
                       VkPipelineBindPoint bindPoint,
                       std::vector<uint32_t> resolveAttachmentsIndices,
                       uint32_t depthAttachmentIndex, uint32_t stencilAttachmentIndex,
                       VkAttachmentLoadOp stencilLoadOp,
                       VkAttachmentStoreOp stencilStoreOp, bool multiView,
                       const std::string& name)
    : _dispatch(&ctx.vk()), _device(ctx.device()) {
  const bool sizesFit =
      formats.size() == initialLayouts.size() && formats.size() == finalLayouts.size() &&
      formats.size() == loadOp.size() && formats.size() == storeOp.size();
  ASSERT(sizesFit, "The sizes of the attachments must match");

  std::vector<VkAttachmentDescription> attachmentDescs;
  std::vector<VkAttachmentReference> colorReferences;
  std::optional<VkAttachmentReference> depthStencilReference;

  for (uint32_t idx = 0; idx < formats.size(); ++idx) {
    attachmentDescs.emplace_back(VkAttachmentDescription{
        .format = formats[idx],
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = loadOp[idx],
        .storeOp = storeOp[idx],
        .stencilLoadOp = idx == stencilAttachmentIndex ? stencilLoadOp
                                                       : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = idx == stencilAttachmentIndex
                              ? stencilStoreOp
                              : VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = initialLayouts[idx],
        .finalLayout = finalLayouts[idx],
    });

    if (idx == depthAttachmentIndex || idx == stencilAttachmentIndex) {
      depthStencilReference = VkAttachmentReference{
          .attachment = idx,
          .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
      };
    } else {
      colorReferences.emplace_back(VkAttachmentReference{
          .attachment = idx,
          .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      });
    }
  }

  const VkSubpassDescription subpassDesc = {
      .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
      .colorAttachmentCount = static_cast<uint32_t>(colorReferences.size()),
      .pColorAttachments = colorReferences.data(),
      .pDepthStencilAttachment =
          depthStencilReference.has_value() ? &depthStencilReference.value() : nullptr};

  std::array<VkSubpassDependency, 2> deps;
  deps[0] = {
      .srcSubpass = VK_SUBPASS_EXTERNAL,
      .dstSubpass = 0,
      .srcStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
      .srcAccessMask = VK_ACCESS_MEMORY_READ_BIT,
      .dstAccessMask =
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
  };
  deps[1] = {
      .srcSubpass = 0,
      .dstSubpass = VK_SUBPASS_EXTERNAL,
      .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
      .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
      .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
  };

  uint32_t viewMask = 0x00000003;
  uint32_t correlationMask = 0x00000003;
  const VkRenderPassMultiviewCreateInfo multiviewInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO,
      .subpassCount = 1,
      .pViewMasks = &viewMask,
      .correlationMaskCount = 1,
      .pCorrelationMasks = &correlationMask,
  };

  const VkRenderPassCreateInfo renderPassInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
      .pNext = multiView ? &multiviewInfo : nullptr,
      .attachmentCount = static_cast<uint32_t>(attachmentDescs.size()),
      .pAttachments = attachmentDescs.data(),
      .subpassCount = 1,
      .pSubpasses = &subpassDesc,
      .dependencyCount = static_cast<uint32_t>(deps.size()),
      .pDependencies = deps.data(),
  };

  VK_CHECK(
      _dispatch->vkCreateRenderPass(_device, &renderPassInfo, nullptr, &_renderPass));
  ctx.setVkObjectName(_renderPass, VK_OBJECT_TYPE_RENDER_PASS, "Render pass: " + name);
}

RenderPass::RenderPass(const Context& ctx, const std::vector<VkFormat> formats,
                       const std::vector<VkImageLayout>& initialLayouts,
                       const std::vector<VkImageLayout>& finalLayouts,
                       const std::vector<VkAttachmentLoadOp>& loadOp,
                       const std::vector<VkAttachmentStoreOp>& storeOp,
                       VkPipelineBindPoint bindPoint,
                       std::vector<uint32_t> resolveAttachmentsIndices,
                       uint32_t depthAttachmentIndex, uint32_t fragmentDensityMapIndex,
                       uint32_t stencilAttachmentIndex, VkAttachmentLoadOp stencilLoadOp,
                       VkAttachmentStoreOp stencilStoreOp, bool multiView,
                       const std::string& name)
    : _dispatch(&ctx.vk()), _device(ctx.device()) {
  const bool sizesFit =
      formats.size() == initialLayouts.size() && formats.size() == finalLayouts.size() &&
      formats.size() == loadOp.size() && formats.size() == storeOp.size();
  ASSERT(sizesFit, "The sizes of the attachments must match");

  std::vector<VkAttachmentDescription> attachmentDescs;
  std::vector<VkAttachmentReference> colorReferences;
  std::optional<VkAttachmentReference> depthStencilReference;
  uint32_t fragmentDensityReference = UINT32_MAX;

  for (uint32_t idx = 0; idx < formats.size(); ++idx) {
    attachmentDescs.emplace_back(VkAttachmentDescription{
        .format = formats[idx],
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = loadOp[idx],
        .storeOp = storeOp[idx],
        .stencilLoadOp = idx == stencilAttachmentIndex ? stencilLoadOp
                                                       : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = idx == stencilAttachmentIndex
                              ? stencilStoreOp
                              : VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = initialLayouts[idx],
        .finalLayout = finalLayouts[idx],
    });

    if (idx == depthAttachmentIndex || idx == stencilAttachmentIndex) {
      depthStencilReference = VkAttachmentReference{
          .attachment = idx,
          .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
      };
    } else if (idx == fragmentDensityMapIndex) {
      fragmentDensityReference = idx;
    } else {
      colorReferences.emplace_back(VkAttachmentReference{
          .attachment = idx,
          .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      });
    }
  }

#if defined(VK_EXT_fragment_density_map)
  const VkRenderPassFragmentDensityMapCreateInfoEXT fragmentDensityMapInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_FRAGMENT_DENSITY_MAP_CREATE_INFO_EXT,
      .fragmentDensityMapAttachment =
          {
              .attachment = fragmentDensityReference,
              .layout = VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT,
          },
  };
#endif

  const VkSubpassDescription subpassDesc = {
      .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
      .colorAttachmentCount = static_cast<uint32_t>(colorReferences.size()),
      .pColorAttachments = colorReferences.data(),
      .pDepthStencilAttachment =
          depthStencilReference.has_value() ? &depthStencilReference.value() : nullptr,
  };

  std::array<VkSubpassDependency, 2> deps;
  deps[0] = {
      .srcSubpass = VK_SUBPASS_EXTERNAL,
      .dstSubpass = 0,
      .srcStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
      .srcAccessMask = VK_ACCESS_MEMORY_READ_BIT,
      .dstAccessMask =
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
  };
  deps[1] = {
      .srcSubpass = 0,
      .dstSubpass = VK_SUBPASS_EXTERNAL,
      .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                      VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
      .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
      .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
  };

  uint32_t viewMask = 0x00000003;
  uint32_t correlationMask = 0x00000003;
  const VkRenderPassMultiviewCreateInfo multiviewInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO,
#if defined(VK_EXT_fragment_density_map)
      .pNext = fragmentDensityReference < UINT32_MAX ? &fragmentDensityMapInfo : nullptr,
#else
      .pNext = nullptr,
#endif
      .subpassCount = 1,
      .pViewMasks = &viewMask,
      .correlationMaskCount = 1,
      .pCorrelationMasks = &correlationMask,
  };

  const VkRenderPassCreateInfo renderPassInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
      .pNext = multiView ? &multiviewInfo : nullptr,
      .attachmentCount = static_cast<uint32_t>(attachmentDescs.size()),
      .pAttachments = attachmentDescs.data(),
      .subpassCount = 1,
      .pSubpasses = &subpassDesc,
      .dependencyCount = static_cast<uint32_t>(deps.size()),
      .pDependencies = deps.data(),
  };

  VK_CHECK(
      _dispatch->vkCreateRenderPass(_device, &renderPassInfo, nullptr, &_renderPass));
  ctx.setVkObjectName(_renderPass, VK_OBJECT_TYPE_RENDER_PASS,
                      "Renderpass(FDM): " + name);
}

RenderPass::~RenderPass() {
  _dispatch->vkDestroyRenderPass(_device, _renderPass, nullptr);
}

}  // namespace whzcore