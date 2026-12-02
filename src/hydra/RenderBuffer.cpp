#include "RenderBuffer.h"

#include <pxr/imaging/garch/glApi.h>
#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hdx/hgiConversions.h>
#include <pxr/imaging/hgi/blitCmds.h>
#include <pxr/imaging/hgi/blitCmdsOps.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>
#include <pxr/imaging/hgi/types.h>

#include <algorithm>

#include "EngineAdapter.h"
#include "GLContext.h"
#include "SharedImage.h"
#include "core/Texture.h"

PXR_NAMESPACE_OPEN_SCOPE

namespace {
// HgiGL sets unpack alignment for its upload and assumes client memory.
class UnpackState {
 public:
  explicit UnpackState(bool openGL) : _openGL(openGL) {
    if (!_openGL) return;
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &_buffer);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    for (size_t i = 0; i < _parameters.size(); ++i) {
      glGetIntegerv(_parameters[i], &_values[i]);
      glPixelStorei(_parameters[i], i == 0 ? 1 : 0);
    }
  }

  ~UnpackState() {
    if (!_openGL) return;
    for (size_t i = 0; i < _parameters.size(); ++i)
      glPixelStorei(_parameters[i], _values[i]);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, _buffer);
  }

 private:
  static constexpr std::array<GLenum, 7> _parameters{
      GL_UNPACK_ALIGNMENT,   GL_UNPACK_ROW_LENGTH, GL_UNPACK_IMAGE_HEIGHT,
      GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_ROWS,  GL_UNPACK_SKIP_IMAGES,
      GL_UNPACK_SWAP_BYTES};
  std::array<GLint, _parameters.size()> _values{};
  GLint _buffer = 0;
  bool _openGL;
};
}  // namespace

HdWolfiRenderBuffer::HdWolfiRenderBuffer(HdWolfiEngineAdapter& engine, Hgi* hgi,
                                         const SdfPath& id, const TfToken& aovName)
    : HdRenderBuffer(id), _engine(engine), _hgi(hgi), _aovName(aovName) {}

HdWolfiRenderBuffer::~HdWolfiRenderBuffer() { _Deallocate(); }

bool HdWolfiRenderBuffer::Allocate(const GfVec3i& dimensions, HdFormat format,
                                   bool multiSampled) {
  const auto context = _allocationGLContext;
  return Allocate(dimensions, format, multiSampled, context);
}

bool HdWolfiRenderBuffer::Allocate(const GfVec3i& dimensions, HdFormat format,
                                   bool multiSampled,
                                   const std::shared_ptr<HdWolfiGLContext>& glContext) {
  if (dimensions[0] <= 0 || dimensions[1] <= 0 || dimensions[2] != 1 || multiSampled) {
    _Deallocate();
    return false;
  }

  VkFormat vkFormat = VK_FORMAT_UNDEFINED;
  switch (format) {
    case HdFormatUNorm8Vec4:
      vkFormat = VK_FORMAT_R8G8B8A8_UNORM;
      break;
    case HdFormatFloat16Vec4:
      vkFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
      break;
    case HdFormatFloat32Vec4:
      vkFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
      break;
    case HdFormatFloat32:
      vkFormat =
          HdAovHasDepthSemantic(_aovName) ? whzengine::kDepthFormat : VK_FORMAT_R32_SFLOAT;
      break;
    case HdFormatInt32:
      vkFormat = VK_FORMAT_R32_SINT;
      break;
    default:
      break;
  }
  if (vkFormat == VK_FORMAT_UNDEFINED) {
    _Deallocate();
    return false;
  }
  if (glContext != _allocationGLContext || dimensions != _dimensions ||
      format != _format) {
    _Deallocate();
    if (glContext != _allocationGLContext) _sharingFailed = false;
    _allocationGLContext = glContext;
    _dimensions = dimensions;
    _format = format;
  }
  _activeSlot = _engine.NextFrameSlot();
  auto& slot = _slots[_activeSlot];
  if (slot.image && (!slot.shared || slot.shared->IsUsable())) return true;

  slot = {};
  const auto target = HdAovHasDepthSemantic(_aovName)
                          ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                          : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  const auto usage =
      target | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  HgiTextureDesc desc;
  desc.debugName = "WOLFI shared " + _aovName.GetString();
  desc.dimensions = dimensions;
  desc.format = HdxHgiConversions::GetHgiFormat(format);
  desc.usage = HgiTextureUsageBitsShaderRead |
               (HdAovHasDepthSemantic(_aovName) ? HgiTextureUsageBitsDepthTarget
                                                : HgiTextureUsageBitsColorTarget);
  if (auto* host = glContext ? nullptr : _engine.VulkanHost(); host && !_hostSharingFailed) {
    slot.host = HdWolfiVulkanHost::Image::Create(*host, desc, vkFormat, slot.reason);
    if (slot.host) {
      slot.image = std::shared_ptr<whzcore::Texture>(slot.host, &slot.host->Texture());
      slot.reason = "HgiVulkan host texture";
      return true;
    }
    // Later allocations of this buffer use WOLFI images and CPU copies.
    TF_WARN("WOLFI copies AOV %s through the CPU: %s", _aovName.GetText(),
            slot.reason.c_str());
    _hostSharingFailed = true;
  }
  const bool trySharing = glContext && format != HdFormatInt32 && !_sharingFailed;
  if (trySharing)
    slot.shared = HdWolfiSharedImage::Create(_engine.Context(), glContext, vkFormat,
                                             usage, desc, false, slot.reason);
  else if (_sharingFailed)
    slot.reason = "shared semaphore rejected; using staging for this OpenGL context";
  else if (format == HdFormatInt32)
    slot.reason = "integer AOV";
  else
    slot.reason = "no current OpenGL context";
  if (slot.shared)
    slot.image = std::shared_ptr<whzcore::Texture>(slot.shared, &slot.shared->Image());
  else
    slot.image = _engine.Context()->createTexture(
        VK_IMAGE_TYPE_2D, vkFormat, 0, usage,
        {uint32_t(dimensions[0]), uint32_t(dimensions[1]), 1}, 1, 1,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (!slot.shared && trySharing) {
    std::string copyReason;
    slot.shared = HdWolfiSharedImage::Create(
        _engine.Context(), glContext, vkFormat,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, desc, true,
        copyReason);
    if (copyReason != slot.reason) slot.reason += "; GPU copy: " + copyReason;
  }
  if (slot.shared) _engine.NoteSharedImageImport();
  return true;
}

unsigned int HdWolfiRenderBuffer::GetWidth() const { return std::max(_dimensions[0], 0); }
unsigned int HdWolfiRenderBuffer::GetHeight() const {
  return std::max(_dimensions[1], 0);
}
unsigned int HdWolfiRenderBuffer::GetDepth() const { return std::max(_dimensions[2], 0); }
HdFormat HdWolfiRenderBuffer::GetFormat() const { return _format; }
bool HdWolfiRenderBuffer::IsMultiSampled() const { return false; }

void* HdWolfiRenderBuffer::Map() {
  if (!GetImage() || !_converged) return nullptr;
  if (!_mapCount.load()) {
    _readback.resize(
        HgiGetDataSize(HdxHgiConversions::GetHgiFormat(_format), _dimensions));
    _PrepareReadback();
    _engine.Readback(*GetImage(), _readback);
  }
  _mapCount.fetch_add(1);
  return _readback.data();
}

void HdWolfiRenderBuffer::Unmap() {
  uint32_t count = _mapCount.load();
  while (count > 0 && !_mapCount.compare_exchange_weak(count, count - 1)) {
  }
}
bool HdWolfiRenderBuffer::IsMapped() const { return _mapCount.load() > 0; }
void HdWolfiRenderBuffer::Resolve() {}
bool HdWolfiRenderBuffer::IsConverged() const { return _converged; }
HgiTextureHandle HdWolfiRenderBuffer::GetTexture(
    Hgi* hgi, const HdWolfiGLContext* glContext, bool* uploaded) const {
  if (uploaded) *uploaded = false;
  if (!hgi || !GetImage() || !_converged) return {};
  // The host samples the texture WOLFI rendered into; there is nothing to copy.
  if (const auto& host = GetHostImage(); host && hgi == _hgi) return host->HostTexture();
  const bool openGL = hgi->GetAPIName() == HgiTokens->OpenGL;
  if (openGL && (!glContext || !glContext->IsCurrent())) return {};
  auto& output = _textures[hgi];
  if (output.current) return output.texture;
  const UnpackState unpack(openGL);
  HgiTextureDesc desc;
  desc.debugName = "WOLFI " + _aovName.GetString();
  desc.dimensions = _dimensions;
  desc.format = HdxHgiConversions::GetHgiFormat(_format);
  desc.usage = HgiTextureUsageBitsShaderRead |
               (HdAovHasDepthSemantic(_aovName) ? HgiTextureUsageBitsDepthTarget
                                                : HgiTextureUsageBitsColorTarget);
  if (!output.texture) output.texture = hgi->CreateTexture(desc);
  if (!output.texture) return {};
  std::vector<uint8_t> bytes(HgiGetDataSize(desc.format, desc.dimensions));
  _PrepareReadback();
  _engine.Readback(*GetImage(), bytes);
  auto cmds = hgi->CreateBlitCmds();
  HgiTextureCpuToGpuOp upload;
  upload.cpuSourceBuffer = bytes.data();
  upload.bufferByteSize = bytes.size();
  upload.gpuDestinationTexture = output.texture;
  cmds->CopyTextureCpuToGpu(upload);
  hgi->SubmitCmds(cmds.get(), HgiSubmitWaitTypeWaitUntilCompleted);
  output.current = true;
  if (uploaded) *uploaded = true;
  return output.texture;
}

void HdWolfiRenderBuffer::_PrepareReadback() const {
  const auto& host = GetHostImage();
  auto* vulkanHost = _engine.VulkanHost();
  if (!host || !vulkanHost) return;
  // WOLFI's queue orders the copy after its render; the host's work must finish too.
  vulkanHost->WaitHostIdle();
  host->Texture().setImageLayout(host->HostLayout());
}

VtValue HdWolfiRenderBuffer::GetResource(bool) const {
  return VtValue(GetTexture(_hgi, _allocationGLContext.get()));
}

void HdWolfiRenderBuffer::Invalidate() {
  for (auto& [hgi, output] : _textures) output.current = false;
}

void HdWolfiRenderBuffer::ClearGLTextures() {
  std::erase_if(_textures, [](auto& entry) {
    auto& [hgi, output] = entry;
    if (hgi->GetAPIName() != HgiTokens->OpenGL) return false;
    auto texture = output.texture;
    if (texture) hgi->DestroyTexture(&texture);
    return true;
  });
}

void HdWolfiRenderBuffer::RetireFailedPresentation() {
  const auto& active = _slots[_activeSlot];
  if (!active.shared || active.shared->IsUsable()) return;
  if (active.image.get() == &active.shared->Image()) _converged = false;
  _sharingFailed = true;
  for (auto& slot : _slots) {
    if (slot.shared && slot.image.get() == &slot.shared->Image()) slot.image.reset();
    slot.shared.reset();
    slot.reason = "shared semaphore rejected; using staging for this OpenGL context";
  }
}

void HdWolfiRenderBuffer::_Deallocate() {
  for (auto& [hgi, output] : _textures)
    if (output.texture) hgi->DestroyTexture(&output.texture);
  _textures.clear();
  _slots = {};
  _dimensions = GfVec3i(0);
  _format = HdFormatInvalid;
  _converged = false;
  _mapCount.store(0);
  _readback.clear();
}

PXR_NAMESPACE_CLOSE_SCOPE
