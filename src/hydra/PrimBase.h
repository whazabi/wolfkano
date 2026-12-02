#pragma once

#include <pxr/imaging/hd/sceneIndex.h>
#include <pxr/imaging/hd/sceneIndexObserver.h>
#include <pxr/imaging/hdsi/primManagingSceneIndexObserver.h>

#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiPrimBase : public HdsiPrimManagingSceneIndexObserver::PrimBase {
 public:
  HdWolfiPrimBase(HdContainerDataSourceHandle source, const SdfPath& primPath,
                  HdWolfiSession* session)
      : _source(std::move(source)), _primPath(primPath), _session(session) {}
  ~HdWolfiPrimBase() override = default;

 protected:
  HdContainerDataSourceHandle _GetLatestSource(
      const HdsiPrimManagingSceneIndexObserver* observer) const {
    return observer->GetSceneIndex()->GetPrim(_primPath).dataSource;
  }

  // A replacement prim can register before the old RAII object is destroyed.
  // Its destructor must not erase the replacement's session record.
  uint64_t _registration = 0;
  HdContainerDataSourceHandle _source;
  SdfPath _primPath;
  HdWolfiSession* const _session;
};

PXR_NAMESPACE_CLOSE_SCOPE
