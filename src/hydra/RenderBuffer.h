#pragma once

#include <pxr/base/gf/vec3i.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hgi/texture.h>

#include <atomic>
#include <cstdint>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE

class Hgi;

// HdRenderBuffer is retained solely because the 26.05 legacy-control ABI uses
// it to expose task AOVs. Storage and rendering are entirely Hgi-backed.
class HdWolfiRenderBuffer final : public HdRenderBuffer {
 public:
  HdWolfiRenderBuffer(Hgi* hgi, const SdfPath& id, const TfToken& aovName);
  ~HdWolfiRenderBuffer() override;

  bool Allocate(const GfVec3i& dimensions, HdFormat format,
                bool multiSampled) override;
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
  VtValue GetResource(bool multiSampled) const override;

  HgiTextureHandle GetTexture() const { return _texture; }
  const TfToken& GetAovName() const { return _aovName; }
  void SetConverged(bool converged) { _converged = converged; }

 protected:
  void _Deallocate() override;

 private:
  Hgi* const _hgi;
  TfToken _aovName;
  GfVec3i _dimensions{0};
  HdFormat _format = HdFormatInvalid;
  HgiTextureHandle _texture;
  bool _converged = false;
  std::atomic<uint32_t> _mapCount{0};
  std::vector<uint8_t> _readback;
};

PXR_NAMESPACE_CLOSE_SCOPE
