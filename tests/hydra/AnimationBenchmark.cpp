// Headless animation benchmark: loads a USD stage through UsdImaging scene
// indices into HdWolfi and steps through its time range.
//
//   HdWolfiAnimationBenchmark SCENE.usd[c|a] [frames=48] [width=1280] [height=720]
//
// Reports load time, then per-frame time-change (Hydra notification and prim
// sync) and Execute (snapshot, engine sync and rendering) costs, plus engine
// upload statistics. Not part of ctest; it needs a user-provided scene.
//
// WOLFI_BENCH_WARMUP=N renders N stationary frames before measuring.
// WOLFI_BENCH_START=TIME starts at TIME instead of the stage start, and
// WOLFI_BENCH_DUMP=FILE.ppm writes the final color output. Comparing a run that
// animates to TIME with a fresh load at TIME checks incremental updates.
#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/range3d.h>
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
#include <pxr/usd/usdGeom/bboxCache.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usdImaging/usdImaging/sceneIndices.h>
#include <pxr/usdImaging/usdImaging/stageSceneIndex.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "hydra/Renderer.h"

PXR_NAMESPACE_USING_DIRECTIVE

namespace {
using Clock = std::chrono::steady_clock;
double Ms(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
const SdfPath kCamera("/__benchmark/camera");
const SdfPath kTask("/__benchmark/render");
const SdfPath kAovs("/__benchmark/aov");

HdContainerDataSourceHandle Camera(const GfMatrix4d& transform, float nearClip,
                                   float farClip, float aspect) {
  return HdRetainedContainerDataSource::New(
      HdXformSchemaTokens->xform,
      HdXformSchema::Builder()
          .SetMatrix(HdRetainedTypedSampledDataSource<GfMatrix4d>::New(transform))
          .Build(),
      HdCameraSchemaTokens->camera,
      HdCameraSchema::Builder()
          .SetProjection(
              HdCameraSchema::BuildProjectionDataSource(HdCameraSchemaTokens->perspective))
          .SetHorizontalAperture(HdRetainedTypedSampledDataSource<float>::New(2.f * aspect))
          .SetVerticalAperture(HdRetainedTypedSampledDataSource<float>::New(2.f))
          .SetFocalLength(HdRetainedTypedSampledDataSource<float>::New(2.f))
          .SetClippingRange(
              HdRetainedTypedSampledDataSource<GfVec2f>::New({nearClip, farClip}))
          .Build());
}

HdContainerDataSourceHandle Buffer(HdFormat format, int width, int height) {
  return HdRetainedContainerDataSource::New(
      HdRenderBufferSchemaTokens->renderBuffer,
      HdRenderBufferSchema::Builder()
          .SetDimensions(HdRetainedTypedSampledDataSource<GfVec3i>::New({width, height, 1}))
          .SetFormat(HdRetainedTypedSampledDataSource<HdFormat>::New(format))
          .SetMultiSampled(HdRetainedTypedSampledDataSource<bool>::New(false))
          .Build());
}

HdContainerDataSourceHandle Task(int width, int height) {
  HdxRenderTaskParams params;
  params.camera = kCamera;
  params.framing = CameraUtilFraming(GfRect2i(GfVec2i(0), GfVec2i(width - 1, height - 1)));
  for (const TfToken& name : {HdAovTokens->color, HdAovTokens->depth, HdAovTokens->primId,
                              HdAovTokens->instanceId}) {
    HdRenderPassAovBinding binding;
    binding.aovName = name;
    binding.renderBufferId = kAovs.AppendChild(name);
    params.aovBindings.push_back(binding);
  }
  return HdRetainedContainerDataSource::New(
      HdLegacyTaskSchemaTokens->task,
      HdLegacyTaskSchema::Builder()
          .SetParameters(HdRetainedTypedSampledDataSource<HdxRenderTaskParams>::New(params))
          .SetCollection(HdRetainedTypedSampledDataSource<HdRprimCollection>::New(
              HdRprimCollection(HdTokens->geometry, HdReprSelector(HdReprTokens->hull))))
          .Build());
}

double Stat(const VtDictionary& stats, const std::string& name) {
  const auto it = stats.find(name);
  if (it == stats.end()) return 0;
  const VtValue& v = it->second;
  if (v.IsHolding<double>()) return v.UncheckedGet<double>();
  if (v.IsHolding<float>()) return v.UncheckedGet<float>();
  if (v.IsHolding<int64_t>()) return double(v.UncheckedGet<int64_t>());
  if (v.IsHolding<int>()) return v.UncheckedGet<int>();
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s SCENE [frames] [width] [height]\n", argv[0]);
    return 2;
  }
  const int frames = argc > 2 ? std::atoi(argv[2]) : 48;
  const int width = argc > 3 ? std::atoi(argv[3]) : 1280;
  const int height = argc > 4 ? std::atoi(argv[4]) : 720;

  auto start = Clock::now();
  UsdStageRefPtr stage = UsdStage::Open(argv[1]);
  if (!stage) return 1;
  const double openMs = Ms(start);
  const char* startOverride = std::getenv("WOLFI_BENCH_START");
  const double first = startOverride ? std::atof(startOverride) : stage->GetStartTimeCode();
  const double last = stage->GetEndTimeCode();

  // Frame the whole stage from a three-quarter view above it. Use the stage
  // start for every run so runs with different start times are comparable.
  UsdGeomBBoxCache bboxes(stage->GetStartTimeCode(),
                          {UsdGeomTokens->default_, UsdGeomTokens->render});
  const GfRange3d box = bboxes.ComputeWorldBound(stage->GetPseudoRoot()).ComputeAlignedRange();
  const GfVec3d center = box.GetMidpoint();
  const double radius = std::max(box.GetSize().GetLength() * .5, 1e-3);
  const bool zUp = UsdGeomGetStageUpAxis(stage) == UsdGeomTokens->z;
  const GfVec3d up = zUp ? GfVec3d(0, 0, 1) : GfVec3d(0, 1, 0);
  const GfVec3d eye =
      center + (zUp ? GfVec3d(-1, -1.4, .8) : GfVec3d(-1, .8, 1.4)).GetNormalized() * radius * 1.6;
  const GfMatrix4d view = GfMatrix4d().SetLookAt(eye, center, up);

  UsdImagingCreateSceneIndicesInfo createInfo;
  createInfo.stage = stage;
  const UsdImagingSceneIndices usdIndices = UsdImagingCreateSceneIndices(createInfo);
  HdRetainedSceneIndexRefPtr benchmark = HdRetainedSceneIndex::New();
  benchmark->AddPrims({
      {kCamera, HdPrimTypeTokens->camera,
       Camera(view.GetInverse(), float(radius * 1e-3), float(radius * 8),
              float(width) / height)},
      {kAovs.AppendChild(HdAovTokens->color), HdPrimTypeTokens->renderBuffer,
       Buffer(HdFormatUNorm8Vec4, width, height)},
      {kAovs.AppendChild(HdAovTokens->depth), HdPrimTypeTokens->renderBuffer,
       Buffer(HdFormatFloat32, width, height)},
      {kAovs.AppendChild(HdAovTokens->primId), HdPrimTypeTokens->renderBuffer,
       Buffer(HdFormatInt32, width, height)},
      {kAovs.AppendChild(HdAovTokens->instanceId), HdPrimTypeTokens->renderBuffer,
       Buffer(HdFormatInt32, width, height)},
      {kTask, HdPrimTypeTokens->task, Task(width, height)},
  });
  HdMergingSceneIndexRefPtr merged = HdMergingSceneIndex::New();
  merged->AddInputScene(usdIndices.finalSceneIndex, SdfPath::AbsoluteRootPath());
  merged->AddInputScene(benchmark, SdfPath::AbsoluteRootPath());

  HgiUniquePtr hgi = Hgi::CreateNamedHgi(HgiTokens->Vulkan);
  const bool useHgi = hgi && hgi->IsBackendSupported();
  const HdContainerDataSourceHandle args =
      HdRendererCreateArgsSchema::Builder()
          .SetGpuEnabled(HdRetainedTypedSampledDataSource<bool>::New(true))
          .SetDrivers(HdRetainedContainerDataSource::New(
              HdRendererCreateArgsSchemaTokens->hgi,
              HdRetainedTypedSampledDataSource<Hgi*>::New(useHgi ? hgi.get() : nullptr)))
          .Build();

  usdIndices.stageSceneIndex->SetTime(first);
  usdIndices.stageSceneIndex->ApplyPendingUpdates();
  start = Clock::now();
  HdWolfiRenderer renderer(merged, args);
  HdLegacyRenderControlInterface* control = renderer.GetLegacyRenderControl();
  const double populateMs = Ms(start);
  start = Clock::now();
  control->Execute({kTask});
  const double firstFrameMs = Ms(start);
  // A second frame completes deferred work such as texture streaming.
  control->Execute({kTask});
  // Optional stationary warm-up frames keep one-time work (texture streaming,
  // dome precomputation) out of the measured frame times.
  const char* warmup = std::getenv("WOLFI_BENCH_WARMUP");
  for (int f = 0, n = warmup ? std::atoi(warmup) : 0; f < n; ++f) control->Execute({kTask});
  VtDictionary stats = control->GetRenderStats();
  std::printf("scene %s\n  open %.0f ms, prim population %.0f ms, first frame %.0f ms\n",
              argv[1], openMs, populateMs, firstFrameMs);
  std::printf("  %d meshes, time %g..%g, %dx%d, %s\n", int(Stat(stats, "wolfiMeshes")), first,
              last, width, height, useHgi ? "Vulkan Hgi" : "headless");

  // Report engine statistics that accumulate (per-frame means over the run).
  // Per-frame values, averaged over the run.
  const std::vector<std::string> keys = {"wolfiSceneUpdateMs", "wolfiSnapshotMs", "wolfiResourceSyncMs",
                                         "wolfiDrawMs"};
  // GPU pass timestamps of the last completed frame slot, averaged over the run.
  // Unlike wall time they do not depend on presentation pacing.
  const std::vector<std::string> gpuKeys = {"wolfiCullingGpuMs", "wolfiShadowGpuMs",
                                            "wolfiGeometryGpuMs", "wolfiSsaoGpuMs",
                                            "wolfiLightingGpuMs", "wolfiCurvesGpuMs"};
  // Cumulative counters, reported as per-frame deltas.
  std::vector<std::string> accumulated;
  for (const char* name :
       {"wolfiBatchFillMs", "wolfiBufferStagingMs", "wolfiBufferCopySubmitMs",
        "wolfiBufferCopyBytes", "wolfiBufferCopyFlushes", "wolfiGeometryPrepareMs",
        "wolfiBufferFenceWaitMs", "wolfiBufferSlotWaitMs", "wolfiTransformUploadBytes",
        "wolfiSurfaceVertexUploads", "wolfiBatchPatchMs", "wolfiBatchPatchBytes",
        "wolfiPrimSyncMs", "wolfiPrimSyncs"})
    accumulated.push_back(name);
  const VtDictionary before = stats;

  double timeMs = 0, executeMs = 0, worst = 0;
  std::vector<double> perKey(keys.size()), perGpuKey(gpuKeys.size());
  start = Clock::now();
  for (int f = 0; f < frames; ++f) {
    const double t = first + (last - first) * (f + 1) / frames;
    const auto frameStart = Clock::now();
    usdIndices.stageSceneIndex->SetTime(t);
    usdIndices.stageSceneIndex->ApplyPendingUpdates();
    const double changeMs = Ms(frameStart);
    const auto executeStart = Clock::now();
    control->Execute({kTask});
    const double renderMs = Ms(executeStart);
    timeMs += changeMs;
    executeMs += renderMs;
    worst = std::max(worst, changeMs + renderMs);
    const VtDictionary s = control->GetRenderStats();
    for (size_t i = 0; i < keys.size(); ++i) perKey[i] += Stat(s, keys[i]);
    for (size_t i = 0; i < gpuKeys.size(); ++i) perGpuKey[i] += Stat(s, gpuKeys[i]);
  }
  const double wallMs = Ms(start);
  stats = control->GetRenderStats();
  std::printf("  %d animated frames: %.3f ms/frame (%.1f fps), worst %.1f ms\n", frames,
              wallMs / frames, 1000. * frames / wallMs, worst);
  std::printf("    time change + prim sync %.1f ms, Execute %.1f ms\n", timeMs / frames,
              executeMs / frames);
  for (size_t i = 0; i < keys.size(); ++i)
    std::printf("    %-28s %10.3f\n", keys[i].c_str(), perKey[i] / frames);
  double gpuTotal = 0;
  for (double v : perGpuKey) gpuTotal += v;
  std::printf("    %-28s %10.3f\n", "gpuPassesMs", gpuTotal / frames);
  for (size_t i = 0; i < gpuKeys.size(); ++i)
    std::printf("    %-28s %10.3f\n", gpuKeys[i].c_str(), perGpuKey[i] / frames);
  for (const auto& name : accumulated)
    std::printf("    %-28s %10.2f\n", name.c_str(),
                (Stat(stats, name) - Stat(before, name)) / frames);
  if (const char* dump = std::getenv("WOLFI_BENCH_DUMP")) {
    auto* color = control->GetRenderBuffer(kAovs.AppendChild(HdAovTokens->color));
    const auto* pixels = static_cast<const unsigned char*>(color->Map());
    std::ofstream out(dump, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    for (int i = 0; pixels && i < width * height; ++i)
      out.write(reinterpret_cast<const char*>(pixels + i * 4), 3);
    color->Unmap();
  }
  return 0;
}
