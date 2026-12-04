#include "SurfacePrims.h"

#include "MaterialNetwork.h"

#include <pxr/base/tf/diagnostic.h>
#include <pxr/imaging/hd/geomSubsetSchema.h>
#include <pxr/imaging/hd/materialBindingSchema.h>
#include <pxr/imaging/hd/materialBindingsSchema.h>
#include <pxr/imaging/hd/materialConnectionSchema.h>
#include <pxr/imaging/hd/materialNetworkSchema.h>
#include <pxr/imaging/hd/materialNodeParameterSchema.h>
#include <pxr/imaging/hd/materialNodeSchema.h>
#include <pxr/imaging/hd/materialSchema.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/visibilitySchema.h>
#include <pxr/imaging/hd/xformSchema.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/usdLux/blackbody.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
PXR_NAMESPACE_OPEN_SCOPE
namespace {
HdContainerDataSourceHandle Child(const HdContainerDataSourceHandle& c, const char* key) {
  return c ? HdContainerDataSource::Cast(c->Get(TfToken(key))) : nullptr;
}
template <class T>
T Value(const HdSampledDataSourceHandle& s, T fallback) {
  if (s) {
    const VtValue v = s->GetValue(0);
    if (v.IsHolding<T>()) return v.UncheckedGet<T>();
  }
  return fallback;
}
VtValue Param(const HdContainerDataSourceHandle& node, const char* key) {
  const auto p = Child(Child(node, "parameters"), key);
  const auto v = p ? HdSampledDataSource::Cast(p->Get(TfToken("value"))) : nullptr;
  return v ? v->GetValue(0) : VtValue();
}
template <class T>
T P(const HdContainerDataSourceHandle& n, const char* key, T fallback) {
  const VtValue v = Param(n, key);
  return v.IsHolding<T>() ? v.UncheckedGet<T>() : fallback;
}
HdContainerDataSourceHandle Node(const HdContainerDataSourceHandle& nodes,
                                 const HdMaterialConnectionSchema& c) {
  const TfToken name = Value(c.GetUpstreamNodePath(), TfToken());
  return nodes ? HdContainerDataSource::Cast(nodes->Get(name)) : nullptr;
}
TfToken Id(const HdContainerDataSourceHandle& n) {
  return Value(HdMaterialNodeSchema(n).GetNodeIdentifier(), TfToken());
}
HdContainerDataSourceHandle Terminal(const HdMaterialNetworkSchema& net,
                                     const char* name) {
  return Node(net.GetNodes().GetContainer(),
              HdMaterialConnectionSchema(Child(net.GetTerminals().GetContainer(), name)));
}
glm::vec3 Vec(const GfVec3f& v) { return {v[0], v[1], v[2]}; }
glm::vec4 Vec(const GfVec4f& v) { return {v[0], v[1], v[2], v[3]}; }
// Intensity scale of an unnormalized light approximated as a point source, as in
// Storm: the emitter's largest facing area, or a distant light's solid angle.
// Unauthored inputs are absent from the network, so fallbacks are UsdLux's.
float EmitterSize(const TfToken& type, const HdContainerDataSourceHandle& node) {
  if (type == HdPrimTypeTokens->sphereLight || type == HdPrimTypeTokens->diskLight) {
    const float radius = P(node, "radius", .5f);
    return float(M_PI) * radius * radius;
  }
  if (type == HdPrimTypeTokens->rectLight)
    return P(node, "width", 1.f) * P(node, "height", 1.f);
  if (type == HdPrimTypeTokens->distantLight) {
    const double angle = P(node, "angle", .53f) * M_PI / 180.0;
    return float(2.0 * M_PI * (1.0 - std::cos(angle / 2.0)));
  }
  return 1.f;
}
}  // namespace
HdWolfiMaterial::HdWolfiMaterial(HdContainerDataSourceHandle s, const SdfPath& p,
                                 const HdsiPrimManagingSceneIndexObserver* o,
                                 HdWolfiSession* session)
    : HdWolfiPrimBase(s, p, session) {
  _Sync(o);
}
HdWolfiMaterial::~HdWolfiMaterial() {
  _session->RemoveMaterial(_primPath, _registration);
}
void HdWolfiMaterial::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                             const HdsiPrimManagingSceneIndexObserver* o) {
  _Sync(o);
}
void HdWolfiMaterial::_Sync(const HdsiPrimManagingSceneIndexObserver* o) {
  _source = _GetLatestSource(o);
  HdWolfiMaterialData data = HdWolfiConvertMaterial(_primPath, _source);
  if (!data.supported)
    TF_WARN("HdWolfi material %s has no surface shader; using displayColor",
            _primPath.GetText());
  _registration = _session->UpsertMaterial(_primPath, std::move(data));
}
HdWolfiGeomSubset::HdWolfiGeomSubset(HdContainerDataSourceHandle s, const SdfPath& p,
                                     const HdsiPrimManagingSceneIndexObserver* o,
                                     HdWolfiSession* session)
    : HdWolfiPrimBase(s, p, session) {
  _Sync(o);
}
HdWolfiGeomSubset::~HdWolfiGeomSubset() {
  _session->RemoveSubset(_primPath, _registration);
}
void HdWolfiGeomSubset::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                               const HdsiPrimManagingSceneIndexObserver* o) {
  _Sync(o);
}
void HdWolfiGeomSubset::_Sync(const HdsiPrimManagingSceneIndexObserver* o) {
  _source = _GetLatestSource(o);
  const auto schema = HdGeomSubsetSchema::GetFromParent(_source);
  HdWolfiSubsetData data;
  if (Value(schema.GetType(), TfToken()) == HdGeomSubsetSchemaTokens->typeFaceSet) {
    const auto faces = Value(schema.GetIndices(), VtIntArray());
    data.faces = std::make_shared<const std::vector<int>>(faces.begin(), faces.end());
    data.materialPath = Value(
        HdMaterialBindingsSchema::GetFromParent(_source).GetMaterialBinding().GetPath(),
        SdfPath());
  }
  _registration = _session->UpsertSubset(_primPath, std::move(data));
}
HdWolfiLight::HdWolfiLight(HdContainerDataSourceHandle s, const SdfPath& p,
                           const TfToken& type,
                           const HdsiPrimManagingSceneIndexObserver* o,
                           HdWolfiSession* session)
    : HdWolfiPrimBase(s, p, session), _type(type) {
  _Sync(o);
}
HdWolfiLight::~HdWolfiLight() { _session->RemoveLight(_primPath, _registration); }
void HdWolfiLight::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                          const HdsiPrimManagingSceneIndexObserver* o) {
  _Sync(o);
}
void HdWolfiLight::_Sync(const HdsiPrimManagingSceneIndexObserver* o) {
  _source = _GetLatestSource(o);
  HdWolfiLightData data;
  data.type = _type;
  const auto matrix =
      Value(HdXformSchema::GetFromParent(_source).GetMatrix(), GfMatrix4d(1));
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) data.transform[r][c] = float(matrix[r][c]);
  data.visible = Value(HdVisibilitySchema::GetFromParent(_source).GetVisibility(), true);
  const auto net = HdMaterialSchema::GetFromParent(_source).GetMaterialNetwork();
  const auto node = Terminal(net, "light");
  data.color = Vec(P(node, "color", GfVec3f(1)));
  // UsdLuxDistantLight overrides the intensity fallback to approximate the sun.
  data.intensity =
      P(node, "intensity", _type == HdPrimTypeTokens->distantLight ? 50000.f : 1.f);
  data.exposure = P(node, "exposure", 0.f);
  if (!P(node, "normalize", false)) {
    data.intensity *= EmitterSize(_type, node);
  } else if (_type == HdPrimTypeTokens->sphereLight) {
    // Normalization divides by the full surface area (4 pi r^2), but a sphere
    // faces any point with only its pi r^2 disc, so it reaches a quarter of
    // the intensity. Disk, rect and distant lights face it with all of it.
    data.intensity *= .25f;
  }
  data.coneAngle = P(node, "shaping:cone:angle", 180.f);
  // Rect and disk lights emit only from their front (-Z) face.
  if (_type == HdPrimTypeTokens->rectLight || _type == HdPrimTypeTokens->diskLight)
    data.coneAngle = std::min(data.coneAngle, 90.f);
  data.coneSoftness = P(node, "shaping:cone:softness", 0.f);
  // Soft shadow size, with UsdLux's fallbacks.
  if (_type == HdPrimTypeTokens->sphereLight || _type == HdPrimTypeTokens->diskLight)
    data.size = P(node, "radius", .5f);
  else if (_type == HdPrimTypeTokens->rectLight)
    data.size = .5f * std::hypot(P(node, "width", 1.f), P(node, "height", 1.f));
  else if (_type == HdPrimTypeTokens->cylinderLight)
    data.size = std::max(P(node, "radius", .5f), .5f * P(node, "length", 1.f));
  else if (_type == HdPrimTypeTokens->distantLight)
    data.size = P(node, "angle", .53f);
  if (_type == HdPrimTypeTokens->domeLight) {
    const auto asset = P(node, "texture:file", SdfAssetPath());
    data.textureFile =
        asset.GetResolvedPath().empty() ? asset.GetAssetPath() : asset.GetResolvedPath();
    const auto format = P(node, "texture:format", TfToken("automatic"));
    if (!data.textureFile.empty() && format != TfToken("automatic") &&
        format != TfToken("latlong")) {
      TF_WARN("HdWolfi dome light %s: texture:format '%s' is unsupported; using a "
              "uniform dome",
              _primPath.GetText(), format.GetText());
      data.textureFile.clear();
    }
  }
  if (P(node, "enableColorTemperature", false))
    data.color *=
        Vec(UsdLuxBlackbodyTemperatureAsRgb(P(node, "colorTemperature", 6500.f)));
  if (std::getenv("HD_WOLFI_DUMP_SHADERS"))
    TF_WARN("HdWolfi light %s intensity=%g exposure=%g", _primPath.GetText(),
            data.intensity, data.exposure);
  _registration = _session->UpsertLight(_primPath, std::move(data));
}
PXR_NAMESPACE_CLOSE_SCOPE
