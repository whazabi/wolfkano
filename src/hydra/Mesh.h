#pragma once

#include <pxr/imaging/hd/meshSchema.h>
#include <pxr/imaging/hd/meshTopologySchema.h>
#include <pxr/imaging/hd/primvarSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/xformSchema.h>

#include "PrimBase.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiMesh final : public HdWolfiPrimBase {
 public:
  HdWolfiMesh(HdContainerDataSourceHandle source, const SdfPath& primPath,
              const HdsiPrimManagingSceneIndexObserver* observer,
              HdWolfiSession* session);
  ~HdWolfiMesh() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  // pointsOnly: only points (and normals when normalsDirty) changed, so topology,
  // triangulation and UVs can be reused from the current geometry.
  void _Sync(const HdsiPrimManagingSceneIndexObserver* observer, bool geometryDirty = true,
             bool pointsOnly = false, bool normalsDirty = false);
  // Read only the transform; falls back to _Sync when the session needs an upsert.
  void _SyncTransform(const HdsiPrimManagingSceneIndexObserver* observer);
  // Read the transform and skinning pose; falls back to _Sync when needed.
  void _SyncPose(const HdsiPrimManagingSceneIndexObserver* observer);
  // What a queued sync must refresh, in increasing scope.
  enum class _Scope : uint8_t { Transform, Pose, Properties, Geometry };
  // Defer work to HdWolfiSession::RunQueuedSyncs, which runs prims in parallel.
  // Pending scope and flags accumulate until the queued sync runs.
  void _Queue(const HdsiPrimManagingSceneIndexObserver* observer, _Scope scope,
              bool pointsOnly = false, bool normalsDirty = false);
  HdWolfiMeshData _data;
  _Scope _pendingScope = _Scope::Transform;
  bool _queued = false, _pendingPointsOnly = true, _pendingNormals = false;
};

PXR_NAMESPACE_CLOSE_SCOPE
