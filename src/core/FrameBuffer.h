#pragma once

#include <memory>
#include <vector>

#include "Context.h"
#include "RenderPass.h"
#include "Texture.h"
#include "Utils.h"

namespace whzcore {

class FrameBuffer final {
 public:
  FrameBuffer(const FrameBuffer&) = delete;
  FrameBuffer& operator=(const FrameBuffer&) = delete;
  FrameBuffer(FrameBuffer&&) noexcept = default;
  FrameBuffer& operator=(FrameBuffer&&) noexcept = default;

  explicit FrameBuffer(const Context& ctx, VkDevice device, VkRenderPass renderPass,
                       const std::vector<std::shared_ptr<Texture>>& attachments,
                       const std::shared_ptr<Texture> depthAttachment,
                       const std::shared_ptr<Texture> stencilAttachment,
                       const std::string& name = "");

  ~FrameBuffer();

  VkFramebuffer vkFramebuffer() const { return _framebuffer; }

 private:
  const VolkDeviceTable* _dispatch = nullptr;
  VkDevice _device = VK_NULL_HANDLE;
  VkFramebuffer _framebuffer = VK_NULL_HANDLE;
};
}  // namespace whzcore