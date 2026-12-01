#include "Renderer.h"

#include <pxr/base/gf/vec4d.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/diagnostic.h>
#include <pxr/imaging/garch/glApi.h>
#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/legacyTaskSchema.h>
#include <pxr/imaging/hd/renderBufferSchema.h>
#include <pxr/imaging/hd/rendererCreateArgsSchema.h>
#include <pxr/imaging/hd/rprimCollection.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/aovInputTask.h>
#include <pxr/imaging/hdx/colorCorrectionTask.h>
#include <pxr/imaging/hdx/hgiConversions.h>
#include <pxr/imaging/hdx/pickFromRenderBufferTask.h>
#include <pxr/imaging/hdx/pickTask.h>
#include <pxr/imaging/hdx/presentTask.h>
#include <pxr/imaging/hdx/renderSetupTask.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <glm/gtc/matrix_inverse.hpp>
#include <limits>
#include <optional>
#include <set>
#include <utility>

#include "EngineAdapter.h"
#include "GLContext.h"
#include "RenderBuffer.h"
#include "SharedImage.h"

PXR_NAMESPACE_OPEN_SCOPE

#if defined(_WIN32) && PXR_VERSION == 2608
// OpenUSD 26.08 omits HD_API on HdRenderer, so its out-of-line methods
// are unavailable from the Windows DLL. Supply the base stubs locally.
HdRenderer::~HdRenderer() = default;
HdLegacyRenderControlInterface* HdRenderer::GetLegacyRenderControl() { return nullptr; }
#endif

namespace {

constexpr int kDefaultWidth = 256;
constexpr int kDefaultHeight = 256;
const SdfPath kInternalAovScope("/wolfiInternalAov");

// OpenUSD's compositor restores its depth, blend and viewport state. Keep its
// texture bindings and vertex attributes isolated from the caller as well.
class CompositeGLState {
 public:
  CompositeGLState() {
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &_framebuffer);
    glGetIntegerv(GL_CURRENT_PROGRAM, &_program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &_vertexArray);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &_arrayBuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &_activeTexture);
    for (size_t unit = 0; unit < _textures.size(); ++unit) {
      glActiveTexture(GL_TEXTURE0 + unit);
      glGetIntegerv(GL_TEXTURE_BINDING_2D, &_textures[unit]);
      glGetIntegerv(GL_SAMPLER_BINDING, &_samplers[unit]);
      glBindSampler(unit, 0);
    }
    glActiveTexture(_activeTexture);
    glCreateVertexArrays(1, &_compositeVertexArray);
    glBindVertexArray(_compositeVertexArray);
  }

  ~CompositeGLState() {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, _framebuffer);
    glUseProgram(_program);
    glBindVertexArray(_vertexArray);
    glBindBuffer(GL_ARRAY_BUFFER, _arrayBuffer);
    glDeleteVertexArrays(1, &_compositeVertexArray);
    for (size_t unit = 0; unit < _textures.size(); ++unit) {
      glActiveTexture(GL_TEXTURE0 + unit);
      glBindTexture(GL_TEXTURE_2D, _textures[unit]);
      glBindSampler(unit, _samplers[unit]);
    }
    glActiveTexture(_activeTexture);
  }

 private:
  GLint _framebuffer = 0, _program = 0, _vertexArray = 0, _arrayBuffer = 0,
        _activeTexture = 0;
  std::array<GLint, 2> _textures{}, _samplers{};
  GLuint _compositeVertexArray = 0;
};

glm::mat4 _ToGlm(const GfMatrix4d& matrix) {
  glm::mat4 result(1.0f);
  for (int row = 0; row < 4; ++row) {
    for (int column = 0; column < 4; ++column) {
      // Gf matrices operate on row vectors; GLM operates on column vectors.
      result[row][column] = static_cast<float>(matrix[row][column]);
    }
  }
  return result;
}

glm::mat4 _Projection(const HdWolfiCameraData& camera, double aspect) {
  const HdWolfiCameraData defaults;
  const auto nearClip = camera.clippingRange.x;
  const auto farClip = camera.clippingRange.y;
  const double nearPlane =
      std::isfinite(nearClip) && nearClip > 0 ? nearClip : defaults.clippingRange.x;
  const double farPlane = std::isfinite(farClip) && farClip > nearPlane
                              ? farClip
                              : std::max<double>(defaults.clippingRange.y, 2 * nearPlane);
  if (camera.projection == HdCameraSchemaTokens->orthographic) {
    const double halfHeight = std::max(camera.verticalAperture * 0.5, 0.001);
    const double halfWidth = std::max(camera.horizontalAperture * 0.5, 0.001);
    return whzengine::OrthographicProjection(-halfWidth, halfWidth, -halfHeight,
                                             halfHeight, nearPlane, farPlane);
  }
  const double aperture = std::max<double>(camera.verticalAperture, 0.001);
  const double focalLength = std::max<double>(camera.focalLength, 0.001);
  const double fov = 2.0 * std::atan(aperture * 0.5 / focalLength);
  return whzengine::PerspectiveProjection(fov, std::max(aspect, 0.001), nearPlane,
                                          farPlane);
}

bool _InCollection(const SdfPath& path, const HdRprimCollection& collection) {
  bool rooted = collection.GetRootPaths().empty();
  for (const SdfPath& root : collection.GetRootPaths()) {
    rooted = rooted || path.HasPrefix(root);
  }
  if (!rooted) {
    return false;
  }
  for (const SdfPath& excluded : collection.GetExcludePaths()) {
    if (path.HasPrefix(excluded)) {
      return false;
    }
  }
  return true;
}

bool _InRenderTags(const TfToken& purpose, const TfTokenVector& renderTags) {
  return renderTags.empty() ||
         std::find(renderTags.begin(), renderTags.end(), purpose) != renderTags.end();
}

GfVec4f _ClearValue(const TfToken& aovName,
                    const HdRenderPassAovBindingVector& bindings) {
  for (const HdRenderPassAovBinding& binding : bindings) {
    if (binding.aovName != aovName || binding.clearValue.IsEmpty()) {
      continue;
    }
    if (binding.clearValue.IsHolding<GfVec4f>()) {
      return binding.clearValue.UncheckedGet<GfVec4f>();
    }
    if (binding.clearValue.IsHolding<GfVec4d>()) {
      const GfVec4d value = binding.clearValue.UncheckedGet<GfVec4d>();
      return GfVec4f(value);
    }
    if (binding.clearValue.IsHolding<float>()) {
      return GfVec4f(binding.clearValue.UncheckedGet<float>());
    }
    if (binding.clearValue.IsHolding<int>()) {
      return GfVec4f(static_cast<float>(binding.clearValue.UncheckedGet<int>()));
    }
  }
  if (HdAovHasDepthSemantic(aovName)) {
    return GfVec4f(1.0f, 0.0f, 0.0f, 0.0f);
  }
  if (aovName == HdAovTokens->primId || aovName == HdAovTokens->instanceId) {
    return GfVec4f(-1.0f);
  }
  return GfVec4f(0.08f, 0.09f, 0.11f, 1.0f);
}

template <typename T>
T _DataSourceValue(const std::shared_ptr<HdTypedSampledDataSource<T>>& source,
                   const T& fallback) {
  return source ? source->GetTypedValue(0.0f) : fallback;
}

}  // namespace

HdWolfiRenderer::HdWolfiRenderer(const HdSceneIndexBaseRefPtr& sceneIndex,
                                 const HdContainerDataSourceHandle& rendererCreateArgs)
    : _terminalSceneIndex(sceneIndex),
      _session(std::make_shared<HdWolfiSession>()),
      _sceneIndexObserver(
          std::make_unique<HdWolfiSceneIndex>(sceneIndex, _session.get())),
      _legacyRenderControl(this) {
  const HdRendererCreateArgsSchema args(rendererCreateArgs);
  const auto hgiSource = HdTypedSampledDataSource<Hgi*>::Cast(
      args.GetDrivers().Get(HdRendererCreateArgsSchemaTokens->hgi));
  _hgi = hgiSource ? hgiSource->GetTypedValue(0.0f) : nullptr;
}

HdWolfiRenderer::~HdWolfiRenderer() {
  _ResetGLResources();
  _renderBuffers.clear();
  _engine.reset();
}

void HdWolfiRenderer::_ResetGLResources() {
  if (!_glContext) return;
  _glContext->WithCurrent([&] {
    for (auto& [path, buffer] : _renderBuffers) buffer->ClearGLTextures();
    if (_hgi && _hgi->GetAPIName() == HgiTokens->OpenGL) _hgi->GarbageCollect();
    _ownedPresentationHgi.reset();
    _interop.reset();
  });
  _glContext.reset();
}

HdLegacyRenderControlInterface* HdWolfiRenderer::GetLegacyRenderControl() {
  return &_legacyRenderControl;
}

HdAovDescriptor HdWolfiRenderer::_GetDefaultAovDescriptor(const TfToken& name) const {
  if (name == HdAovTokens->color) {
    return {HdFormatUNorm8Vec4, false, VtValue(GfVec4f(0.08f, 0.09f, 0.11f, 1.0f))};
  }
  if (name == HdAovTokens->depth) {
    return {HdFormatFloat32, false, VtValue(1.0f)};
  }
  if (name == HdAovTokens->primId || name == HdAovTokens->instanceId) {
    return {HdFormatInt32, false, VtValue(-1)};
  }
  return {HdFormatInvalid, false, VtValue()};
}

HdWolfiRenderBuffer* HdWolfiRenderer::_GetRenderBuffer(const SdfPath& path) const {
  const auto it = _renderBuffers.find(path);
  return it == _renderBuffers.end() ? nullptr : it->second.get();
}

void HdWolfiRenderer::_Execute(const SdfPathVector& taskPaths) {
  const auto sceneUpdateStart = std::chrono::steady_clock::now();
  _sceneIndexObserver->Update();
  // Geometry rebuilds queued by the notices above run in parallel here.
  _session->RunQueuedSyncs();
  _sceneUpdateMs = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - sceneUpdateStart)
                       .count();
  const bool hasGL = HdWolfiSharedImage::HasCurrentGL();
  if (hasGL && (!_glContext || !_glContext->IsCurrent())) {
    _ResetGLResources();
    _glContext = HdWolfiGLContext::Capture();
  }
  // Every execution owns one frame, including offscreen and picking calls.
  // Do not depend on an AOV-input/present pair being supplied by the host.
  struct Frame {
    Hgi* hgi;
    explicit Frame(Hgi* value) : hgi(value) {
      if (hgi) hgi->StartFrame();
    }
    ~Frame() {
      if (hgi) hgi->EndFrame();
    }
  } frame(_hgi && (_hgi->GetAPIName() != HgiTokens->OpenGL || hasGL) ? _hgi : nullptr);
  // The color-correction task follows the render task, so resolve it first.
  // WOLFI applies the requested display encoding in its final display pass.
  _encodeSRGB = false;
  for (const SdfPath& path : taskPaths) {
    const auto task =
        HdLegacyTaskSchema::GetFromParent(_terminalSceneIndex->GetPrim(path).dataSource);
    const auto source = task ? task.GetParameters() : nullptr;
    const VtValue value = source ? source->GetValue(0.0f) : VtValue();
    if (!value.IsHolding<HdxColorCorrectionTaskParams>()) continue;
    const TfToken& mode =
        value.UncheckedGet<HdxColorCorrectionTaskParams>().colorCorrectionMode;
    _encodeSRGB = mode == HdxColorCorrectionTokens->sRGB ||
                  mode == HdxColorCorrectionTokens->openColorIO;
    if (mode == HdxColorCorrectionTokens->openColorIO &&
        _unsupportedTasks.insert("openColorIO").second)
      TF_WARN("HdWolfi approximates OpenColorIO color correction with sRGB encoding");
  }
  for (const SdfPath& path : taskPaths) {
    const HdSceneIndexPrim prim = _terminalSceneIndex->GetPrim(path);
    const HdLegacyTaskSchema task = HdLegacyTaskSchema::GetFromParent(prim.dataSource);
    if (!task) continue;
    const HdSampledDataSourceHandle source = task.GetParameters();
    const VtValue value = source ? source->GetValue(0.0f) : VtValue();
    if (value.IsHolding<HdxPickTaskParams>() ||
        value.IsHolding<HdxPickFromRenderBufferTaskParams>()) {
      _Pick();
    } else if (value.IsHolding<HdxRenderTaskParams>()) {
      HdRprimCollection collection;
      TfTokenVector renderTags;
      if (const auto ds = task.GetCollection()) collection = ds->GetTypedValue(0.0f);
      if (const auto ds = task.GetRenderTags()) renderTags = ds->GetTypedValue(0.0f);
      _Render(value.UncheckedGet<HdxRenderTaskParams>(), collection, renderTags);
    } else if (value.IsHolding<HdxAovInputTaskParams>()) {
      const auto& params = value.UncheckedGet<HdxAovInputTaskParams>();
      // The viewport AOV may differ from the color render output. Clear stale
      // handles when a requested buffer is missing or depth is disabled.
      auto bind = [&](const TfToken& name, const SdfPath& bufferPath) {
        _outputPaths.erase(name.GetString());
        if (auto* buffer = _GetRenderBuffer(bufferPath); buffer && buffer->IsConverged())
          _outputPaths[name.GetString()] = bufferPath;
      };
      bind(HdAovTokens->color, params.aovBufferPath);
      bind(HdAovTokens->depth, params.depthBufferPath);
    } else if (value.IsHolding<HdxPresentTaskParams>()) {
      const auto& params = value.UncheckedGet<HdxPresentTaskParams>();
      if (!params.enabled) continue;
      if (params.dstApi != HgiTokens->OpenGL || !hasGL || !_glContext) continue;
      auto* presentHgi = _hgi;
      if (!presentHgi || presentHgi->GetAPIName() != HgiTokens->OpenGL) {
        if (!_ownedPresentationHgi)
          _ownedPresentationHgi = Hgi::CreateNamedHgi(HgiTokens->OpenGL);
        presentHgi = _ownedPresentationHgi.get();
      }
      if (!presentHgi) continue;
      auto bufferFor = [&](const TfToken& name) {
        const auto it = _outputPaths.find(name.GetString());
        return it == _outputPaths.end() ? nullptr : _GetRenderBuffer(it->second);
      };
      auto* color = bufferFor(HdAovTokens->color);
      auto* depth = bufferFor(HdAovTokens->depth);
      if (depth == color || (depth && !depth->IsConverged())) depth = nullptr;
      if (!color || !color->IsConverged() ||
          !HdxPresentTask::IsFormatSupported(
              HdxHgiConversions::GetHgiFormat(color->GetFormat())))
        continue;
      try {
        std::array<HdWolfiEngineAdapter::PresentationImage, 2> sharedImages;
        size_t sharedCount = 0, copies = 0, staging = 0;
        _presentationOutputs.clear();
        auto texture = [&](const TfToken& name, HdWolfiRenderBuffer* buffer) {
          if (!buffer) return HgiTextureHandle{};
          VtDictionary info;
          info["reason"] = VtValue(buffer->GetPresentationReason());
          HgiTextureHandle handle;
          if (const auto& shared = buffer->GetSharedImage();
              shared && shared->CanPresent()) {
            sharedImages[sharedCount++] = {shared, buffer->GetImage()};
            const bool copy = &shared->Image() != buffer->GetImage().get();
            if (copy) ++copies;
            info["mode"] = VtValue(std::string(copy ? "gpu-copy" : "direct"));
            handle = HgiTextureHandle(shared.get(), shared->GetRawResource());
          } else {
            info["mode"] = VtValue(std::string("staging"));
            if (buffer->GetSharedImage())
              info["reason"] =
                  VtValue(std::string("shared image belongs to another OpenGL context"));
            bool uploaded = false;
            handle = buffer->GetTexture(presentHgi, _glContext.get(), &uploaded);
            staging += uploaded;
          }
          _presentationOutputs[name.GetString()] = VtValue(info);
          return handle;
        };
        const auto colorTexture = texture(HdAovTokens->color, color);
        const auto depthTexture = texture(HdAovTokens->depth, depth);
        if (!colorTexture) continue;
        const size_t targetCount = depth ? 2 : 1;
        _presentationMode = sharedCount == targetCount ? (copies ? "gpu-copy" : "direct")
                            : sharedCount == 0         ? "staging"
                                                       : "mixed";
        _presentationCopies += copies;
        _presentationStaging += staging;
        if (!_engine->PresentShared(std::span(sharedImages.data(), sharedCount), [&] {
              const CompositeGLState state;
              if (!_interop) _interop = std::make_unique<HgiInterop>();
              _interop->TransferToApp(presentHgi, colorTexture, depthTexture,
                                      params.dstApi, params.dstFramebuffer,
                                      params.dstRegion);
            })) {
          color->RetireFailedPresentation();
          if (depth) depth->RetireFailedPresentation();
          _renderConverged = false;
          _presentationMode = "semaphore-failure";
          ++_presentationFailures;
          TF_WARN("WOLFI retired a shared image after OpenGL rejected its semaphore");
        }
      } catch (const std::exception& error) {
        TF_RUNTIME_ERROR("WOLFI presentation failed: %s", error.what());
      }
    } else if (value.IsHolding<HdxColorCorrectionTaskParams>()) {
      // Applied while rendering; see the scan above.
    } else if (!value.IsEmpty() && _unsupportedTasks.insert(value.GetTypeName()).second) {
      TF_WARN("HdWolfi does not yet implement task parameters %s",
              value.GetTypeName().c_str());
    }
  }
}

void HdWolfiRenderer::_ConfigureRenderBuffers(
    const HdRenderPassAovBindingVector& bindings, const HdxRenderTaskParams& params,
    const std::optional<HdWolfiRenderSettingsData>& renderSettings) {
  GfVec3i dimensions(kDefaultWidth, kDefaultHeight, 1);
  if (params.framing.IsValid()) {
    dimensions = GfVec3i(params.framing.dataWindow.GetWidth(),
                         params.framing.dataWindow.GetHeight(), 1);
  } else if (params.viewport[2] > 0.0 && params.viewport[3] > 0.0) {
    dimensions = GfVec3i(static_cast<int>(params.viewport[2]),
                         static_cast<int>(params.viewport[3]), 1);
  } else if (renderSettings && renderSettings->resolution[0] > 0 &&
             renderSettings->resolution[1] > 0) {
    dimensions = GfVec3i(renderSettings->resolution[0], renderSettings->resolution[1], 1);
  }

  std::erase_if(_renderBuffers, [&](const auto& entry) {
    const auto& path = entry.first;
    return !path.HasPrefix(kInternalAovScope) &&
           !_terminalSceneIndex->GetPrim(path).dataSource &&
           std::none_of(bindings.begin(), bindings.end(), [&](const auto& binding) {
             return binding.renderBufferId == path;
           });
  });
  const auto glContext = _glContext && _glContext->IsCurrent() ? _glContext : nullptr;

  for (const HdRenderPassAovBinding& binding : bindings) {
    const HdAovDescriptor descriptor = _GetDefaultAovDescriptor(binding.aovName);
    if (descriptor.format == HdFormatInvalid) {
      continue;
    }
    auto bufferDimensions = dimensions;
    HdFormat format = descriptor.format;
    bool multiSampled = false;
    const HdRenderBufferSchema schema = HdRenderBufferSchema::GetFromParent(
        _terminalSceneIndex->GetPrim(binding.renderBufferId).dataSource);
    if (schema) {
      bufferDimensions = _DataSourceValue(schema.GetDimensions(), dimensions);
      format = _DataSourceValue(schema.GetFormat(), format);
      multiSampled = _DataSourceValue(schema.GetMultiSampled(), false);
    }
    auto& buffer = _renderBuffers[binding.renderBufferId];
    if (!buffer) {
      buffer = std::make_unique<HdWolfiRenderBuffer>(
          *_engine, _hgi, binding.renderBufferId, binding.aovName);
    }
    // Wolfi intentionally exposes single-sampled task textures. The callback
    // descriptors advertise this, so a multisampled request is rejected.
    if (!buffer->Allocate(bufferDimensions, format, multiSampled,
                          format == HdFormatInt32 ? nullptr : glContext)) {
      TF_WARN("HdWolfi could not allocate AOV %s", binding.aovName.GetText());
    }
  }

  for (const TfToken& name : {HdAovTokens->color, HdAovTokens->primId,
                              HdAovTokens->instanceId, HdAovTokens->depth}) {
    bool found = false;
    for (const HdRenderPassAovBinding& binding : bindings) {
      found = found || binding.aovName == name;
    }
    if (found) {
      continue;
    }
    const SdfPath path = kInternalAovScope.AppendChild(name);
    auto& buffer = _renderBuffers[path];
    if (!buffer) {
      buffer = std::make_unique<HdWolfiRenderBuffer>(*_engine, _hgi, path, name);
    }
    const auto format = _GetDefaultAovDescriptor(name).format;
    buffer->Allocate(dimensions, format, false,
                     format == HdFormatInt32 ? nullptr : glContext);
  }
}

void HdWolfiRenderer::_Render(const HdxRenderTaskParams& params,
                              const HdRprimCollection& collection,
                              const TfTokenVector& renderTags) {
  _outputPaths.clear();
  _renderConverged = false;
  const auto snapshotStart = std::chrono::steady_clock::now();
  const auto snapshot = _session->GetSceneSnapshot();
  _snapshotMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - snapshotStart)
                    .count();
  try {
    if (!_engine) _engine = std::make_unique<HdWolfiEngineAdapter>();
    _ConfigureRenderBuffers(params.aovBindings, params, snapshot.activeRenderSettings);
    auto findAov = [&](const TfToken& name) {
      for (const auto& b : params.aovBindings)
        if (b.aovName == name) return _GetRenderBuffer(b.renderBufferId);
      return _GetRenderBuffer(kInternalAovScope.AppendChild(name));
    };
    std::array<HdWolfiRenderBuffer*, 4> outputs;
    std::array<TfToken, 4> names{HdAovTokens->color, HdAovTokens->depth,
                                 HdAovTokens->primId, HdAovTokens->instanceId};
    for (int i = 0; i < 4; ++i) {
      auto b = findAov(names[i]);
      if (!b || !b->GetImage()) return;
      outputs[i] = b;
    }
    auto start = std::chrono::steady_clock::now();
    _engine->Sync(snapshot);
    _resourceSyncMs = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - start)
                          .count();
    whzengine::FrameRequest request;
    SdfPath cameraPath = params.camera;
    if (cameraPath.IsEmpty() && snapshot.activeRenderSettings)
      cameraPath = snapshot.activeRenderSettings->cameraPath;
    auto camera = snapshot.cameras.find(cameraPath);
    if (camera == snapshot.cameras.end())
      camera = snapshot.cameras.find(snapshot.activeCamera);
    if (camera != snapshot.cameras.end()) {
      auto view = glm::inverse(camera->second.transform);
      request.view = view;
      request.cameraId = camera->first.GetString();
      request.projection = _Projection(
          camera->second, double(outputs[0]->GetWidth()) / outputs[0]->GetHeight());
      request.camera = glm::vec3(camera->second.transform[3]);
    }
    auto clear = _ClearValue(HdAovTokens->color, params.aovBindings);
    request.clearColor = glm::vec4(clear[0], clear[1], clear[2], clear[3]);
    request.forwardDepthClear = _ClearValue(HdAovTokens->depth, params.aovBindings)[0];
    request.clearPrimId = int(_ClearValue(HdAovTokens->primId, params.aovBindings)[0]);
    request.clearInstanceId =
        int(_ClearValue(HdAovTokens->instanceId, params.aovBindings)[0]);
    for (const auto& [path, m] : snapshot.meshes) {
      auto source = m.sourcePath.IsEmpty() ? path : m.sourcePath;
      if (m.visible && _InCollection(source, collection) &&
          _InRenderTags(m.purpose, renderTags))
        request.visibleMeshes.insert(path.GetString());
    }
    for (const auto& [path, c] : snapshot.curves)
      if (c.visible && _InCollection(path, collection) &&
          _InRenderTags(c.purpose, renderTags))
        request.visibleCurves.insert(path.GetString());
    auto settingValue = [&](const char* name) {
      VtValue value;
      auto it = _settings.find(TfToken(name));
      if (it != _settings.end()) value = it->second;
      if (snapshot.activeRenderSettings) {
        auto ds = snapshot.activeRenderSettings->namespacedSettings.find(name);
        if (ds != snapshot.activeRenderSettings->namespacedSettings.end())
          value = ds->second;
      }
      return value;
    };
    auto setting = [&](const char* name, bool fallback) {
      const auto value = settingValue(name);
      return value.IsHolding<bool>() ? value.UncheckedGet<bool>() : fallback;
    };
    request.enableCulling = setting("wolfi:enableCulling", true);
    request.enableSSAO = setting("wolfi:enableSSAO", request.enableSSAO);
    request.enableShadows = setting("wolfi:enableShadows", request.enableShadows);
    request.shadowFilter = setting("wolfi:softShadows", false)
                               ? whzengine::ShadowFilter::PCSS
                               : whzengine::ShadowFilter::PCF;
    request.enableCameraLight = setting("wolfi:enableCameraLight", true);
    request.showDomeBackground = setting("wolfi:domeBackground", true);
    request.enableTAA = setting("wolfi:enableTAA", false);
    request.encodeSRGB = _encodeSRGB;
    const auto units = settingValue("wolfi:metersPerUnit");
    request.lightDistanceScale = units.IsHolding<double>()
                                     ? float(units.UncheckedGet<double>())
                                 : units.IsHolding<float>() ? units.UncheckedGet<float>()
                                                            : 1.f;
    const auto distance = settingValue("wolfi:ssaoDistance");
    const float scanDistance =
        distance.IsHolding<double>()  ? float(distance.UncheckedGet<double>())
        : distance.IsHolding<float>() ? distance.UncheckedGet<float>()
                                      : request.ssaoDistance;
    if (std::isfinite(scanDistance) && scanDistance > 0)
      request.ssaoDistance = scanDistance;
    VtValue primary;
    if (auto it = _settings.find(TfToken("wolfi:primaryLight")); it != _settings.end())
      primary = it->second;
    if (snapshot.activeRenderSettings) {
      auto it =
          snapshot.activeRenderSettings->namespacedSettings.find("wolfi:primaryLight");
      if (it != snapshot.activeRenderSettings->namespacedSettings.end())
        primary = it->second;
    }
    if (primary.IsHolding<std::string>())
      request.primaryLightId = primary.UncheckedGet<std::string>();
    else if (primary.IsHolding<SdfPath>())
      request.primaryLightId = primary.UncheckedGet<SdfPath>().GetString();
    else if (primary.IsHolding<TfToken>())
      request.primaryLightId = primary.UncheckedGet<TfToken>().GetString();
    start = std::chrono::steady_clock::now();
    _engine->Render(std::move(request), outputs);
    for (auto* output : outputs) {
      output->Invalidate();
      output->SetConverged(true);
    }
    _drawMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                        start)
                  .count();
    for (const auto& binding : params.aovBindings)
      if (auto* buffer = _GetRenderBuffer(binding.renderBufferId)) {
        buffer->SetConverged(true);
        _outputPaths[binding.aovName.GetString()] = binding.renderBufferId;
      }
    _session->MarkRendererSynced(snapshot.sceneVersion);
    _renderConverged = true;
  } catch (const std::exception& error) {
    TF_RUNTIME_ERROR("WOLFI engine rendering failed: %s", error.what());
  }
}

void HdWolfiRenderer::_Pick() {
  const auto value =
      _legacyRenderControl._taskContext.find(HdxPickTokens->pickParams.GetString());
  if (value == _legacyRenderControl._taskContext.end() ||
      !value->second.IsHolding<HdxPickTaskContextParams>()) {
    return;
  }
  HdxPickTaskContextParams context =
      value->second.UncheckedGet<HdxPickTaskContextParams>();
  if (!context.outHits) {
    return;
  }
  context.outHits->clear();

  const glm::mat4 viewProjection =
      _ToGlm(context.projectionMatrix) * _ToGlm(context.viewMatrix);
  // Host pick projections use OpenGL's [-1,1] depth. Preserve their double
  // precision and unproject a finite interior point: an infinite/distant far
  // plane can give w=0 after conversion to float, producing a NaN pick ray.
  const GfMatrix4d inverse = (context.viewMatrix * context.projectionMatrix).GetInverse();
  const GfVec3d nearPoint = inverse.Transform(GfVec3d(0, 0, -1));
  const GfVec3d middlePoint = inverse.Transform(GfVec3d(0, 0, 0));
  const glm::vec3 origin(nearPoint[0], nearPoint[1], nearPoint[2]);
  const GfVec3d ray = (middlePoint - nearPoint).GetNormalized();
  const glm::vec3 direction(ray[0], ray[1], ray[2]);
  glm::mat4 regionProjection = viewProjection;
  for (int column = 0; column < 4; ++column)
    regionProjection[column][2] =
        .5f * (viewProjection[column][3] - viewProjection[column][2]);
  const bool regionPick = context.resolveMode == HdxPickTokens->resolveUnique ||
                          context.resolveMode == HdxPickTokens->resolveAll ||
                          context.resolveMode == HdxPickTokens->resolveDeep;

  struct Candidate {
    HdxPickHit hit;
    float distance;
  };
  std::vector<Candidate> candidates;
  const HdWolfiSceneSnapshot snapshot = _session->GetSceneSnapshot();
  if (!_engine) _engine = std::make_unique<HdWolfiEngineAdapter>();
  _engine->Sync(snapshot);
  std::set<std::string> visible;
  for (const auto& [path, m] : snapshot.meshes)
    if (m.visible &&
        _InCollection(m.sourcePath.IsEmpty() ? path : m.sourcePath, context.collection))
      visible.insert(path.GetString());
  for (const auto& picked : _engine->Pick(origin, direction, visible,
                                          regionPick ? &regionProjection : nullptr)) {
    const auto& mesh = snapshot.meshes.at(SdfPath(picked.object));
    HdxPickHit hit;
    hit.objectId = mesh.sourcePath.IsEmpty() ? SdfPath(picked.object) : mesh.sourcePath;
    hit.instancerId = mesh.instancerPath;
    hit.instanceIndex = picked.instanceId;
    hit.elementIndex = picked.elementIndex;
    hit.edgeIndex = hit.pointIndex = -1;
    hit.worldSpaceHitPoint =
        GfVec3d(picked.position.x, picked.position.y, picked.position.z);
    hit.worldSpaceHitNormal = GfVec3f(picked.normal.x, picked.normal.y, picked.normal.z);
    auto clip = viewProjection * glm::vec4(picked.position, 1);
    hit.normalizedDepth = clip.w ? .5f * (clip.z / clip.w + 1) : 1;
    candidates.push_back({hit, picked.distance});
  }
  std::sort(
      candidates.begin(), candidates.end(),
      [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });
  std::set<std::pair<SdfPath, int>> unique;
  for (const Candidate& candidate : candidates) {
    if (context.resolveMode != HdxPickTokens->resolveAll &&
        !unique.insert({candidate.hit.objectId, candidate.hit.instanceIndex}).second) {
      continue;
    }
    context.outHits->push_back(candidate.hit);
    if (context.resolveMode == HdxPickTokens->resolveDeep &&
        static_cast<int>(context.outHits->size()) >= context.maxNumDeepEntries) {
      break;
    }
    if (context.resolveMode == HdxPickTokens->resolveNearestToCamera ||
        context.resolveMode == HdxPickTokens->resolveNearestToCenter) {
      break;
    }
    if (context.resolveMode != HdxPickTokens->resolveDeep &&
        context.resolveMode != HdxPickTokens->resolveAll &&
        context.resolveMode != HdxPickTokens->resolveUnique) {
      break;
    }
  }
}

HdWolfiRenderer::LegacyRenderControl::LegacyRenderControl(HdWolfiRenderer* renderer)
    : _renderer(renderer) {}
void HdWolfiRenderer::LegacyRenderControl::Execute(const SdfPathVector& taskPaths) {
  _renderer->_Execute(taskPaths);
}
bool HdWolfiRenderer::LegacyRenderControl::AreTasksConverged(const SdfPathVector&) const {
  return _renderer->_renderConverged;
}
bool HdWolfiRenderer::LegacyRenderControl::GetTaskContextData(const TfToken& name,
                                                              VtValue* data) const {
  const auto it = _taskContext.find(name.GetString());
  if (!data) return false;
  const auto output = _renderer->_outputPaths.find(name.GetString());
  if (output != _renderer->_outputPaths.end()) {
    if (auto* buffer = _renderer->_GetRenderBuffer(output->second)) {
      *data = buffer->GetResource(false);
      return true;
    }
  }
  if (it == _taskContext.end()) return false;
  *data = it->second;
  return true;
}
void HdWolfiRenderer::LegacyRenderControl::SetTaskContextData(const TfToken& name,
                                                              const VtValue& data) {
  _taskContext[name.GetString()] = data;
}
HdAovDescriptor HdWolfiRenderer::LegacyRenderControl::GetDefaultAovDescriptor(
    const TfToken& name) const {
  return _renderer->_GetDefaultAovDescriptor(name);
}
HdRenderBuffer* HdWolfiRenderer::LegacyRenderControl::GetRenderBuffer(
    const SdfPath& path) const {
  return _renderer->_GetRenderBuffer(path);
}
HdRenderSettingDescriptorList
HdWolfiRenderer::LegacyRenderControl::GetRenderSettingDescriptors() const {
  return {
      {"GPU culling", TfToken("wolfi:enableCulling"), VtValue(true)},
      {"Screen-space ambient occlusion and indirect light", TfToken("wolfi:enableSSAO"),
       VtValue(true)},
      {"Screen-space ambient occlusion distance (meters)", TfToken("wolfi:ssaoDistance"),
       VtValue(1.f)},
      {"Shadows", TfToken("wolfi:enableShadows"), VtValue(true)},
      {"Soft shadows (PCSS from light size; off = PCF)", TfToken("wolfi:softShadows"),
       VtValue(false)},
      {"Automatic camera light", TfToken("wolfi:enableCameraLight"), VtValue(true)},
      {"Dome light background", TfToken("wolfi:domeBackground"), VtValue(true)},
      {"Temporal anti-aliasing", TfToken("wolfi:enableTAA"), VtValue(false)},
      {"Scene meters per unit (lighting)", TfToken("wolfi:metersPerUnit"), VtValue(1.f)},
      {"First scene light (empty = scene order)", TfToken("wolfi:primaryLight"),
       VtValue(std::string())}};
}
VtValue HdWolfiRenderer::LegacyRenderControl::GetRenderSetting(
    const TfToken& name) const {
  const auto it = _renderer->_settings.find(name);
  if (it != _renderer->_settings.end()) return it->second;
  if (name == TfToken("wolfi:primaryLight")) return VtValue(std::string());
  if (name == TfToken("wolfi:metersPerUnit") || name == TfToken("wolfi:ssaoDistance"))
    return VtValue(1.f);
  if (name == TfToken("wolfi:enableTAA") || name == TfToken("wolfi:softShadows"))
    return VtValue(false);
  if (name == TfToken("wolfi:enableCulling") || name == TfToken("wolfi:enableSSAO") ||
      name == TfToken("wolfi:enableShadows") ||
      name == TfToken("wolfi:enableCameraLight") ||
      name == TfToken("wolfi:domeBackground"))
    return VtValue(true);
  return VtValue();
}
void HdWolfiRenderer::LegacyRenderControl::SetRenderSetting(const TfToken& name,
                                                            const VtValue& value) {
  _renderer->_settings[name] = value;
}
HdCommandDescriptors HdWolfiRenderer::LegacyRenderControl::GetCommandDescriptors() {
  return {};
}
bool HdWolfiRenderer::LegacyRenderControl::InvokeCommand(const TfToken&,
                                                         const HdCommandArgs&) {
  return false;
}
bool HdWolfiRenderer::LegacyRenderControl::IsPauseSupported() const { return false; }
bool HdWolfiRenderer::LegacyRenderControl::Pause() { return false; }
bool HdWolfiRenderer::LegacyRenderControl::Resume() { return false; }
bool HdWolfiRenderer::LegacyRenderControl::IsStopSupported() const { return true; }
bool HdWolfiRenderer::LegacyRenderControl::Stop(bool) { return true; }
bool HdWolfiRenderer::LegacyRenderControl::Restart() { return true; }
TfToken HdWolfiRenderer::LegacyRenderControl::GetMaterialBindingPurpose() const {
  return TfToken();
}
TfTokenVector HdWolfiRenderer::LegacyRenderControl::GetMaterialRenderContexts() const {
  return {};
}
TfTokenVector HdWolfiRenderer::LegacyRenderControl::GetRenderSettingsNamespaces() const {
  return {HdWolfiRenderSettingsTokens->wolfi};
}
bool HdWolfiRenderer::LegacyRenderControl::IsPrimvarFilteringNeeded() const {
  return false;
}
TfTokenVector HdWolfiRenderer::LegacyRenderControl::GetShaderSourceTypes() const {
  return {};
}
bool HdWolfiRenderer::LegacyRenderControl::IsCoordSysSupported() const { return false; }
bool HdWolfiRenderer::LegacyRenderControl::RequiresStormTasks() const { return false; }
VtDictionary HdWolfiRenderer::LegacyRenderControl::GetRenderStats() {
  VtDictionary result;
  _renderer->_session->UpdateRenderStats(&result);
  if (_renderer->_engine) _renderer->_engine->GetStats(&result);
  result["wolfiPresentationCopies"] = VtValue(_renderer->_presentationCopies);
  result["wolfiPresentationStaging"] = VtValue(_renderer->_presentationStaging);
  result["wolfiPresentationMode"] = VtValue(_renderer->_presentationMode);
  result["wolfiPresentationOutputs"] = VtValue(_renderer->_presentationOutputs);
  result["wolfiPresentationFailures"] = VtValue(_renderer->_presentationFailures);
  result["wolfiSceneUpdateMs"] = VtValue(_renderer->_sceneUpdateMs);
  result["wolfiSnapshotMs"] = VtValue(_renderer->_snapshotMs);
  result["wolfiResourceSyncMs"] = VtValue(_renderer->_resourceSyncMs);
  result["wolfiDrawMs"] = VtValue(_renderer->_drawMs);
  return result;
}
SdfPath HdWolfiRenderer::LegacyRenderControl::GetRprimPathFromPrimId(int primIdx) {
  return _renderer->_session->GetRprimPathFromPrimId(primIdx);
}

PXR_NAMESPACE_CLOSE_SCOPE
