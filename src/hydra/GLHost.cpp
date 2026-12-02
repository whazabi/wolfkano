#include "GLHost.h"

#include <pxr/base/tf/diagnostic.h>
#include <pxr/imaging/garch/glApi.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/hgiConversions.h>
#include <pxr/imaging/hdx/presentTask.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>
#include <pxr/imaging/hgiInterop/hgiInterop.h>

#include <array>
#include <exception>
#include <span>
#include <utility>
#include <vector>

#include "GLContext.h"
#include "RenderBuffer.h"
#include "SharedImage.h"
#include "VulkanInterop.h"
#include "core/CommandQueueManager.h"

PXR_NAMESPACE_OPEN_SCOPE

namespace {
// OpenUSD's compositor restores its depth, blend and viewport state. Keep its
// texture bindings and vertex attributes isolated from the caller as well.
class CompositeGLState {
 public:
  CompositeGLState() {
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &_framebuffer);
    glGetIntegerv(GL_CURRENT_PROGRAM, &_program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &_vertexArray);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &_arrayBuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &_activeTexture);
    for (size_t unit = 0; unit < _textures.size(); ++unit) {
      glActiveTexture(GL_TEXTURE0 + unit);
      glGetIntegerv(GL_TEXTURE_BINDING_2D, &_textures[unit]);
      glGetIntegerv(GL_SAMPLER_BINDING, &_samplers[unit]);
      glBindSampler(unit, 0);
    }
    glActiveTexture(_activeTexture);
    glCreateVertexArrays(1, &_compositeVertexArray);
    glBindVertexArray(_compositeVertexArray);
  }

  ~CompositeGLState() {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, _framebuffer);
    glUseProgram(_program);
    glBindVertexArray(_vertexArray);
    glBindBuffer(GL_ARRAY_BUFFER, _arrayBuffer);
    glDeleteVertexArrays(1, &_compositeVertexArray);
    for (size_t unit = 0; unit < _textures.size(); ++unit) {
      glActiveTexture(GL_TEXTURE0 + unit);
      glBindTexture(GL_TEXTURE_2D, _textures[unit]);
      glBindSampler(unit, _samplers[unit]);
    }
    glActiveTexture(_activeTexture);
  }

 private:
  GLint _framebuffer = 0, _program = 0, _vertexArray = 0, _arrayBuffer = 0,
        _activeTexture = 0;
  std::array<GLint, 2> _textures{}, _samplers{};
  GLuint _compositeVertexArray = 0;
};

}  // namespace

struct HdWolfiGLHost::SharedPresentation {
  static constexpr uint32_t SlotCount = 4;
  struct PresentationImage {
    std::shared_ptr<HdWolfiSharedImage> shared;
    std::shared_ptr<whzcore::Texture> source;
  };

  explicit SharedPresentation(std::shared_ptr<whzcore::Context> context)
      : _context(std::move(context)),
        _commands(*_context, _context->device(), SlotCount, SlotCount,
                  _context->graphicsQueueFamily(), _context->graphicsQueue()) {}

  bool Present(std::span<const PresentationImage> images, const auto& composite) {
    auto submit = [&](std::span<const PresentationImage> images, bool release) {
      if (_commands.hasPendingCommands()) ++waits;
      auto cmd = _commands.startRecordCommands();
      auto& lifetimes = _images[_slot];
      lifetimes.assign(images.begin(), images.end());
      std::array<VkSemaphore, 2> semaphores{};
      std::array<VkImageMemoryBarrier, 2> barriers{};
      std::array<VkPipelineStageFlags, 2> stages{VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                                 VK_PIPELINE_STAGE_ALL_COMMANDS_BIT};
      const auto family = _context->graphicsQueueFamily();
      for (size_t i = 0; i < images.size(); ++i) {
        const auto& shared = *images[i].shared;
        auto& image = shared.Image();
        auto& source = *images[i].source;
        if (release && &image != &source) {
          hdWolfiInterop::TransitionImage(*_context, cmd, source, source.vkLayout(),
                                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
          hdWolfiInterop::TransitionImage(*_context, cmd, image, image.vkLayout(),
                                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
          const VkImageSubresourceLayers layers{
              VkImageAspectFlags(image.isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                 : VK_IMAGE_ASPECT_COLOR_BIT),
              0, 0, 1};
          const VkImageCopy copy{layers, {}, layers, {}, image.vkExtents()};
          _context->vk().vkCmdCopyImage(
              cmd, source.vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              image.vkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
          hdWolfiInterop::TransitionImage(*_context, cmd, source,
                                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                          source.vkLayout());
          image.setImageLayout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        }
        auto& barrier = barriers[i];
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask =
            release ? VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT : 0;
        barrier.dstAccessMask =
            release ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.oldLayout = release ? image.vkLayout() : VK_IMAGE_LAYOUT_GENERAL;
        barrier.newLayout = release ? VK_IMAGE_LAYOUT_GENERAL : image.vkLayout();
        barrier.srcQueueFamilyIndex = release ? family : VK_QUEUE_FAMILY_EXTERNAL;
        barrier.dstQueueFamilyIndex = release ? VK_QUEUE_FAMILY_EXTERNAL : family;
        barrier.image = image.vkImage();
        barrier.subresourceRange = {
            VkImageAspectFlags(image.isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT
                                               : VK_IMAGE_ASPECT_COLOR_BIT),
            0, 1, 0, 1};
        semaphores[i] = release ? shared.Ready() : shared.Returned();
      }
      _context->vk().vkCmdPipelineBarrier(
          cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
          0, nullptr, 0, nullptr, images.size(), barriers.data());
      _commands.endRecordCommands(cmd);
      VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      info.commandBufferCount = 1;
      info.pCommandBuffers = &cmd;
      if (release) {
        info.signalSemaphoreCount = images.size();
        info.pSignalSemaphores = semaphores.data();
      } else {
        info.waitSemaphoreCount = images.size();
        info.pWaitSemaphores = semaphores.data();
        info.pWaitDstStageMask = stages.data();
      }
      _commands.submit(&info);
      _commands.goToNextCmdBuffer();
      _slot = (_slot + 1) % _images.size();
    };

    submit(images, true);
    bool allWaited = true;
    for (const auto& image : images) {
      image.shared->ReleasedToGL();
      allWaited &= image.shared->WaitGL();
    }
    std::exception_ptr failure;
    if (allWaited) {
      try {
        composite();
      } catch (...) {
        failure = std::current_exception();
      }
    }
    std::array<PresentationImage, 2> returned;
    size_t returnCount = 0;
    for (const auto& image : images)
      if (image.shared->ReleaseGL()) returned[returnCount++] = image;
    if (returnCount) {
      const auto returning = std::span(returned.data(), returnCount);
      submit(returning, false);
      for (const auto& image : returning) image.shared->Reacquired();
    }
    if (failure) std::rethrow_exception(failure);
    return returnCount == images.size();
  }

  int64_t waits = 0;

 private:
  // The renderer drains this queue before destroying the GL host.
  std::shared_ptr<whzcore::Context> _context;
  whzcore::CommandQueueManager _commands;
  std::array<std::vector<PresentationImage>, SlotCount> _images;
  size_t _slot = 0;
};

HdWolfiGLHost::HdWolfiGLHost(Hgi* hostHgi) : _hostHgi(hostHgi) {}

HdWolfiGLHost::~HdWolfiGLHost() = default;

void HdWolfiGLHost::CaptureContext() { _glContext = HdWolfiGLContext::Capture(); }

void HdWolfiGLHost::ResetContext(const std::function<void()>& clearGLTextures) {
  if (!_glContext) return;
  _glContext->WithCurrent([&] {
    clearGLTextures();
    if (_hostHgi && _hostHgi->GetAPIName() == HgiTokens->OpenGL)
      _hostHgi->GarbageCollect();
    _ownedPresentationHgi.reset();
    _interop.reset();
  });
  _glContext.reset();
}

bool HdWolfiGLHost::Present(const HdxPresentTaskParams& params,
                            HdWolfiRenderBuffer* color, HdWolfiRenderBuffer* depth,
                            const std::shared_ptr<whzcore::Context>& context) {
  auto* presentHgi = _hostHgi;
  if (!presentHgi || presentHgi->GetAPIName() != HgiTokens->OpenGL) {
    if (!_ownedPresentationHgi)
      _ownedPresentationHgi = Hgi::CreateNamedHgi(HgiTokens->OpenGL);
    presentHgi = _ownedPresentationHgi.get();
  }
  if (!presentHgi) return true;
  if (depth == color || (depth && !depth->IsConverged())) depth = nullptr;
  if (!color || !color->IsConverged() ||
      !HdxPresentTask::IsFormatSupported(
          HdxHgiConversions::GetHgiFormat(color->GetFormat())))
    return true;

  std::array<SharedPresentation::PresentationImage, 2> sharedImages;
  size_t sharedCount = 0, copies = 0, staging = 0;
  _outputs.clear();
  auto texture = [&](const TfToken& name, HdWolfiRenderBuffer* buffer) {
    if (!buffer) return HgiTextureHandle{};
    VtDictionary info;
    info["reason"] = VtValue(buffer->GetPresentationReason());
    HgiTextureHandle handle;
    if (const auto& shared = buffer->GetSharedImage(); shared && shared->CanPresent()) {
      sharedImages[sharedCount++] = {shared, buffer->GetImage()};
      const bool copy = &shared->Image() != buffer->GetImage().get();
      if (copy) ++copies;
      info["mode"] = VtValue(std::string(copy ? "gpu-copy" : "direct"));
      handle = HgiTextureHandle(shared.get(), shared->GetRawResource());
    } else {
      info["mode"] = VtValue(std::string("staging"));
      if (buffer->GetSharedImage())
        info["reason"] =
            VtValue(std::string("shared image belongs to another OpenGL context"));
      bool uploaded = false;
      handle = buffer->GetTexture(presentHgi, _glContext.get(), &uploaded);
      staging += uploaded;
    }
    _outputs[name.GetString()] = VtValue(info);
    return handle;
  };
  const auto colorTexture = texture(HdAovTokens->color, color);
  const auto depthTexture = texture(HdAovTokens->depth, depth);
  if (!colorTexture) return true;
  const size_t targetCount = depth ? 2 : 1;
  _mode = sharedCount == targetCount ? (copies ? "gpu-copy" : "direct")
          : sharedCount == 0         ? "staging"
                                     : "mixed";
  _copies += copies;
  _staging += staging;

  auto composite = [&] {
    const CompositeGLState state;
    if (!_interop) _interop = std::make_unique<HgiInterop>();
    _interop->TransferToApp(presentHgi, colorTexture, depthTexture, params.dstApi,
                            params.dstFramebuffer, params.dstRegion);
  };
  if (!sharedCount) {
    composite();
    return true;
  }
  if (!_sharedPresentation)
    _sharedPresentation = std::make_unique<SharedPresentation>(context);
  if (_sharedPresentation->Present(std::span(sharedImages.data(), sharedCount),
                                   composite))
    return true;

  color->RetireFailedPresentation();
  if (depth) depth->RetireFailedPresentation();
  _mode = "semaphore-failure";
  ++_failures;
  TF_WARN("WOLFI retired a shared image after OpenGL rejected its semaphore");
  return false;
}

void HdWolfiGLHost::GetStats(VtDictionary& stats) const {
  stats["wolfiPresentationCopies"] = VtValue(_copies);
  stats["wolfiPresentationStaging"] = VtValue(_staging);
  stats["wolfiPresentationMode"] = VtValue(_mode);
  stats["wolfiPresentationOutputs"] = VtValue(_outputs);
  stats["wolfiPresentationFailures"] = VtValue(_failures);
}

int64_t HdWolfiGLHost::PresentationWaits() const {
  return _sharedPresentation ? _sharedPresentation->waits : 0;
}

PXR_NAMESPACE_CLOSE_SCOPE
