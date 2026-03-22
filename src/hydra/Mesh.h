#pragma once

#include <pxr/imaging/hd/meshSchema.h>
#include <pxr/imaging/hd/meshUtil.h>
#include <pxr/imaging/hd/primOriginSchema.h>
#include <pxr/imaging/hd/primvarSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hdsi/primManagingSceneIndexObserver.h>
#include <pxr/pxr.h>

#include "PrimBase.h"
#include "Session.h"
#include "engine/Mesh.h"
#include "engine/Object.h"

PXR_NAMESPACE_OPEN_SCOPE

using HdWolfiMeshHandle = std::shared_ptr<class HdWolfiMesh>;

class HdWolfiMesh : public HdWolfiPrimBase {
 public:
  HdWolfiMesh(HdContainerDataSourceHandle const& source, SdfPath const& primPath,
              const HdsiPrimManagingSceneIndexObserver* observer,
              HdWolfiSession* renderParam);
  ~HdWolfiMesh() override = default;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  bool set_motion_vertex(HdPrimvarsSchema const& primvarsSchema);
  void set_motion_transform(HdMatrixDataSourceHandle transform_src);

  void compute_topology(HdMeshSchema& schema, const SdfPath& path);
  void compute_normals(HdPrimvarsSchema& schema, const SdfPath& path,
                       cost double time_offset);

  whzengine::Mesh* _mesh = nullptr;
  whzengine::Object* _instance = nullptr;

  HdMeshutil _util;
  HdMeshTopology _topology;
  VtIntArray _face_params;
  SdfPath _path;
};

PXR_NAMESPACE_CLOSE_SCOPE