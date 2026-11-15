#include "SceneIndex.h"

#include <pxr/imaging/hd/retainedDataSource.h>

#include "PrimFactory.h"

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiSceneIndex::HdWolfiSceneIndex(const HdSceneIndexBaseRefPtr& terminalSceneIndex,
                                     HdWolfiSession* session)
    : _noticeBatchingSceneIndex(HdsiPrimTypeNoticeBatchingSceneIndex::New(
          terminalSceneIndex,
          HdWolfiPrimFactory::GetPrimTypeNoticeBatchingSceneIndexCreateArgs())),
      _primManagingSceneIndexObserver(HdsiPrimManagingSceneIndexObserver::New(
          _noticeBatchingSceneIndex, _Args(session))) {}

HdContainerDataSourceHandle HdWolfiSceneIndex::_Args(HdWolfiSession* session) {
  using DataSource =
      HdRetainedTypedSampledDataSource<HdsiPrimManagingSceneIndexObserver::PrimFactoryBaseHandle>;

  return HdRetainedContainerDataSource::New(
      HdsiPrimManagingSceneIndexObserverTokens->primFactory,
      DataSource::New(std::make_shared<HdWolfiPrimFactory>(session)));
}

void HdWolfiSceneIndex::Update() { _noticeBatchingSceneIndex->Flush(); }

PXR_NAMESPACE_CLOSE_SCOPE
