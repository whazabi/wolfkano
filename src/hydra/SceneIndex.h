#pragma

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiSceneIndex {
 public:
  HdWolfiSceneIndex(const HdSceneIndexBaseRefPtr& inputSceneIndex,
                    HdWolfiRenderer* renderParam);

  void Update();

 private:
  static HdContainerDataSourceHandle _Args(HdWolfiRenderer* const renderParam);

  HdsiPrimTypeNoticeBatchingSceneIndexRefPtr _noticeBatchingSceneIndex;
  HdsiPrimManagingSceneIndexObserverRefPtr _primManagingSceneIndexObserver;
};

PXR_NAMESPACE_CLOSE_SCOPE