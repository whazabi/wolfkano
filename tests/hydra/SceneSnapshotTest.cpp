#include <atomic>
#include <iostream>
#include <thread>
#include <type_traits>

#include "hydra/Session.h"

PXR_NAMESPACE_USING_DIRECTIVE
int main() {
  static_assert(
      std::is_const_v<typename decltype(HdWolfiMeshData::geometry)::element_type>);
  HdWolfiSession session;
  auto geometry = std::make_shared<HdWolfiMeshGeometry>();
  geometry->points = {{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}};
  geometry->indices = {0, 1, 2};
  HdWolfiMeshData mesh;
  mesh.geometry = geometry;
  const SdfPath path("/prototype");
  const auto originalOwner = session.UpsertMesh(path, mesh);
  const auto original = session.GetSceneSnapshot();
  std::atomic<bool> failed = false;
  std::thread writer([&] {
    for (int i = 0; i < 200; ++i) {
      HdWolfiCameraData camera;
      camera.transform[3].x = float(i);
      session.UpsertCamera(SdfPath("/camera"), camera);
    }
  });
  for (int i = 0; i < 200; ++i) {
    const auto snapshot = session.GetSceneSnapshot();
    if (snapshot.meshes.at(path).geometry != original.meshes.at(path).geometry)
      failed = true;
  }
  writer.join();
  HdWolfiRenderSettingsData settings;
  settings.resolution = GfVec2i(640, 480);
  session.UpsertRenderSettings(SdfPath("/settings"), settings);
  if (session.GetSceneSnapshot().meshes.at(path).geometry !=
      original.meshes.at(path).geometry)
    return 1;
  mesh = original.meshes.at(path);
  mesh.transform[3].x = 2;
  session.UpsertMesh(path, mesh);
  session.RemoveMesh(path, originalOwner);  // Destruction of a replaced RAII prim.
  const auto moved = session.GetSceneSnapshot();
  if (failed || moved.meshes.at(path).geometry != original.meshes.at(path).geometry ||
      original.meshes.at(path).transform[3].x != 0) {
    std::cerr << "Snapshot sharing/state isolation failed\n";
    return 1;
  }
  HdWolfiInstancerData instances;
  instances.prototypes = {path};
  instances.instanceIndices = {{0, 1}};
  instances.instanceTransforms = {glm::mat4(1), glm::mat4(1)};
  instances.instanceTransforms[1][3].x = 3;
  session.UpsertInstancer(SdfPath("/instances"), instances);
  const auto instanced = session.GetSceneSnapshot();
  if (instanced.meshes.size() != 3) return 1;
  for (const auto& [id, data] : instanced.meshes)
    if (data.geometry != mesh.geometry) return 1;
  instances.mask = {true, false};
  session.UpsertInstancer(SdfPath("/instances"), instances);
  if (session.GetSceneSnapshot().meshes.size() != 2) return 1;
  auto replacement = std::make_shared<HdWolfiMeshGeometry>(*geometry);
  replacement->points[0].z = 1;
  mesh.geometry = replacement;
  session.UpsertMesh(path, mesh);
  const auto edited = session.GetSceneSnapshot();
  if (original.meshes.at(path).geometry->points[0].z != 0 ||
      edited.meshes.at(path).geometry->points[0].z != 1)
    return 1;
  for (const auto& [id, data] : edited.meshes)
    if (data.geometry != replacement) return 1;
  session.RemoveInstancer(SdfPath("/instances"));
  session.RemoveMesh(path);
  if (!session.GetSceneSnapshot().meshes.empty() || original.meshes.empty()) return 1;
  std::cout
      << "PASS: immutable geometry sharing, concurrent snapshots, edits and instances\n";
}
