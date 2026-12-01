#include "SkinningSceneIndex.h"

#include <pxr/base/tf/envSetting.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/gf/matrix4f.h>
#include <pxr/imaging/hd/dataSourceTypeDefs.h>
#include <pxr/imaging/hd/extComputationPrimvarsSchema.h>
#include <pxr/imaging/hd/extComputationSchema.h>
#include <pxr/imaging/hd/overlayContainerDataSource.h>
#include <pxr/imaging/hd/primvarSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/tokens.h>

PXR_NAMESPACE_OPEN_SCOPE

TF_DEFINE_PUBLIC_TOKENS(HdWolfiSkinningTokens, HD_WOLFI_SKINNING_TOKENS);

TF_DEFINE_ENV_SETTING(HDWOLFI_GPU_SKINNING, true,
                      "Skin UsdSkel meshes on the GPU in WOLFI instead of evaluating "
                      "their ext computations on the CPU.");

namespace {

HdContainerDataSourceHandle _InputValues(const HdSceneIndexBaseRefPtr& scene,
                                         const SdfPath& path) {
  return HdExtComputationSchema::GetFromParent(scene->GetPrim(path).dataSource)
      .GetInputValues()
      .GetContainer();
}

template <class T>
bool _Holds(const HdContainerDataSourceHandle& container, const TfToken& name) {
  const auto sampled = HdSampledDataSource::Cast(container ? container->Get(name) : nullptr);
  return sampled && sampled->GetValue(0.0f).IsHolding<T>();
}

const HdDataSourceLocator& _PoseLocator() {
  static const HdDataSourceLocator locator(HdWolfiSkinningTokens->wolfiSkinning,
                                           HdWolfiSkinningTokens->pose);
  return locator;
}
const HdDataSourceLocator& _BindLocator() {
  static const HdDataSourceLocator locator(HdWolfiSkinningTokens->wolfiSkinning,
                                           HdWolfiSkinningTokens->bind);
  return locator;
}
const HdDataSourceLocator& _PointsLocator() {
  static const HdDataSourceLocator locator =
      HdPrimvarsSchema::GetDefaultLocator().Append(HdPrimvarsSchemaTokens->points);
  return locator;
}
const HdDataSourceLocator& _NormalsLocator() {
  static const HdDataSourceLocator locator =
      HdPrimvarsSchema::GetDefaultLocator().Append(HdPrimvarsSchemaTokens->normals);
  return locator;
}
const HdDataSourceLocator& _SkinningMethodLocator() {
  static const HdDataSourceLocator locator =
      HdPrimvarsSchema::GetDefaultLocator().Append(HdWolfiSkinningTokens->skinningMethod);
  return locator;
}

}  // namespace

HdWolfiSkinningSceneIndexRefPtr HdWolfiSkinningSceneIndex::New(
    const HdSceneIndexBaseRefPtr& input) {
  return TfCreateRefPtr(new HdWolfiSkinningSceneIndex(input));
}

bool HdWolfiSkinningSceneIndex::IsEnabled() {
  static const bool enabled = TfGetEnvSetting(HDWOLFI_GPU_SKINNING);
  return enabled;
}

HdWolfiSkinningSceneIndex::HdWolfiSkinningSceneIndex(const HdSceneIndexBaseRefPtr& input)
    : HdSingleInputFilteringSceneIndexBase(input) {}

HdContainerDataSourceHandle HdWolfiSkinningSceneIndex::_Claim(
    const SdfPath& primPath, const HdSceneIndexPrim& prim) const {
  if (prim.primType != HdPrimTypeTokens->mesh || !prim.dataSource) return nullptr;
  const HdExtComputationPrimvarSchema points =
      HdExtComputationPrimvarsSchema::GetFromParent(prim.dataSource)
          .GetExtComputationPrimvar(HdPrimvarsSchemaTokens->points);
  const HdPathDataSourceHandle sourceDs = points.GetSourceComputation();
  if (!sourceDs) return nullptr;
  const SdfPath computation = sourceDs->GetTypedValue(0.0f);
  if (computation != primPath.AppendChild(HdWolfiSkinningTokens->pointsComputation))
    return nullptr;

  // Dual-quaternion skinning stays on the CPU ext computation path.
  const HdPrimvarsSchema primvars = HdPrimvarsSchema::GetFromParent(prim.dataSource);
  if (const auto method = primvars.GetPrimvar(HdWolfiSkinningTokens->skinningMethod)
                              .GetPrimvarValue()) {
    const VtValue value = method->GetValue(0.0f);
    if (value.IsHolding<TfToken>() &&
        value.UncheckedGet<TfToken>() == HdWolfiSkinningTokens->dualQuaternion)
      return nullptr;
  }

  const HdSceneIndexBaseRefPtr input = _GetInputSceneIndex();
  const HdContainerDataSourceHandle pose = _InputValues(input, computation);
  const HdContainerDataSourceHandle bind = _InputValues(
      input, primPath.AppendChild(HdWolfiSkinningTokens->pointsAggregatorComputation));
  if (!_Holds<VtMatrix4fArray>(pose, HdWolfiSkinningTokens->skinningXforms) ||
      !_Holds<VtVec3fArray>(bind, HdWolfiSkinningTokens->restPoints) ||
      !_Holds<VtVec2fArray>(bind, HdWolfiSkinningTokens->influences))
    return nullptr;

  const HdDataSourceBaseHandle restPoints =
      HdPrimvarSchema::Builder()
          .SetPrimvarValue(
              HdSampledDataSource::Cast(bind->Get(HdWolfiSkinningTokens->restPoints)))
          .SetInterpolation(
              HdPrimvarSchema::BuildInterpolationDataSource(HdPrimvarSchemaTokens->vertex))
          .SetRole(HdPrimvarSchema::BuildRoleDataSource(HdPrimvarSchemaTokens->point))
          .Build();

  static const HdContainerDataSourceHandle blockedComputations =
      HdRetainedContainerDataSource::New(HdPrimvarsSchemaTokens->points,
                                         HdBlockDataSource::New(),
                                         HdPrimvarsSchemaTokens->normals,
                                         HdBlockDataSource::New());
  return HdOverlayContainerDataSource::New(
      HdRetainedContainerDataSource::New(
          HdPrimvarsSchema::GetSchemaToken(),
          HdRetainedContainerDataSource::New(HdPrimvarsSchemaTokens->points, restPoints),
          HdExtComputationPrimvarsSchema::GetSchemaToken(), blockedComputations,
          HdWolfiSkinningTokens->wolfiSkinning,
          HdRetainedContainerDataSource::New(HdWolfiSkinningTokens->bind, bind,
                                             HdWolfiSkinningTokens->pose, pose)),
      prim.dataSource);
}

bool HdWolfiSkinningSceneIndex::_IsClaimed(const SdfPath& primPath) const {
  return _Claim(primPath, _GetInputSceneIndex()->GetPrim(primPath)) != nullptr;
}

HdSceneIndexPrim HdWolfiSkinningSceneIndex::GetPrim(const SdfPath& primPath) const {
  HdSceneIndexPrim prim = _GetInputSceneIndex()->GetPrim(primPath);
  if (IsEnabled())
    if (auto claimed = _Claim(primPath, prim)) prim.dataSource = std::move(claimed);
  return prim;
}

SdfPathVector HdWolfiSkinningSceneIndex::GetChildPrimPaths(const SdfPath& primPath) const {
  return _GetInputSceneIndex()->GetChildPrimPaths(primPath);
}

void HdWolfiSkinningSceneIndex::_PrimsAdded(
    const HdSceneIndexBase&, const HdSceneIndexObserver::AddedPrimEntries& entries) {
  _SendPrimsAdded(entries);
}

void HdWolfiSkinningSceneIndex::_PrimsRemoved(
    const HdSceneIndexBase&, const HdSceneIndexObserver::RemovedPrimEntries& entries) {
  _SendPrimsRemoved(entries);
}

void HdWolfiSkinningSceneIndex::_PrimsDirtied(
    const HdSceneIndexBase&, const HdSceneIndexObserver::DirtiedPrimEntries& entries) {
  if (!IsEnabled()) {
    _SendPrimsDirtied(entries);
    return;
  }
  // UsdSkel dirties the computation prims and the mesh's primvars:points for
  // every pose change. Claimed meshes receive wolfiSkinning/pose instead, so
  // WOLFI keeps its geometry and only refreshes joint matrices.
  HdSceneIndexObserver::DirtiedPrimEntries out;
  out.reserve(entries.size());
  std::map<SdfPath, bool> claimed;
  auto isClaimed = [&](const SdfPath& path) {
    auto [it, inserted] = claimed.try_emplace(path, false);
    if (inserted) it->second = _IsClaimed(path);
    return it->second;
  };
  static const HdDataSourceLocatorSet computedPrimvars{
      _PointsLocator(), _NormalsLocator(), HdExtComputationPrimvarsSchema::GetDefaultLocator()};
  for (const auto& entry : entries) {
    out.push_back(entry);
    const TfToken& name = entry.primPath.GetNameToken();
    if (name == HdWolfiSkinningTokens->pointsComputation ||
        name == HdWolfiSkinningTokens->pointsAggregatorComputation) {
      const SdfPath mesh = entry.primPath.GetParentPath();
      if (!isClaimed(mesh)) continue;
      if (name == HdWolfiSkinningTokens->pointsComputation)
        out.push_back({mesh, HdDataSourceLocatorSet{_PoseLocator()}});
      else
        out.push_back({mesh, HdDataSourceLocatorSet{_BindLocator(), _PointsLocator()}});
      continue;
    }
    const HdDataSourceLocatorSet& locators = entry.dirtyLocators;
    if (locators.Intersects(_SkinningMethodLocator())) {
      // Claiming may change: refresh everything the claim overrides.
      out.back().dirtyLocators.insert(HdPrimvarsSchema::GetDefaultLocator());
      out.back().dirtyLocators.insert(HdExtComputationPrimvarsSchema::GetDefaultLocator());
      out.back().dirtyLocators.insert(
          HdDataSourceLocator(HdWolfiSkinningTokens->wolfiSkinning));
      continue;
    }
    if (!locators.Intersects(computedPrimvars) || !isClaimed(entry.primPath)) continue;
    // Drop the skinned-points notices; the computation entries cover them.
    HdDataSourceLocatorSet kept;
    for (const auto& locator : locators) {
      const bool computed = locator.HasPrefix(_PointsLocator()) ||
                            locator.HasPrefix(_NormalsLocator()) ||
                            locator.HasPrefix(HdExtComputationPrimvarsSchema::GetDefaultLocator());
      if (!computed) kept.insert(locator);
    }
    if (kept.IsEmpty())
      out.pop_back();
    else
      out.back().dirtyLocators = std::move(kept);
  }
  _SendPrimsDirtied(out);
}

PXR_NAMESPACE_CLOSE_SCOPE
