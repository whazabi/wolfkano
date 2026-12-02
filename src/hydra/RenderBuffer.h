#pragma once

#include <pxr/base/gf/vec3i.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hgi/texture.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#include "EngineAdapter.h"
#include "VulkanHost.h"

namespace whzcore {
class Texture;
}

PXR_NAMESPACE_OPEN_SCOPE

class Hgi;
class HdWolfiGLContext;
class HdWolfiSharedImage;

// The render image is a host texture when WOLFI shares an HgiVulkan host's
// GPU. Otherwise WOLFI owns it, and Hgi textures are populated on demand.
class HdWolfiRenderBuffer final : public HdRenderBuffer {
 public:
  HdWolfiRenderBuffer(HdWolfiEngineAdapter& engine, Hgi* hgi, const SdfPath& id,
                      const TfToken& aovName);
  ~HdWolfiRenderBuffer() override;

  bool Allocate(const GfVec3i& dimensions, HdFormat format, bool multiSampled) override;
  bool Allocate(const GfVec3i& dimensions, HdFormat format, bool multiSampled,
                const std::shared_ptr<HdWolfiGLContext>& glContext);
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

  const auto& GetImage() const { return _slots[_activeSlot].image; }
  const auto& GetSharedImage() const { return _slots[_activeSlot].shared; }
  const auto& GetHostImage() const { return _slots[_activeSlot].host; }
  const auto& GetPresentationReason() const { return _slots[_activeSlot].reason; }
  HgiTextureHandle GetTexture(Hgi* hgi, const HdWolfiGLContext* glContext,
                              bool* uploaded = nullptr) const;
  void ClearGLTextures();
  void RetireFailedPresentation();
  void Invalidate();
  const TfToken& GetAovName() const { return _aovName; }
  void SetConverged(bool converged) { _converged = converged; }

 protected:
  void _Deallocate() override;

 private:
  // Readbacks of a host image wait for the host, which may have written it.
  void _PrepareReadback() const;
  HdWolfiEngineAdapter& _engine;
  Hgi* const _hgi;
  TfToken _aovName;
  GfVec3i _dimensions{0};
  HdFormat _format = HdFormatInvalid;
  struct Allocation {
    std::shared_ptr<whzcore::Texture> image;
    std::shared_ptr<HdWolfiSharedImage> shared;
    std::shared_ptr<HdWolfiVulkanHost::Image> host;
    std::string reason;
  };
  std::array<Allocation, HdWolfiEngineAdapter::FrameSlotCount> _slots;
  size_t _activeSlot = 0;
  struct HostTexture {
    HgiTextureHandle texture;
    bool current = false;
  };
  mutable std::map<Hgi*, HostTexture> _textures;
  std::shared_ptr<HdWolfiGLContext> _allocationGLContext;
  bool _sharingFailed = false;
  bool _hostSharingFailed = false;
  bool _converged = false;
  std::atomic<uint32_t> _mapCount{0};
  std::vector<uint8_t> _readback;
};

PXR_NAMESPACE_CLOSE_SCOPE
