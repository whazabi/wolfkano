#pragma once

#include <pxr/imaging/hd/sceneIndex.h>
#include <pxr/imaging/hd/sceneIndexObserver.h>
#include <pxr/imaging/hdsi/primManagingSceneIndexObserver.h>

#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiPrimBase : public HdsiPrimManagingSceneIndexObserver::PrimBase {
 public:
  HdWolfiPrimBase(HdContainerDataSourceHandle source, const SdfPath& primPath,
                  HdWolfiSession* renderParam)
      : _source(std::move(source)), _primPath(primPath), _renderParam(renderParam) {}
  ~HdWolfiPrimBase() override = default;

 protected:
  HdContainerDataSourceHandle _GetLatestSource(
      const HdsiPrimManagingSceneIndexObserver* observer) const {
    return observer->GetSceneIndex()->GetPrim(_primPath).dataSource;
  }

  HdContainerDataSourceHandle _source;
  SdfPath _primPath;
  HdWolfiSession* const _renderParam;
};

PXR_NAMESPACE_CLOSE_SCOPE
