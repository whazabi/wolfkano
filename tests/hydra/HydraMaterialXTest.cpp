// M5 of materialx-implementation-plan.md: Hydra materials reach the engine as
// MaterialX documents (hdMtlx) and draw with generated shaders.
// resources/mtlx/hydra/materials.usda through UsdImaging's scene indices:
// - Preview: UsdPreviewSurface, emission from a blue texture through a
//   primvar reader (renamed to the ND_Usd* node definitions);
// - Unlit: inline MaterialX surface_unlit, red;
// - Green: inline MaterialX standard_surface, lit;
// - Yellow: surface_unlit from a referenced .mtlx file (usdMtlx).
// The render stays unconverged until every shader has compiled.
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/rect2i.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/legacyTaskSchema.h>
#include <pxr/imaging/hd/mergingSceneIndex.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderBufferSchema.h>
#include <pxr/imaging/hd/rendererCreateArgsSchema.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/xformSchema.h>
#include <pxr/imaging/hdx/renderSetupTask.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usdImaging/usdImaging/sceneIndices.h>
#include <pxr/usdImaging/usdImaging/stageSceneIndex.h>

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

#include "hydra/Renderer.h"

PXR_NAMESPACE_USING_DIRECTIVE

namespace {
constexpr int kSize = 96;
const SdfPath kCameraPath("/hydraTest/camera");
const SdfPath kTaskPath("/hydraTest/render");
const SdfPath kAovScope("/hydraTest/aov");
int failures = 0;
void Fail(const std::string& message) {
  std::cerr << "FAIL: " << message << "\n";
  ++failures;
}

// Looks down -Z from z = 3.5; z = 0 spans x, y in [-1.4, 1.4].
HdContainerDataSourceHandle Camera() {
  GfMatrix4d transform(1.0);
  transform.SetTranslate(GfVec3d(0, 0, 3.5));
  return HdRetainedContainerDataSource::New(
      HdXformSchemaTokens->xform,
      HdXformSchema::Builder()
          .SetMatrix(HdRetainedTypedSampledDataSource<GfMatrix4d>::New(transform))
          .Build(),
      HdCameraSchemaTokens->camera,
      HdCameraSchema::Builder()
          .SetProjection(
              HdCameraSchema::BuildProjectionDataSource(HdCameraSchemaTokens->perspective))
          .SetHorizontalAperture(HdRetainedTypedSampledDataSource<float>::New(2.0f))
          .SetVerticalAperture(HdRetainedTypedSampledDataSource<float>::New(2.0f))
          .SetFocalLength(HdRetainedTypedSampledDataSource<float>::New(2.5f))
          .SetClippingRange(HdRetainedTypedSampledDataSource<GfVec2f>::New({0.1f, 20.0f}))
          .Build());
}
HdContainerDataSourceHandle Buffer(HdFormat format) {
  return HdRetainedContainerDataSource::New(
      HdRenderBufferSchemaTokens->renderBuffer,
      HdRenderBufferSchema::Builder()
          .SetDimensions(HdRetainedTypedSampledDataSource<GfVec3i>::New({kSize, kSize, 1}))
          .SetFormat(HdRetainedTypedSampledDataSource<HdFormat>::New(format))
          .SetMultiSampled(HdRetainedTypedSampledDataSource<bool>::New(false))
          .Build());
}
HdContainerDataSourceHandle Task() {
  HdxRenderTaskParams params;
  params.camera = kCameraPath;
  params.framing = CameraUtilFraming(GfRect2i(GfVec2i(0), GfVec2i(kSize - 1, kSize - 1)));
  for (const TfToken& name : {HdAovTokens->color, HdAovTokens->depth}) {
    HdRenderPassAovBinding binding;
    binding.aovName = name;
    binding.renderBufferId = kAovScope.AppendChild(name);
    params.aovBindings.push_back(binding);
  }
  const HdRprimCollection collection(HdTokens->geometry, HdReprSelector(HdReprTokens->hull));
  return HdRetainedContainerDataSource::New(
      HdLegacyTaskSchemaTokens->task,
      HdLegacyTaskSchema::Builder()
          .SetParameters(HdRetainedTypedSampledDataSource<HdxRenderTaskParams>::New(params))
          .SetCollection(HdRetainedTypedSampledDataSource<HdRprimCollection>::New(collection))
          .Build());
}
int64_t Stat(const VtDictionary& stats, const char* name) {
  const auto it = stats.find(name);
  return it == stats.end() || !it->second.IsHolding<int64_t>() ? -1
                                                               : it->second.UncheckedGet<int64_t>();
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: HdWolfiMaterialXTest materials.usda\n";
    return 2;
  }
  HgiUniquePtr hgi = Hgi::CreateNamedHgi(HgiTokens->Vulkan);
  if (!hgi || !hgi->IsBackendSupported()) {
    std::cout << "SKIP: Vulkan Hgi is unavailable\n";
    return 77;
  }
  const auto stage = UsdStage::Open(argv[1]);
  if (!stage) {
    std::cerr << "FAIL: cannot open " << argv[1] << "\n";
    return 1;
  }
  UsdImagingCreateSceneIndicesInfo info;
  info.stage = stage;
  const UsdImagingSceneIndices usd = UsdImagingCreateSceneIndices(info);
  usd.stageSceneIndex->SetTime(UsdTimeCode::Default());

  auto harness = HdRetainedSceneIndex::New();
  harness->AddPrims({
      {kCameraPath, HdPrimTypeTokens->camera, Camera()},
      {kAovScope.AppendChild(HdAovTokens->color), HdPrimTypeTokens->renderBuffer,
       Buffer(HdFormatUNorm8Vec4)},
      {kAovScope.AppendChild(HdAovTokens->depth), HdPrimTypeTokens->renderBuffer,
       Buffer(HdFormatFloat32)},
      {kTaskPath, HdPrimTypeTokens->task, Task()},
  });
  auto merged = HdMergingSceneIndex::New();
  merged->AddInputScene(usd.finalSceneIndex, SdfPath::AbsoluteRootPath());
  merged->AddInputScene(harness, SdfPath::AbsoluteRootPath());

  const HdContainerDataSourceHandle args =
      HdRendererCreateArgsSchema::Builder()
          .SetGpuEnabled(HdRetainedTypedSampledDataSource<bool>::New(true))
          .SetDrivers(HdRetainedContainerDataSource::New(
              HdRendererCreateArgsSchemaTokens->hgi,
              HdRetainedTypedSampledDataSource<Hgi*>::New(hgi.get())))
          .Build();
  HdWolfiRenderer renderer(merged, args);
  HdLegacyRenderControlInterface* control = renderer.GetLegacyRenderControl();

  const auto contexts = control->GetMaterialRenderContexts();
  if (std::find(contexts.begin(), contexts.end(), TfToken("mtlx")) == contexts.end())
    Fail("the renderer should ask for mtlx networks");

  control->Execute({kTaskPath});
  auto stats = control->GetRenderStats();
  if (Stat(stats, "wolfiMaterialPipelines") == 0 && control->AreTasksConverged({kTaskPath}))
    Fail("a frame drawn with stand-ins must not be converged");
  const auto start = std::chrono::steady_clock::now();
  while (!control->AreTasksConverged({kTaskPath})) {
    if (std::chrono::steady_clock::now() - start > std::chrono::seconds(300)) {
      Fail("material shaders did not finish within 300 s");
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    control->Execute({kTaskPath});
  }
  stats = control->GetRenderStats();
  std::cout << "materials " << Stat(stats, "wolfiMaterialInstances") << ", pipelines "
            << Stat(stats, "wolfiMaterialPipelines") << ", generation failures "
            << Stat(stats, "wolfiMaterialGenerateFailures") << ", compile failures "
            << Stat(stats, "wolfiMaterialShadersFailed") << "\n";
  auto ms = [&](const char* name) {
    const auto it = stats.find(name);
    return it == stats.end() || !it->second.IsHolding<double>() ? 0. : it->second.UncheckedGet<double>();
  };
  std::cout << "until converged " << std::chrono::duration<double>(
                                         std::chrono::steady_clock::now() - start)
                                         .count()
            << " s; generation " << ms("wolfiMaterialGenerateMs") << " ms, Slang "
            << ms("wolfiMaterialShaderCompileMs") << " ms, pipelines "
            << ms("wolfiMaterialPipelineMs") << " ms\n";
  if (Stat(stats, "wolfiMaterialInstances") != 4 || Stat(stats, "wolfiMaterialPipelines") != 3 ||
      Stat(stats, "wolfiMaterialShadersFailed") > 0)
    Fail("expected 4 MaterialX materials over 3 shaders (both unlit materials share one)");

  HdRenderBuffer* color = control->GetRenderBuffer(kAovScope.AppendChild(HdAovTokens->color));
  const auto* pixels = color ? static_cast<const unsigned char*>(color->Map()) : nullptr;
  if (!pixels) {
    Fail("no color buffer");
    return 1;
  }
  // Quad centers: x = -1.05, -0.35, 0.35, 1.05 project to pixels 12, 36, 60, 84.
  auto at = [&](int column) {
    const unsigned char* p = pixels + ((kSize / 2) * kSize + 12 + 24 * column) * 4;
    return GfVec3i(p[0], p[1], p[2]);
  };
  auto near = [](GfVec3i a, GfVec3i b) {
    return std::abs(a[0] - b[0]) <= 3 && std::abs(a[1] - b[1]) <= 3 && std::abs(a[2] - b[2]) <= 3;
  };
  const GfVec3i preview = at(0), unlit = at(1), green = at(2), yellow = at(3);
  color->Unmap();
  std::cout << "preview " << preview << ", unlit " << unlit << ", green " << green
            << ", yellow " << yellow << "\n";
  // Emission plus a little Fresnel: the blue "normal map" tilts the surface
  // and UsdPreviewSurface's Fresnel rises to 1 at grazing angles even with a
  // black specular color.
  if (!(preview[2] >= 250 && preview[0] <= 20 && preview[1] <= 20))
    Fail("UsdPreviewSurface emission texture");
  if (!near(unlit, GfVec3i(255, 0, 0))) Fail("inline surface_unlit");
  // Green diffuse under the white dome (and the camera light) saturates.
  if (!(green[1] > 200 && green[0] < 30 && green[2] < 30))
    Fail("inline standard_surface should be green");
  if (!near(yellow, GfVec3i(255, 255, 0))) Fail("referenced .mtlx material");

  if (failures) return 1;
  std::cout << "PASS: Hydra MaterialX and UsdPreviewSurface networks draw with generated "
               "shaders\n";
  return 0;
}
