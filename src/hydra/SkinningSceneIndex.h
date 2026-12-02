#pragma once

#include <pxr/base/tf/staticTokens.h>
#include <pxr/imaging/hd/filteringSceneIndex.h>

PXR_NAMESPACE_OPEN_SCOPE

// Mesh container written by HdWolfiSkinningSceneIndex for skinned meshes:
//   wolfiSkinning/bind: static inputs (restPoints, geomBindXform, influences,
//                       numInfluencesPerComponent, hasConstantInfluences,
//                       blendShapeOffsets, blendShapeOffsetRanges)
//   wolfiSkinning/pose: per-frame inputs (skinningXforms, blendShapeWeights,
//                       skelLocalToWorld, primWorldToLocal)
// The names match UsdSkelImaging's ext computation inputs.
#define HD_WOLFI_SKINNING_TOKENS                                         \
  (wolfiSkinning)(bind)(pose)(restPoints)(geomBindXform)(influences)     \
      (numInfluencesPerComponent)(hasConstantInfluences)(blendShapeOffsets) \
      (blendShapeOffsetRanges)(skinningXforms)(blendShapeWeights)(skelLocalToWorld) \
      (primWorldToLocal)(dualQuaternion)                                 \
      ((skinningMethod, "skel:skinningMethod"))                          \
      ((pointsComputation, "skinningPointsComputation"))                 \
      ((pointsAggregatorComputation, "skinningPointsInputAggregatorComputation"))

TF_DECLARE_PUBLIC_TOKENS(HdWolfiSkinningTokens, HD_WOLFI_SKINNING_TOKENS);

TF_DECLARE_REF_PTRS(HdWolfiSkinningSceneIndex);

// Takes over UsdSkel's linear-blend skinning ext computations so WOLFI can skin
// on the GPU. For each claimed mesh it restores primvars:points to the rest
// points, removes the points ext computation primvar and adds wolfiSkinning.
// Meshes it does not claim (dual-quaternion skinning, other computations) keep
// their ext computations for the CPU fallback downstream.
class HdWolfiSkinningSceneIndex final : public HdSingleInputFilteringSceneIndexBase {
 public:
  static HdWolfiSkinningSceneIndexRefPtr New(const HdSceneIndexBaseRefPtr& input);
  // HDWOLFI_GPU_SKINNING (default true).
  static bool IsEnabled();

  HdSceneIndexPrim GetPrim(const SdfPath& primPath) const override;
  SdfPathVector GetChildPrimPaths(const SdfPath& primPath) const override;

 protected:
  explicit HdWolfiSkinningSceneIndex(const HdSceneIndexBaseRefPtr& input);
  void _PrimsAdded(const HdSceneIndexBase& sender,
                   const HdSceneIndexObserver::AddedPrimEntries& entries) override;
  void _PrimsRemoved(const HdSceneIndexBase& sender,
                     const HdSceneIndexObserver::RemovedPrimEntries& entries) override;
  void _PrimsDirtied(const HdSceneIndexBase& sender,
                     const HdSceneIndexObserver::DirtiedPrimEntries& entries) override;

 private:
  // The claimed data source for a mesh, or null when the mesh is not claimed.
  HdContainerDataSourceHandle _Claim(const SdfPath& primPath,
                                     const HdSceneIndexPrim& prim) const;
  bool _IsClaimed(const SdfPath& primPath) const;
};

PXR_NAMESPACE_CLOSE_SCOPE
