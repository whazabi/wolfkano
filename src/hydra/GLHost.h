#pragma once

#include <pxr/base/vt/dictionary.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace whzcore {
class Context;
}

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiGLContext;
class HdWolfiRenderBuffer;
class Hgi;
class HgiInterop;
struct HdxPresentTaskParams;

// Hands rendered Vulkan images to the current OpenGL viewport on demand.
class HdWolfiGLHost {
 public:
  explicit HdWolfiGLHost(Hgi* hostHgi);
  ~HdWolfiGLHost();

  const std::shared_ptr<HdWolfiGLContext>& Context() const { return _glContext; }
  void CaptureContext();
  void ResetContext(const std::function<void()>& clearGLTextures);

  // False if a semaphore failed and the affected AOVs need to be rerendered.
  bool Present(const HdxPresentTaskParams& params, HdWolfiRenderBuffer* color,
               HdWolfiRenderBuffer* depth,
               const std::shared_ptr<whzcore::Context>& context);
  void GetStats(VtDictionary& stats) const;
  int64_t PresentationWaits() const;

 private:
  struct SharedPresentation;
  Hgi* const _hostHgi;
  std::shared_ptr<HdWolfiGLContext> _glContext;
  std::unique_ptr<Hgi> _ownedPresentationHgi;
  std::unique_ptr<HgiInterop> _interop;
  // Retains images until their Vulkan submissions finish, even across GL context changes.
  std::unique_ptr<SharedPresentation> _sharedPresentation;
  std::string _mode = "none";
  VtDictionary _outputs;
  int64_t _copies = 0, _staging = 0, _failures = 0;
};

PXR_NAMESPACE_CLOSE_SCOPE
