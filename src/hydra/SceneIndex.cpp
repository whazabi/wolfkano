#include "SceneIndex.h"

#include <pxr/imaging/hd/retainedDataSource.h>

#include "PrimFactory.h"

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiSceneIndex::HdWolfiSceneIndex(const HdSceneIndexBaseRefPtr& terminalSceneIndex,
                                     HdWolfiSession* renderParam)
    : _noticeBatchingSceneIndex(HdsiPrimTypeNoticeBatchingSceneIndex::New(
          terminalSceneIndex,
          HdWolfiPrimFactory::GetPrimTypeNoticeBatchingSceneIndexInputArgs())),
      _primManagingSceneIndexObserver(HdsiPrimManagingSceneIndexObserver::New(
          _noticeBatchingSceneIndex, _Args(renderParam))) {}

HdContainerDataSourceHandle HdWolfiSceneIndex::_Args(HdWolfiSession* renderParam) {
  using DataSource =
      HdRetainedTypedSampledDataSource<HdsiPrimManagingSceneIndexObserver::PrimFactoryBaseHandle>;

  return HdRetainedContainerDataSource::New(
      HdsiPrimManagingSceneIndexObserverTokens->primFactory,
      DataSource::New(std::make_shared<HdWolfiPrimFactory>(renderParam)));
}

void HdWolfiSceneIndex::Update() { _noticeBatchingSceneIndex->Flush(); }

PXR_NAMESPACE_CLOSE_SCOPE
