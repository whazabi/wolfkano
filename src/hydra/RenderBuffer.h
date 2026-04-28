#pragma once

#include <pxr/base/gf/vec3i.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/types.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiRenderBuffer final : public HdRenderBuffer {
 public:
  explicit HdWolfiRenderBuffer(const SdfPath& id);
  ~HdWolfiRenderBuffer() override = default;

  bool Allocate(GfVec3i const& dimensions, HdFormat format, bool multiSampled) override;

  unsigned int GetWidth() const override;
  unsigned int GetHeight() const override;
  unsigned int GetDepth() const override;
  HdFormat GetFormat() const override;
  bool IsMultiSampled() const override;

  void* Map() override;
  void Unmap() override;
  bool IsMapped() const override;

  void Resolve() override;
  bool IsConverged() const override;

  void SetData(const void* data, size_t size);
  void SetConverged(bool converged);

 protected:
  void _Deallocate() override;

 private:
  static size_t _BytesPerPixel(HdFormat format);

  GfVec3i _dimensions{0, 0, 0};
  HdFormat _format = HdFormatInvalid;
  bool _multiSampled = false;
  bool _converged = false;
  std::atomic<uint32_t> _mapCount{0};
  std::vector<uint8_t> _data;
};

PXR_NAMESPACE_CLOSE_SCOPE
