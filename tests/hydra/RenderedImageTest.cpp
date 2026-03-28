#include "hydra/Renderer.h"

#include "core/Utils.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/rotation.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/base/vt/value.h>
#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/meshSchema.h>
#include <pxr/imaging/hd/meshTopologySchema.h>
#include <pxr/imaging/hd/primvarSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/xformSchema.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

constexpr int kExpectedWidth = 256;
constexpr int kExpectedHeight = 256;
constexpr int kExpectedChannels = 4;
constexpr int kTolerance = 1;

void PrintError(const std::string& message) { std::cerr << message << std::endl; }

template <typename T>
bool ExpectDictionaryValue(const VtDictionary& stats, const char* key, T* outValue) {
  const auto it = stats.find(key);
  if (it == stats.end() || !it->second.IsHolding<T>()) {
    return false;
  }
  *outValue = it->second.UncheckedGet<T>();
  return true;
}

HdContainerDataSourceHandle BuildCameraDataSource() {
  GfMatrix4d cameraMatrix(1.0);
  cameraMatrix.SetTranslate(GfVec3d(0.0, 0.0, 3.5));
  const auto xform = HdXformSchema::Builder()
                         .SetMatrix(HdRetainedTypedSampledDataSource<GfMatrix4d>::New(
                             cameraMatrix))
                         .Build();

  const auto camera = HdCameraSchema::Builder()
                          .SetProjection(HdCameraSchema::BuildProjectionDataSource(
                              HdCameraSchemaTokens->perspective))
                          .SetHorizontalAperture(
                              HdRetainedTypedSampledDataSource<float>::New(2.0f))
                          .SetVerticalAperture(
                              HdRetainedTypedSampledDataSource<float>::New(2.0f))
                          .SetFocalLength(
                              HdRetainedTypedSampledDataSource<float>::New(2.5f))
                          .SetClippingRange(
                              HdRetainedTypedSampledDataSource<GfVec2f>::New(
                                  GfVec2f(0.1f, 20.0f)))
                          .Build();

  return HdRetainedContainerDataSource::New(HdXformSchemaTokens->xform, xform,
                                            HdCameraSchemaTokens->camera, camera);
}

HdContainerDataSourceHandle BuildMeshDataSource() {
  GfMatrix4d meshMatrix(1.0);
  meshMatrix.SetRotate(GfRotation(GfVec3d(0.0, 1.0, 0.0), 30.0));
  const auto xform = HdXformSchema::Builder()
                         .SetMatrix(HdRetainedTypedSampledDataSource<GfMatrix4d>::New(
                             meshMatrix))
                         .Build();

  const VtIntArray faceVertexCounts = {4, 4, 4, 4, 4, 4};
  const VtIntArray faceVertexIndices = {
      0, 1, 2, 3,
      4, 5, 6, 7,
      0, 4, 7, 3,
      1, 5, 6, 2,
      3, 2, 6, 7,
      0, 1, 5, 4,
  };
  const auto topology = HdMeshTopologySchema::Builder()
                            .SetFaceVertexCounts(
                                HdRetainedTypedSampledDataSource<VtIntArray>::New(
                                    faceVertexCounts))
                            .SetFaceVertexIndices(
                                HdRetainedTypedSampledDataSource<VtIntArray>::New(
                                    faceVertexIndices))
                            .SetOrientation(HdMeshTopologySchema::BuildOrientationDataSource(
                                HdMeshTopologySchemaTokens->rightHanded))
                            .Build();

  const auto mesh = HdMeshSchema::Builder()
                        .SetTopology(topology)
                        .SetDoubleSided(HdRetainedTypedSampledDataSource<bool>::New(true))
                        .Build();

  const VtVec3fArray points = {
      GfVec3f(-0.75f, -0.75f, -0.75f),
      GfVec3f(0.75f, -0.75f, -0.75f),
      GfVec3f(0.75f, 0.75f, -0.75f),
      GfVec3f(-0.75f, 0.75f, -0.75f),
      GfVec3f(-0.75f, -0.75f, 0.75f),
      GfVec3f(0.75f, -0.75f, 0.75f),
      GfVec3f(0.75f, 0.75f, 0.75f),
      GfVec3f(-0.75f, 0.75f, 0.75f),
  };

  const auto pointsPrimvar = HdPrimvarSchema::Builder()
                                 .SetPrimvarValue(
                                     HdRetainedTypedSampledDataSource<VtVec3fArray>::New(
                                         points))
                                 .SetInterpolation(
                                     HdPrimvarSchema::BuildInterpolationDataSource(
                                         HdPrimvarSchemaTokens->vertex))
                                 .SetRole(HdPrimvarSchema::BuildRoleDataSource(
                                     HdPrimvarSchemaTokens->point))
                                 .Build();

  const TfToken primvarNames[] = {HdPrimvarsSchemaTokens->points};
  HdDataSourceBaseHandle primvarValues[] = {pointsPrimvar};
  const auto primvars =
      HdPrimvarsSchema::BuildRetained(std::size(primvarNames), primvarNames, primvarValues);

  return HdRetainedContainerDataSource::New(HdXformSchemaTokens->xform, xform,
                                            HdMeshSchemaTokens->mesh, mesh,
                                            HdPrimvarsSchemaTokens->primvars, primvars);
}

bool WritePng(const std::filesystem::path& path, const std::vector<unsigned char>& pixels,
              int width, int height) {
  std::filesystem::create_directories(path.parent_path());
  return stbi_write_png(path.string().c_str(), width, height, kExpectedChannels,
                        pixels.data(), width * kExpectedChannels) != 0;
}

}  // namespace

int main() {
  const std::filesystem::path executableDir = utils::getExecutablePath().parent_path();
  const std::filesystem::path assetDir = HD_WOLFI_TEST_ASSET_DIR;
  const std::filesystem::path goldenPath = assetDir / "hydra_quad_golden.png";
  const std::filesystem::path actualPath = executableDir / "hydra_quad_actual.png";

  HdRetainedSceneIndexRefPtr sceneIndex = HdRetainedSceneIndex::New();
  HdWolfiRenderer renderer(sceneIndex, HdContainerDataSourceHandle());

  HdRetainedSceneIndex::AddedPrimEntries entries;
  entries.push_back({SdfPath("/camera"), HdPrimTypeTokens->camera, BuildCameraDataSource()});
  entries.push_back({SdfPath("/mesh"), HdPrimTypeTokens->mesh, BuildMeshDataSource()});
  sceneIndex->AddPrims(entries);

  HdLegacyRenderControlInterface* const control = renderer.GetLegacyRenderControl();
  if (!control) {
    PrintError("Failed to create the Hydra legacy render control interface.");
    return 1;
  }

  control->Execute({});
  if (!control->AreTasksConverged({})) {
    PrintError("Hydra render did not converge.");
    return 1;
  }

  HdRenderBuffer* const renderBuffer = control->GetRenderBuffer(HdWolfiRenderer::GetColorAovPath());
  if (!renderBuffer) {
    PrintError("Hydra color render buffer was not returned at /wolfiAov/color.");
    return 1;
  }

  if (renderBuffer->GetWidth() != kExpectedWidth || renderBuffer->GetHeight() != kExpectedHeight ||
      renderBuffer->GetDepth() != 1 || renderBuffer->GetFormat() != HdFormatUNorm8Vec4) {
    PrintError("Hydra color render buffer dimensions or format were unexpected.");
    return 1;
  }

  renderBuffer->Resolve();
  const unsigned char* const mappedPixels =
      static_cast<const unsigned char*>(renderBuffer->Map());
  if (!mappedPixels) {
    PrintError("Hydra color render buffer could not be mapped.");
    return 1;
  }

  std::vector<unsigned char> actualPixels(
      mappedPixels, mappedPixels + (kExpectedWidth * kExpectedHeight * kExpectedChannels));
  renderBuffer->Unmap();

  int meshCount = 0;
  int cameraCount = 0;
  int64_t sceneVersion = -1;
  int64_t lastRendererSyncVersion = -2;
  const VtDictionary stats = control->GetRenderStats();
  if (!ExpectDictionaryValue(stats, "wolfiMeshes", &meshCount) ||
      !ExpectDictionaryValue(stats, "wolfiCameras", &cameraCount) ||
      !ExpectDictionaryValue(stats, "wolfiSceneVersion", &sceneVersion) ||
      !ExpectDictionaryValue(stats, "wolfiLastRendererSyncVersion", &lastRendererSyncVersion)) {
    PrintError("Hydra render stats were missing expected entries.");
    return 1;
  }

  if (meshCount < 1 || cameraCount < 1 || sceneVersion != lastRendererSyncVersion) {
    PrintError("Hydra render stats did not reflect a synced mesh/camera scene.");
    return 1;
  }

  if (const char* updateGolden = std::getenv("WOLFI_UPDATE_GOLDEN");
      updateGolden && std::string(updateGolden) == "1") {
    if (!WritePng(goldenPath, actualPixels, kExpectedWidth, kExpectedHeight)) {
      PrintError("Failed to update the Hydra golden image.");
      return 1;
    }
    return 0;
  }

  int goldenWidth = 0;
  int goldenHeight = 0;
  int goldenChannels = 0;
  stbi_uc* goldenPixels =
      stbi_load(goldenPath.string().c_str(), &goldenWidth, &goldenHeight, &goldenChannels,
                kExpectedChannels);
  if (!goldenPixels) {
    PrintError("Failed to load the Hydra golden image at " + goldenPath.string());
    WritePng(actualPath, actualPixels, kExpectedWidth, kExpectedHeight);
    return 1;
  }

  const auto freeGolden = [&]() { stbi_image_free(goldenPixels); };
  if (goldenWidth != kExpectedWidth || goldenHeight != kExpectedHeight) {
    PrintError("Hydra golden image dimensions do not match the rendered output.");
    freeGolden();
    return 1;
  }

  const size_t pixelCount =
      static_cast<size_t>(kExpectedWidth) * static_cast<size_t>(kExpectedHeight) *
      static_cast<size_t>(kExpectedChannels);
  size_t firstMismatch = pixelCount;
  for (size_t i = 0; i < pixelCount; ++i) {
    const int actual = static_cast<int>(actualPixels[i]);
    const int expected = static_cast<int>(goldenPixels[i]);
    if (std::abs(actual - expected) > kTolerance) {
      firstMismatch = i;
      break;
    }
  }

  if (firstMismatch != pixelCount) {
    const size_t pixelIndex = firstMismatch / kExpectedChannels;
    const size_t channelIndex = firstMismatch % kExpectedChannels;
    const size_t x = pixelIndex % kExpectedWidth;
    const size_t y = pixelIndex / kExpectedWidth;
    PrintError("Hydra rendered image mismatched the golden image at pixel (" +
               std::to_string(x) + ", " + std::to_string(y) + "), channel " +
               std::to_string(channelIndex) + ".");
    WritePng(actualPath, actualPixels, kExpectedWidth, kExpectedHeight);
    freeGolden();
    return 1;
  }

  freeGolden();
  return 0;
}
