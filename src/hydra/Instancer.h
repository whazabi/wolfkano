#pragma once

#include <pxr/imaging/hd/instancer.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiInstancer : HdInstancer {
 public:
  HdWolfiInstancer(HdSceneDelegate* delegate, SdfPath const& id);

  ~HdWolfiInstancer() override = default;

  void Sync(HdSceneDelegate* sceneDelegate, HdRenderParam* renderParam,
            HdDirtyBits* dirtyBits) override;

 private:
  void _SyncPrimvars();

  VtVec3fArray _translate;
  VtVec4fArray _rotate;
  VtVec3fArray _scale;
  VtMatrix4dArray _instanceTransform;
};

PXR_NAMESPACE_CLOSE_SCOPE