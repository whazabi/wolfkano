#pragma once

#include <pxr/imaging/hd/materialBindingsSchema.h>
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
              const HdsiPrimManagingSceneIndexObserver* observer, HdWolfiSession* renderParam);
  ~HdWolfiMesh() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver* observer);
};

PXR_NAMESPACE_CLOSE_SCOPE
