#include "Instancer.h"

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiInstancer::HdWolfiInstancer(HdSceneDelegate* delegate, const SdfPath& instancerId)
    : HdInstancer(delegate, instancerId) {}

void HdWolfiInstancer::Sync(HdSceneDelegate* sceneDelegate, HdRenderParam* renderParam,
                            HdDirtyBits* dirtyBits) {
  _UpdateInstancer(sceneDelegate, dirtyBits);

  if (HdChangeTracker::IsAnyPrimvarDirty(*dirtyBits, GetId())) {
    _SyncPrimvars();
  }
}

void HdWolfiInstancer::_SyncPrimvars() {
  HdSceneDelegate* delegate = GetDelegate();

#if HD_API_VERSION < 56  // USD_VERSION < 23.05
  TfToken instanceTranslationsToken = HdInstancerTokens->translate;
  TfToken instanceRotationsToken = HdInstancerTokens->rotate;
  TfToken instanceScalesToken = HdInstancerTokens->scale;
  TfToken instanceTransformsToken = HdInstancerTokens->instanceTransform;
#else
    TfToken instanceTranslationsToken = HdInstancerTokens->instanceTranslations;
    TfToken instanceRotationsToken = HdInstancerTokens->instanceRotations;
    TfToken instanceScalesToken = HdInstancerTokens->instanceScales;
    TfToken instanceTransformsToken = HdInstancerTokens->instanceTransforms;
#if HD_API_VERSION < 67  // USD_VERSION < 24.05
    if (TfGetEnvSetting(HD_USE_DEPRECATED_INSTANCER_PRIMVAR_NAMES)) {
        instanceTranslationsToken = HdInstancerTokens->translate;
        instanceRotationsToken = HdInstancerTokens->rotate;
        instanceScalesToken = HdInstancerTokens->scale;
        instanceTransformsToken = HdInstancerTokens->instanceTransform;
    }
#endif  

if (HdChangeTracker::IsAnyPrimvarDirty(*dirtyBits, id)) {
        // Get list of USD primvar names for each interp mode and cache each one
        // Solaris allows constant primvars so we need to be able to access them.
        for (HdInterpolation i = HdInterpolationConstant;
            i != HdInterpolationCount; i = HdInterpolation(i+1)) {
            for (const HdPrimvarDescriptor& primvar :
                delegate->GetPrimvarDescriptors(id, i)) {
                // Skip primvars that have special handling elsewhere.
                // The transform primvars are all handled in
                // _SyncTransforms.
                if (primvar.name == instanceTransformsToken ||
                    primvar.name == instanceRotationsToken ||
                    primvar.name == instanceScalesToken ||
                    primvar.name == instanceTranslationsToken) {
                    continue;
                }
                if (HdChangeTracker::IsPrimvarDirty(*dirtyBits, id, primvar.name)) {
                    VtValue value = delegate->Get(id, primvar.name);
                    if (!value.IsEmpty()) {
                        _PrimvarValue& entry = _primvarMap[primvar.name];
                        entry.desc = primvar;
                        std::swap(entry.value, value);
                    }
                }
            }
        }
    }
}
  


PXR_NAMESPACE_CLOSE_SCOPE