#include "RenderBuffer.h"

#include <algorithm>
#include <cstring>

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiRenderBuffer::HdWolfiRenderBuffer(const SdfPath& id) : HdRenderBuffer(id) {}

bool HdWolfiRenderBuffer::Allocate(GfVec3i const& dimensions, HdFormat format,
                                   bool multiSampled) {
  if (dimensions[0] <= 0 || dimensions[1] <= 0 || dimensions[2] <= 0) {
    _Deallocate();
    return false;
  }

  const size_t bytesPerPixel = _BytesPerPixel(format);
  if (bytesPerPixel == 0) {
    _Deallocate();
    return false;
  }

  _dimensions = dimensions;
  _format = format;
  _multiSampled = multiSampled;
  _converged = false;
  _mapCount = 0;
  _data.assign(static_cast<size_t>(dimensions[0]) * static_cast<size_t>(dimensions[1]) *
                   static_cast<size_t>(dimensions[2]) * bytesPerPixel,
               0);
  return true;
}

unsigned int HdWolfiRenderBuffer::GetWidth() const { return std::max(_dimensions[0], 0); }

unsigned int HdWolfiRenderBuffer::GetHeight() const { return std::max(_dimensions[1], 0); }

unsigned int HdWolfiRenderBuffer::GetDepth() const { return std::max(_dimensions[2], 0); }

HdFormat HdWolfiRenderBuffer::GetFormat() const { return _format; }

bool HdWolfiRenderBuffer::IsMultiSampled() const { return _multiSampled; }

void* HdWolfiRenderBuffer::Map() {
  ++_mapCount;
  return _data.empty() ? nullptr : _data.data();
}

void HdWolfiRenderBuffer::Unmap() {
  if (_mapCount > 0) {
    --_mapCount;
  }
}

bool HdWolfiRenderBuffer::IsMapped() const { return _mapCount > 0; }

void HdWolfiRenderBuffer::Resolve() {}

bool HdWolfiRenderBuffer::IsConverged() const { return _converged; }

void HdWolfiRenderBuffer::SetData(const void* data, size_t size) {
  if (!data || size != _data.size()) {
    return;
  }
  std::memcpy(_data.data(), data, size);
}

void HdWolfiRenderBuffer::SetConverged(bool converged) { _converged = converged; }

void HdWolfiRenderBuffer::_Deallocate() {
  _dimensions = GfVec3i(0);
  _format = HdFormatInvalid;
  _multiSampled = false;
  _converged = false;
  _mapCount = 0;
  _data.clear();
}

size_t HdWolfiRenderBuffer::_BytesPerPixel(HdFormat format) {
  switch (format) {
    case HdFormatUNorm8Vec4:
      return 4;
    case HdFormatFloat32:
      return sizeof(float);
    case HdFormatFloat32Vec4:
      return sizeof(float) * 4;
    default:
      return 0;
  }
}

PXR_NAMESPACE_CLOSE_SCOPE
