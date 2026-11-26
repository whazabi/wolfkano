#include "RenderBuffer.h"

#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hdx/hgiConversions.h>
#include <pxr/imaging/hgi/blitCmds.h>
#include <pxr/imaging/hgi/blitCmdsOps.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/types.h>

#include <algorithm>

#include "EngineAdapter.h"
#include "SharedImage.h"
#include "core/Texture.h"

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiRenderBuffer::HdWolfiRenderBuffer(HdWolfiEngineAdapter& engine, Hgi* hgi,
                                         const SdfPath& id, const TfToken& aovName)
    : HdRenderBuffer(id), _engine(engine), _hgi(hgi), _aovName(aovName) {}

HdWolfiRenderBuffer::~HdWolfiRenderBuffer() { _Deallocate(); }

bool HdWolfiRenderBuffer::Allocate(const GfVec3i& dimensions, HdFormat format,
                                   bool multiSampled) {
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
          HdAovHasDepthSemantic(_aovName) ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_R32_SFLOAT;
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
  const auto* glContext =
      format == HdFormatInt32 ? nullptr : HdWolfiSharedImage::CurrentGLContext();
  if (_image && dimensions == _dimensions && format == _format &&
      (!_shared || _shared->IsUsable()) &&
      (!glContext || glContext == _allocationGLContext))
    return true;

  _Deallocate();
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
  if (format != HdFormatInt32)
    _shared = HdWolfiSharedImage::Create(_engine.Context(), vkFormat, usage, desc);
  if (_shared)
    _image = std::shared_ptr<whzcore::Texture>(_shared, &_shared->Image());
  else
    _image = _engine.Context()->createTexture(
        VK_IMAGE_TYPE_2D, vkFormat, 0, usage,
        {uint32_t(dimensions[0]), uint32_t(dimensions[1]), 1}, 1, 1,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (!_shared && format != HdFormatInt32)
    _shared = HdWolfiSharedImage::Create(
        _engine.Context(), vkFormat,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, desc, true);
  _allocationGLContext = glContext;
  _dimensions = dimensions;
  _format = format;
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
  if (!_image || !_converged) return nullptr;
  if (!_mapCount.load()) {
    _readback.resize(
        HgiGetDataSize(HdxHgiConversions::GetHgiFormat(_format), _dimensions));
    _engine.Readback(*_image, _readback);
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
HgiTextureHandle HdWolfiRenderBuffer::GetTexture(Hgi* hgi) const {
  if (!hgi || !_image || !_converged) return {};
  auto& output = _textures[hgi];
  if (output.current) return output.texture;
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
  _engine.Readback(*_image, bytes);
  auto cmds = hgi->CreateBlitCmds();
  HgiTextureCpuToGpuOp upload;
  upload.cpuSourceBuffer = bytes.data();
  upload.bufferByteSize = bytes.size();
  upload.gpuDestinationTexture = output.texture;
  cmds->CopyTextureCpuToGpu(upload);
  hgi->SubmitCmds(cmds.get(), HgiSubmitWaitTypeWaitUntilCompleted);
  output.current = true;
  return output.texture;
}

VtValue HdWolfiRenderBuffer::GetResource(bool) const { return VtValue(GetTexture(_hgi)); }

void HdWolfiRenderBuffer::Invalidate() {
  for (auto& [hgi, output] : _textures) output.current = false;
}

void HdWolfiRenderBuffer::_Deallocate() {
  for (auto& [hgi, output] : _textures)
    if (output.texture) hgi->DestroyTexture(&output.texture);
  _textures.clear();
  _image.reset();
  _shared.reset();
  _dimensions = GfVec3i(0);
  _format = HdFormatInvalid;
  _converged = false;
  _mapCount.store(0);
  _readback.clear();
}

PXR_NAMESPACE_CLOSE_SCOPE
