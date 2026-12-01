// UsdSkel meshes through UsdImaging, HdWolfiSkinningSceneIndex and the WOLFI
// session. The posed points WOLFI would draw (engine/Skinning.h, the CPU
// reference of shaders/skinning.slang) must match UsdSkel's own CPU ext
// computation, and animation must only update poses.
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/array.h>
#include <pxr/imaging/hd/extComputationPrimvarsSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/sceneIndexObserver.h>
#include <pxr/imaging/hdsi/extComputationPrimvarPruningSceneIndex.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usdImaging/usdImaging/sceneIndices.h>
#include <pxr/usdImaging/usdImaging/stageSceneIndex.h>

#include <cmath>
#include <iostream>
#include <string>

#include "engine/Skinning.h"
#include "hydra/SceneIndex.h"
#include "hydra/SkinningSceneIndex.h"

PXR_NAMESPACE_USING_DIRECTIVE

namespace {
int failures = 0;
void Check(bool condition, const std::string& what) {
  if (!condition) {
    std::cerr << "FAIL: " << what << "\n";
    ++failures;
  }
}

class Recorder final : public HdSceneIndexObserver {
 public:
  void PrimsAdded(const HdSceneIndexBase&, const AddedPrimEntries&) override {}
  void PrimsRemoved(const HdSceneIndexBase&, const RemovedPrimEntries&) override {}
  void PrimsDirtied(const HdSceneIndexBase&, const DirtiedPrimEntries& entries) override {
    dirtied.insert(dirtied.end(), entries.begin(), entries.end());
  }
  void PrimsRenamed(const HdSceneIndexBase&, const RenamedPrimEntries&) override {}
  DirtiedPrimEntries dirtied;
};

VtVec3fArray Points(const HdSceneIndexBaseRefPtr& scene, const SdfPath& path) {
  const auto value = HdPrimvarsSchema::GetFromParent(scene->GetPrim(path).dataSource)
                         .GetPrimvar(HdPrimvarsSchemaTokens->points)
                         .GetPrimvarValue();
  const VtValue v = value ? value->GetValue(0.0f) : VtValue();
  return v.IsHolding<VtVec3fArray>() ? v.UncheckedGet<VtVec3fArray>() : VtVec3fArray();
}

// Posed object-space points of a WOLFI mesh, as the GPU pass computes them.
std::vector<glm::vec3> Posed(const HdWolfiMeshData& mesh) {
  whzengine::RenderSkin skin;
  skin.influences = mesh.skin->influences;
  skin.influencesPerPoint = mesh.skin->influencesPerPoint;
  skin.constantInfluences = mesh.skin->constantInfluences;
  skin.blendShapeOffsets = mesh.skin->blendShapeOffsets;
  skin.blendShapeOffsetRanges = mesh.skin->blendShapeOffsetRanges;
  whzengine::RenderPose pose;
  pose.joints = mesh.pose->joints;
  pose.blendShapeWeights = mesh.pose->blendShapeWeights;
  return whzengine::SkinPoints(mesh.geometry->points, skin, pose);
}

float MaxError(const std::vector<glm::vec3>& a, const VtVec3fArray& b) {
  if (a.size() != b.size()) return INFINITY;
  float error = 0;
  for (size_t i = 0; i < a.size(); ++i)
    error = std::max(error, glm::length(a[i] - glm::vec3(b[i][0], b[i][1], b[i][2])));
  return error;
}
}  // namespace

// Every GPU-skinned mesh of a production scene against UsdSkel at a few frames.
int CompareScene(const std::string& file) {
  auto stage = UsdStage::Open(file);
  if (!stage) return 1;
  UsdImagingCreateSceneIndicesInfo info;
  const UsdImagingSceneIndices indices = UsdImagingCreateSceneIndices(info);
  const auto reference = HdSiExtComputationPrimvarPruningSceneIndex::New(indices.finalSceneIndex);
  HdWolfiSession session;
  HdWolfiSceneIndex wolfi(indices.finalSceneIndex, &session);
  indices.stageSceneIndex->SetStage(stage);
  const double start = stage->GetStartTimeCode(), end = stage->GetEndTimeCode();
  for (const double time : {start, (start + end) / 2, end}) {
    indices.stageSceneIndex->SetTime(time);
    wolfi.Update();
    session.RunQueuedSyncs();
    const auto snapshot = session.GetSceneSnapshot();
    size_t skinned = 0, points = 0;
    float worst = 0;
    for (const auto& [path, mesh] : snapshot.meshes) {
      if (!mesh.skin || !mesh.pose) {
        if (time == start) std::cout << "not GPU-skinned: " << path << "\n";
        continue;
      }
      ++skinned;
      points += mesh.geometry->points.size();
      const float error = MaxError(Posed(mesh), Points(reference, path));
      worst = std::max(worst, error);
      Check(error < 1e-3f, path.GetString() + " differs from UsdSkel: " + std::to_string(error));
    }
    std::cout << "time " << time << ": " << skinned << " of " << snapshot.meshes.size()
              << " meshes GPU-skinned, " << points << " points, max error " << worst << "\n";
    Check(skinned > 0, "no GPU-skinned meshes");
  }
  if (failures) return 1;
  std::cout << "PASS: scene matches UsdSkel\n";
  return 0;
}

int main(int argc, char** argv) {
  if (argc > 1) return CompareScene(argv[1]);
  const SdfPath mesh("/Root/Mesh"), dqs("/Root/DqsMesh");
  auto stage = UsdStage::Open(HD_WOLFI_TEST_SKINNED_SCENE);
  if (!stage) return 1;
  UsdImagingCreateSceneIndicesInfo info;
  const UsdImagingSceneIndices indices = UsdImagingCreateSceneIndices(info);
  const HdSceneIndexBaseRefPtr skel = indices.finalSceneIndex;
  // UsdSkel's CPU result is the reference.
  const HdSceneIndexBaseRefPtr reference = HdSiExtComputationPrimvarPruningSceneIndex::New(skel);
  const auto skinning = HdWolfiSkinningSceneIndex::New(skel);
  Recorder recorder;
  skinning->AddObserver(HdSceneIndexObserverPtr(&recorder));

  HdWolfiSession session;
  HdWolfiSceneIndex wolfi(skel, &session);
  auto sync = [&] {
    wolfi.Update();
    session.RunQueuedSyncs();
    return session.GetSceneSnapshot();
  };
  indices.stageSceneIndex->SetStage(stage);
  indices.stageSceneIndex->SetTime(1);

  // The claimed mesh exposes rest points and skinning inputs, not ext computations.
  const auto claimed = skinning->GetPrim(mesh).dataSource;
  Check(HdExtComputationPrimvarsSchema::GetFromParent(claimed)
            .GetExtComputationPrimvar(HdPrimvarsSchemaTokens->points)
            .GetSourceComputation() == nullptr,
        "claimed mesh still has a points ext computation");
  Check(claimed && claimed->Get(HdWolfiSkinningTokens->wolfiSkinning) != nullptr,
        "claimed mesh lacks wolfiSkinning");
  Check(Points(skinning, mesh).size() == 4, "claimed mesh lacks rest points");
  Check(HdExtComputationPrimvarsSchema::GetFromParent(skinning->GetPrim(dqs).dataSource)
            .GetExtComputationPrimvar(HdPrimvarsSchemaTokens->points)
            .GetSourceComputation() != nullptr,
        "dual-quaternion mesh must keep its ext computation");

  for (const double time : {1.0, 2.0}) {
    if (time != 1.0) indices.stageSceneIndex->SetTime(time);
    const auto snapshot = sync();
    const std::string at = " at time " + std::to_string(time);
    const auto& skinned = snapshot.meshes.at(mesh);
    Check(skinned.skin && skinned.pose, "skinned mesh lacks skin data" + at);
    if (skinned.skin && skinned.pose) {
      const float error = MaxError(Posed(skinned), Points(reference, mesh));
      std::cout << "GPU-skinned mesh max error vs UsdSkel" << at << ": " << error << "\n";
      Check(error < 1e-4f, "skinned points differ from UsdSkel" + at);
    }
    const auto& fallback = snapshot.meshes.at(dqs);
    Check(!fallback.skin, "dual-quaternion mesh must not be GPU skinned" + at);
    const VtVec3fArray expected = Points(reference, dqs);
    Check(fallback.geometry && MaxError(fallback.geometry->points, expected) < 1e-5f,
          "dual-quaternion CPU fallback points differ" + at);
  }

  // Animation: pose updates only. Geometry and revision of the skinned mesh stay.
  const auto before = sync();
  recorder.dirtied.clear();
  indices.stageSceneIndex->SetTime(1);
  const auto after = sync();
  const auto& a = before.meshes.at(mesh);
  const auto& b = after.meshes.at(mesh);
  Check(after.poseVersion > before.poseVersion, "time change did not update the pose");
  Check(a.geometry == b.geometry && a.revision == b.revision && a.skin == b.skin,
        "time change rebuilt the skinned mesh");
  Check(MaxError(Posed(b), Points(reference, mesh)) < 1e-4f, "pose after rewind differs");
  bool sawPose = false, sawPoints = false;
  const HdDataSourceLocator pose(HdWolfiSkinningTokens->wolfiSkinning,
                                 HdWolfiSkinningTokens->pose);
  for (const auto& entry : recorder.dirtied) {
    if (entry.primPath != mesh) continue;
    sawPose = sawPose || entry.dirtyLocators.Intersects(pose);
    sawPoints = sawPoints ||
                entry.dirtyLocators.Intersects(HdPrimvarsSchema::GetPointsLocator());
  }
  Check(sawPose, "time change did not dirty wolfiSkinning/pose");
  Check(!sawPoints, "time change still dirties primvars/points of the skinned mesh");

  if (failures) return 1;
  std::cout << "PASS: GPU skinning scene index and session\n";
  return 0;
}
