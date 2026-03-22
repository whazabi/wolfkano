#pragma once

#include <pxr/imaging/hd/dataSource.h>
#include <pxr/imaging/hd/sceneIndex.h>
#include <pxr/imaging/hdsi/primManagingSceneIndexObserver.h>
#include <pxr/imaging/hdsi/primTypeNoticeBatchingSceneIndex.h>

#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiSceneIndex {
 public:
  HdWolfiSceneIndex(const HdSceneIndexBaseRefPtr& inputSceneIndex,
                    HdWolfiSession* renderParam);

  void Update();

 private:
  static HdContainerDataSourceHandle _Args(HdWolfiSession* renderParam);

  HdsiPrimTypeNoticeBatchingSceneIndexRefPtr _noticeBatchingSceneIndex;
  HdsiPrimManagingSceneIndexObserverRefPtr _primManagingSceneIndexObserver;
};

PXR_NAMESPACE_CLOSE_SCOPE
