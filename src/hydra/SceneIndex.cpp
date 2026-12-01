#include "SceneIndex.h"

#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hdsi/extComputationPrimvarPruningSceneIndex.h>

#include "PrimFactory.h"
#include "SkinningSceneIndex.h"

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiSceneIndex::HdWolfiSceneIndex(const HdSceneIndexBaseRefPtr& terminalSceneIndex,
                                     HdWolfiSession* session)
    // UsdSkel (and other ext-computation producers) block primvars:points and
    // publish the skinned points only as extComputationPrimvars. The skinning
    // scene index hands linear-blend skinning to WOLFI's GPU skinning pass; the
    // pruning scene index evaluates any remaining computations on the CPU and
    // presents them as regular primvars.
    : _noticeBatchingSceneIndex(HdsiPrimTypeNoticeBatchingSceneIndex::New(
          HdSiExtComputationPrimvarPruningSceneIndex::New(
              HdWolfiSkinningSceneIndex::New(terminalSceneIndex)),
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
