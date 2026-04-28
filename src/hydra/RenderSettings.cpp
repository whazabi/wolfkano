#include "RenderSettings.h"

#include <pxr/base/vt/value.h>
#include <pxr/imaging/hd/dataSource.h>
#include <pxr/imaging/hd/renderProductSchema.h>
#include <pxr/imaging/hd/renderVarSchema.h>

#include <utility>

PXR_NAMESPACE_OPEN_SCOPE

namespace {

template <typename T>
T _GetValue(const std::shared_ptr<HdTypedSampledDataSource<T>>& source, const T& fallback) {
  return source ? source->GetTypedValue(0.0f) : fallback;
}

TfTokenVector _ToTokenVector(const HdTokenArrayDataSourceHandle& source) {
  TfTokenVector result;
  const VtArray<TfToken> values = _GetValue(source, VtArray<TfToken>());
  result.reserve(values.size());
  for (const TfToken& value : values) {
    result.push_back(value);
  }
  return result;
}

VtDictionary _ToDictionary(const HdContainerDataSourceHandle& container) {
  VtDictionary result;
  if (!container) {
    return result;
  }

  for (const TfToken& name : container->GetNames()) {
    const HdDataSourceBaseHandle child = container->Get(name);
    if (const HdSampledDataSourceHandle sampled = HdSampledDataSource::Cast(child)) {
      result[name.GetString()] = sampled->GetValue(0.0f);
    } else if (const HdContainerDataSourceHandle nested =
                   HdContainerDataSource::Cast(child)) {
      result[name.GetString()] = VtValue(_ToDictionary(nested));
    }
  }
  return result;
}

}  // namespace

HdWolfiRenderSettings::HdWolfiRenderSettings(
    HdContainerDataSourceHandle source, const SdfPath& primPath,
    const HdsiPrimManagingSceneIndexObserver* observer, HdWolfiSession* renderParam)
    : HdWolfiPrimBase(std::move(source), primPath, renderParam) {
  _Sync(observer);
}

HdWolfiRenderSettings::~HdWolfiRenderSettings() {
  _renderParam->RemoveRenderSettings(_primPath);
}

void HdWolfiRenderSettings::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                                   const HdsiPrimManagingSceneIndexObserver* observer) {
  _Sync(observer);
}

void HdWolfiRenderSettings::_Sync(
    const HdsiPrimManagingSceneIndexObserver* observer) {
  _source = _GetLatestSource(observer);

  HdWolfiRenderSettingsData renderSettingsData;
  const HdRenderSettingsSchema renderSettingsSchema =
      HdRenderSettingsSchema::GetFromParent(_source);

  renderSettingsData.active = _GetValue(renderSettingsSchema.GetActive(), true);
  renderSettingsData.namespacedSettings =
      _ToDictionary(renderSettingsSchema.GetNamespacedSettings().GetContainer());
  renderSettingsData.includedPurposes =
      _ToTokenVector(renderSettingsSchema.GetIncludedPurposes());
  renderSettingsData.materialBindingPurposes =
      _ToTokenVector(renderSettingsSchema.GetMaterialBindingPurposes());

  const HdRenderProductVectorSchema renderProducts =
      renderSettingsSchema.GetRenderProducts();
  for (size_t i = 0; i < renderProducts.GetNumElements(); ++i) {
    const HdRenderProductSchema renderProduct = renderProducts.GetElement(i);
    if (!renderProduct) {
      continue;
    }

    const GfVec2i resolution =
        _GetValue(renderProduct.GetResolution(), renderSettingsData.resolution);
    if (resolution[0] > 0 && resolution[1] > 0) {
      renderSettingsData.resolution = resolution;
    }

    const SdfPath cameraPath =
        _GetValue(renderProduct.GetCameraPrim(), renderSettingsData.cameraPath);
    if (!cameraPath.IsEmpty()) {
      renderSettingsData.cameraPath = cameraPath;
    }

    if (const HdContainerDataSourceHandle productSettings =
            renderProduct.GetNamespacedSettings()) {
      renderSettingsData.namespacedSettings["renderProduct"] =
          VtValue(_ToDictionary(productSettings));
    }

    const HdRenderVarVectorSchema renderVars = renderProduct.GetRenderVars();
    VtDictionary renderVarSettings;
    for (size_t renderVarIndex = 0; renderVarIndex < renderVars.GetNumElements();
         ++renderVarIndex) {
      const HdRenderVarSchema renderVar = renderVars.GetElement(renderVarIndex);
      if (!renderVar) {
        continue;
      }
      const TfToken sourceName = _GetValue(renderVar.GetSourceName(), TfToken());
      const SdfPath path = _GetValue(renderVar.GetPath(), SdfPath());
      const std::string key =
          !sourceName.IsEmpty() ? sourceName.GetString() : path.GetString();
      if (!key.empty()) {
        renderVarSettings[key] = VtValue(_ToDictionary(renderVar.GetNamespacedSettings()));
      }
    }
    if (!renderVarSettings.empty()) {
      renderSettingsData.namespacedSettings["renderVars"] =
          VtValue(std::move(renderVarSettings));
    }
  }

  _renderParam->UpsertRenderSettings(_primPath, std::move(renderSettingsData));
}

PXR_NAMESPACE_CLOSE_SCOPE
