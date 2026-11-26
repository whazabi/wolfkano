#pragma once

#include <pxr/base/gf/vec3i.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hgi/texture.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace whzcore {
class Texture;
}

PXR_NAMESPACE_OPEN_SCOPE

class Hgi;
class HdWolfiEngineAdapter;
class HdWolfiSharedImage;

// WOLFI owns the render image. Hgi textures are populated on demand.
class HdWolfiRenderBuffer final : public HdRenderBuffer {
 public:
  HdWolfiRenderBuffer(HdWolfiEngineAdapter& engine, Hgi* hgi, const SdfPath& id,
                      const TfToken& aovName);
  ~HdWolfiRenderBuffer() override;

  bool Allocate(const GfVec3i& dimensions, HdFormat format, bool multiSampled) override;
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

  const auto& GetImage() const { return _image; }
  HgiTextureHandle GetTexture(Hgi* hgi) const;
  const auto& GetSharedImage() const { return _shared; }
  void Invalidate();
  const TfToken& GetAovName() const { return _aovName; }
  void SetConverged(bool converged) { _converged = converged; }

 protected:
  void _Deallocate() override;

 private:
  HdWolfiEngineAdapter& _engine;
  Hgi* const _hgi;
  TfToken _aovName;
  GfVec3i _dimensions{0};
  HdFormat _format = HdFormatInvalid;
  std::shared_ptr<whzcore::Texture> _image;
  std::shared_ptr<HdWolfiSharedImage> _shared;
  struct HostTexture {
    HgiTextureHandle texture;
    bool current = false;
  };
  mutable std::map<Hgi*, HostTexture> _textures;
  const void* _allocationGLContext = nullptr;
  bool _converged = false;
  std::atomic<uint32_t> _mapCount{0};
  std::vector<uint8_t> _readback;
};

PXR_NAMESPACE_CLOSE_SCOPE
