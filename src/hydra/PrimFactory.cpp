#include "HdPrimFactory.h"
#include "Mesh.h"

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiPrimFactory::HdWolfiPrimFactory(HdWolfiSession* const renderParam)
    : _renderParam(renderParam) {}

HdsiPrimManagingSceneIndexObserver::PrimBaseHandle HdWolfiPrimFactory::CreatePrim(
    const HdSceneIndexObserver::AddedPrimEntry& entry,
    const HdsiPrimManagingSceneIndexObserver* observer) {
  auto type = entry.primType;

  if (entry.primType == HdPrimTypeTokens->mesh) {
    return std::make_shared<HdWolfiMesh>(_GetPrimSource(observer, entry.primPath),
                                         entry.primPath, observer, _renderParam);
  } else if (entry.primType == HdPrimTypeTokens->material) {
    return std::make_shared<HdWolfiMaterial>(_GetPrimSource(observer, entry.primPath),
                                             entry.primPath, observer, _renderParam);
  } else if (entry.primType == HdPrimTypeTokens->camera) {
    return std::make_shared<HdWolfiCamera>(_GetPrimSource(observer, entry.primPath),
                                           entry.primPath, observer, _renderParam);
  } else if (entry.primType == HdPrimTypeTokens->light ||
             entry.primType == HdPrimTypeTokens->sphereLight) {
    return std::make_shared<HdWolfiLight>(_GetPrimSource(observer, entry.primPath),
                                          entry.primPath, entry.primType, observer,
                                          _renderParam);
  }
  return nullptr;
}

class _WolfiPrimTypePriorityFunctor
    : public HdsiPrimTypeNoticeBatchingSceneIndex::PrimTypePriorityFunctor {
  size_t GetPriorityForPrimType(const TfToken& primType) const override {
    if (primType == HdPrimTypeTokens->material) {
      return 0;
    }
    if (primType == HdPrimTypeTokens->light ||
        primType == HdPrimTypeTokens->sphereLight) {
      return 1;
    }
    if (primType == HdPrimTypeTokens->camera) {
      return 2;
    }
    if (primType == HdPrimTypeTokens->mesh) {
      return 3;
    }
    return 4;
  }

  size_t GetNumPriorities() const override { return 5; }
};

/* static */ const HdContainerDataSourceHandle
HdWolfiPrimFactory::GetPrimTypeNoticeBatchingSceneIndexInputArgs() {
  using PriorityFunctorHandle =
      HdsiPrimTypeNoticeBatchingSceneIndex::PrimTypePriorityFunctorHandle;

  static const HdContainerDataSourceHandle result = HdRetainedContainerDataSource::New(
      HdsiPrimTypeNoticeBatchingSceneIndexTokens->primTypePriorityFunctor,
      HdRetainedTypedSampledDataSource<PriorityFunctorHandle>::New(
          std::make_shared<_WolfiPrimTypePriorityFunctor>()));
  return result;
}

PXR_NAMESPACE_CLOSE_SCOPE