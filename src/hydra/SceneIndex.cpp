#include "SceneIndex.h"

#include <pxr/imaging/hdsi/primManagingSceneIndexObserver.h>
#include <pxr/imaging/hdsi/primTypeNoticeBatchingSceneIndex.h>

#include "HdPrimFactory.h"

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiSceneIndex::HdWolfiSceneIndex(const HdSceneIndexBaseRefPtr& terminalSceneIndex,
                                     HdWolfiRenderer* renderParam)
    : _noticeBatchingSceneIndex(HdsiPrimTypeNoticeBatchingSceneIndex::New(
          terminalSceneIndex,
          HdWolfiPrimFactory::GetPrimTypeNoticeBatchingSceneIndexInputArgs())),
      _primManagingSceneIndexObserver(HdsiPrimManagingSceneIndexObserver::New(
          _noticeBatchingSceneIndex, _Args(renderParam))) {}

HdContainerDataSourceHandle HdWolfiSceneIndex::_Args(HdWolfiRenderer* const renderParam) {
  using DataSrc = HdRetainedTypedSampledDataSource<
      HdsiPrimManagingSceneIndexObserver::PrimFactoryBaseHandle>;

  return HdRetainedContainerDataSource::New(
      HdsiPrimManagingSceneIndexObserverTokens->primFactory,
      DataSrc::New(std::make_shared<HdWolfiPrimFactory>(renderParam)));
}

void HdWolfiSceneIndex::Update() {
  _noticeBatchingSceneIndex->Flush();
  return;
}
PXR_NAMESPACE_CLOSE_SCOPE