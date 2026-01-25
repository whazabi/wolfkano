#pragma once

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiSceneIndex {
 public:
  HdWolfiSceneIndex(const HdSceneIndexBaseRefPtr& inputSceneIndex,
                    HdWolfiSession* renderParam);

  void Update();

 private:
  static HdContainerDataSourceHandle _Args(HdWolfiSession* const renderParam);

  HdsiPrimTypeNoticeBatchingSceneIndexRefPtr _noticeBatchingSceneIndex;
  HdsiPrimManagingSceneIndexObserverRefPtr _primManagingSceneIndexObserver;
};

PXR_NAMESPACE_CLOSE_SCOPE