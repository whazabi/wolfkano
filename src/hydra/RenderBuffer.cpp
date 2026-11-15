#include "RenderBuffer.h"

#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hdx/hgiConversions.h>
#include <pxr/imaging/hgi/blitCmds.h>
#include <pxr/imaging/hgi/blitCmdsOps.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/types.h>

#include <algorithm>

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiRenderBuffer::HdWolfiRenderBuffer(Hgi* const hgi, const SdfPath& id,
                                         const TfToken& aovName)
    : HdRenderBuffer(id), _hgi(hgi), _aovName(aovName) {}

HdWolfiRenderBuffer::~HdWolfiRenderBuffer() { _Deallocate(); }

bool HdWolfiRenderBuffer::Allocate(const GfVec3i& dimensions, HdFormat format,
                                   bool multiSampled) {
  if (!_hgi || dimensions[0] <= 0 || dimensions[1] <= 0 ||
      dimensions[2] <= 0 || multiSampled) {
    _Deallocate();
    return false;
  }

  const HgiFormat hgiFormat = HdxHgiConversions::GetHgiFormat(format);
  if (hgiFormat == HgiFormatInvalid) {
    _Deallocate();
    return false;
  }
  if (_texture && dimensions == _dimensions && format == _format) {
    _converged = false;
    return true;
  }

  _Deallocate();
  HgiTextureDesc desc;
  desc.debugName = "HdWolfi " + _aovName.GetString() + " AOV";
  desc.dimensions = dimensions;
  desc.type = dimensions[2] > 1 ? HgiTextureType3D : HgiTextureType2D;
  desc.format = hgiFormat;
  desc.sampleCount = HgiSampleCount1;
  desc.usage = HdAovHasDepthSemantic(_aovName)
                   ? HgiTextureUsageBitsDepthTarget | HgiTextureUsageBitsShaderRead
                   : HgiTextureUsageBitsColorTarget | HgiTextureUsageBitsShaderRead;
  _texture = _hgi->CreateTexture(desc);
  if (!_texture) {
    return false;
  }
  _dimensions = dimensions;
  _format = format;
  return true;
}

unsigned int HdWolfiRenderBuffer::GetWidth() const {
  return std::max(_dimensions[0], 0);
}
unsigned int HdWolfiRenderBuffer::GetHeight() const {
  return std::max(_dimensions[1], 0);
}
unsigned int HdWolfiRenderBuffer::GetDepth() const {
  return std::max(_dimensions[2], 0);
}
HdFormat HdWolfiRenderBuffer::GetFormat() const { return _format; }
bool HdWolfiRenderBuffer::IsMultiSampled() const { return false; }

void* HdWolfiRenderBuffer::Map() {
  if (!_texture || !_hgi) {
    return nullptr;
  }
  const size_t byteSize = HgiGetDataSize(_texture->GetDescriptor().format,
                                         _dimensions);
  _readback.resize(byteSize);
  HgiTextureGpuToCpuOp op;
  op.gpuSourceTexture = _texture;
  op.cpuDestinationBuffer = _readback.data();
  op.destinationBufferByteSize = byteSize;
  HgiBlitCmdsUniquePtr cmds = _hgi->CreateBlitCmds();
  cmds->CopyTextureGpuToCpu(op);
  _hgi->SubmitCmds(cmds.get(), HgiSubmitWaitTypeWaitUntilCompleted);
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
VtValue HdWolfiRenderBuffer::GetResource(bool) const { return VtValue(_texture); }

void HdWolfiRenderBuffer::_Deallocate() {
  if (_texture && _hgi) {
    _hgi->DestroyTexture(&_texture);
  }
  _dimensions = GfVec3i(0);
  _format = HdFormatInvalid;
  _converged = false;
  _mapCount.store(0);
  _readback.clear();
}

PXR_NAMESPACE_CLOSE_SCOPE
