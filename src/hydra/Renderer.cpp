#include "Renderer.h"

#include <pxr/base/gf/vec4d.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/diagnostic.h>
#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/legacyTaskSchema.h>
#include <pxr/imaging/hd/renderBufferSchema.h>
#include <pxr/imaging/hd/rendererCreateArgsSchema.h>
#include <pxr/imaging/hd/rprimCollection.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/aovInputTask.h>
#include <pxr/imaging/hdx/pickTask.h>
#include <pxr/imaging/hdx/presentTask.h>
#include <pxr/imaging/hdx/renderSetupTask.h>
#include <pxr/imaging/hgi/attachmentDesc.h>
#include <pxr/imaging/hgi/blitCmds.h>
#include <pxr/imaging/hgi/graphicsCmds.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/shaderFunctionDesc.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <limits>
#include <optional>
#include <set>
#include <utility>

#include "RenderBuffer.h"
#include "SurfaceRenderer.h"

PXR_NAMESPACE_OPEN_SCOPE

namespace {

constexpr int kDefaultWidth = 256;
constexpr int kDefaultHeight = 256;
const SdfPath kInternalAovScope("/wolfiInternalAov");

struct PushConstants {
  glm::mat4 modelViewProjection{1.0f};
  float colorR = 1.0f;
  float colorG = 1.0f;
  float colorB = 1.0f;
  float colorA = 1.0f;
  int primId = -1;
  int instanceId = -1;
  int selected = 0;
  int padding = 0;
};
static_assert(sizeof(PushConstants) == 96);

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

glm::mat4 _Projection(const HdWolfiCameraData& camera, float aspect) {
  const float nearPlane = std::max(camera.clippingRange.x, 0.001f);
  const float farPlane = std::max(camera.clippingRange.y, nearPlane + 0.001f);
  if (camera.projection == HdCameraSchemaTokens->orthographic) {
    const float halfHeight = std::max(camera.verticalAperture * 0.5f, 0.001f);
    const float halfWidth = std::max(camera.horizontalAperture * 0.5f, 0.001f);
    return glm::orthoRH_ZO(-halfWidth, halfWidth, -halfHeight, halfHeight, nearPlane,
                           farPlane);
  }
  const float aperture = std::max(camera.verticalAperture, 0.001f);
  const float focalLength = std::max(camera.focalLength, 0.001f);
  const float fov = 2.0f * std::atan(aperture * 0.5f / focalLength);
  return glm::perspectiveRH_ZO(fov, std::max(aspect, 0.001f), nearPlane, farPlane);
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

bool _RayTriangle(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& a,
                  const glm::vec3& b, const glm::vec3& c, float* distance,
                  glm::vec3* normal) {
  constexpr float epsilon = 1e-7f;
  const glm::vec3 ab = b - a;
  const glm::vec3 ac = c - a;
  const glm::vec3 p = glm::cross(direction, ac);
  const float determinant = glm::dot(ab, p);
  if (std::abs(determinant) < epsilon) {
    return false;
  }
  const float inverse = 1.0f / determinant;
  const glm::vec3 t = origin - a;
  const float u = glm::dot(t, p) * inverse;
  if (u < 0.0f || u > 1.0f) {
    return false;
  }
  const glm::vec3 q = glm::cross(t, ab);
  const float v = glm::dot(direction, q) * inverse;
  if (v < 0.0f || u + v > 1.0f) {
    return false;
  }
  const float hitDistance = glm::dot(ac, q) * inverse;
  if (hitDistance < 0.0f) {
    return false;
  }
  *distance = hitDistance;
  *normal = glm::normalize(glm::cross(ab, ac));
  return true;
}

HgiAttachmentDesc _Attachment(const HgiTextureHandle& texture, const GfVec4f& clear) {
  HgiAttachmentDesc result;
  result.format = texture->GetDescriptor().format;
  result.usage = texture->GetDescriptor().usage;
  result.loadOp = HgiAttachmentLoadOpClear;
  result.storeOp = HgiAttachmentStoreOpStore;
  result.clearValue = clear;
  return result;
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
  _surface.reset();
  _DestroyGeometry();
  _renderBuffers.clear();
  _DestroyPipelines();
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
  _sceneIndexObserver->Update();
  if (!_hgi) return;
  // Every execution owns one frame, including offscreen and picking calls.
  // Do not depend on an AOV-input/present pair being supplied by the host.
  struct Frame {
    Hgi* hgi;
    explicit Frame(Hgi* value) : hgi(value) { hgi->StartFrame(); }
    ~Frame() { hgi->EndFrame(); }
  } frame(_hgi);
  for (const SdfPath& path : taskPaths) {
    const HdSceneIndexPrim prim = _terminalSceneIndex->GetPrim(path);
    const HdLegacyTaskSchema task = HdLegacyTaskSchema::GetFromParent(prim.dataSource);
    if (!task) continue;
    const HdSampledDataSourceHandle source = task.GetParameters();
    const VtValue value = source ? source->GetValue(0.0f) : VtValue();
    if (value.IsHolding<HdxPickTaskParams>()) {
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
        auto& context = _legacyRenderControl._taskContext;
        context.erase(name.GetString());
        if (auto* buffer = _GetRenderBuffer(bufferPath)) {
          buffer->Resolve();
          context[name.GetString()] = buffer->GetResource(false);
        }
      };
      bind(HdAovTokens->color, params.aovBufferPath);
      bind(HdAovTokens->depth, params.depthBufferPath);
    } else if (value.IsHolding<HdxPresentTaskParams>()) {
      const auto& params = value.UncheckedGet<HdxPresentTaskParams>();
      if (!params.enabled) continue;
      auto texture = [&](const TfToken& name) {
        VtValue resource;
        _legacyRenderControl.GetTaskContextData(name, &resource);
        return resource.IsHolding<HgiTextureHandle>()
                   ? resource.UncheckedGet<HgiTextureHandle>()
                   : HgiTextureHandle();
      };
      const auto color = texture(HdAovTokens->color);
      if (!color) continue;
      if (!HdxPresentTask::IsFormatSupported(color->GetDescriptor().format)) {
        TF_WARN("HdWolfi cannot present this AOV format without visualization");
        continue;
      }
      _interop.TransferToApp(_hgi, color, texture(HdAovTokens->depth), params.dstApi,
                             params.dstFramebuffer, params.dstRegion);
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

  for (const HdRenderPassAovBinding& binding : bindings) {
    const HdAovDescriptor descriptor = _GetDefaultAovDescriptor(binding.aovName);
    if (descriptor.format == HdFormatInvalid) {
      continue;
    }
    HdFormat format = descriptor.format;
    bool multiSampled = false;
    const HdRenderBufferSchema schema = HdRenderBufferSchema::GetFromParent(
        _terminalSceneIndex->GetPrim(binding.renderBufferId).dataSource);
    if (schema) {
      dimensions = _DataSourceValue(schema.GetDimensions(), dimensions);
      format = _DataSourceValue(schema.GetFormat(), format);
      multiSampled = _DataSourceValue(schema.GetMultiSampled(), false);
    }
    auto& buffer = _renderBuffers[binding.renderBufferId];
    if (!buffer) {
      buffer = std::make_unique<HdWolfiRenderBuffer>(_hgi, binding.renderBufferId,
                                                     binding.aovName);
    }
    // Wolfi intentionally exposes single-sampled task textures. The callback
    // descriptors advertise this, so a multisampled request is rejected.
    if (!buffer->Allocate(dimensions, format, multiSampled)) {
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
      buffer = std::make_unique<HdWolfiRenderBuffer>(_hgi, path, name);
    }
    buffer->Allocate(dimensions, _GetDefaultAovDescriptor(name).format, false);
  }
}

bool HdWolfiRenderer::_CreatePipelines() {
  if (_meshPipeline && _curvePipeline && _idPipeline) {
    return true;
  }
  if (!_hgi) {
    return false;
  }

  auto addConstants = [](HgiShaderFunctionDesc* desc) {
    HgiShaderFunctionAddConstantParam(desc, "modelViewProjection", "mat4");
    HgiShaderFunctionAddConstantParam(desc, "colorR", "float");
    HgiShaderFunctionAddConstantParam(desc, "colorG", "float");
    HgiShaderFunctionAddConstantParam(desc, "colorB", "float");
    HgiShaderFunctionAddConstantParam(desc, "colorA", "float");
    HgiShaderFunctionAddConstantParam(desc, "primId", "int");
    HgiShaderFunctionAddConstantParam(desc, "instanceId", "int");
    HgiShaderFunctionAddConstantParam(desc, "selected", "int");
    HgiShaderFunctionAddConstantParam(desc, "padding", "int");
  };

  static const char vertexCode[] =
      "void main(void) {\n"
      "  gl_Position = modelViewProjection * vec4(position, 1.0);\n"
      "}\n";
  static const char fragmentCode[] =
      "void main(void) {\n"
      "  hd_FragColor = vec4(colorR, colorG, colorB, colorA);\n"
      "}\n";
  static const char idFragmentCode[] =
      "void main(void) {\n"
      "  outId = primId; outInstanceId = instanceId;\n"
      "}\n";

  HgiShaderFunctionDesc vertexDesc;
  std::string generatedVertex;
  vertexDesc.debugName = "HdWolfi vertex";
  vertexDesc.shaderStage = HgiShaderStageVertex;
  HgiShaderFunctionAddStageInput(&vertexDesc, "position", "vec3", "position");
  HgiShaderFunctionAddStageOutput(&vertexDesc, "gl_Position", "vec4", "position");
  addConstants(&vertexDesc);
  vertexDesc.generatedShaderCodeOut = &generatedVertex;
  vertexDesc.shaderCode = vertexCode;
  _vertexShader = _hgi->CreateShaderFunction(vertexDesc);

  HgiShaderFunctionDesc fragmentDesc;
  std::string generatedFragment;
  fragmentDesc.debugName = "HdWolfi fragment";
  fragmentDesc.shaderStage = HgiShaderStageFragment;
  HgiShaderFunctionAddStageOutput(&fragmentDesc, "hd_FragColor", "vec4", "color");
  addConstants(&fragmentDesc);
  fragmentDesc.generatedShaderCodeOut = &generatedFragment;
  fragmentDesc.shaderCode = fragmentCode;
  _fragmentShader = _hgi->CreateShaderFunction(fragmentDesc);

  HgiShaderFunctionDesc idFragmentDesc;
  idFragmentDesc.debugName = "HdWolfi ID fragment";
  idFragmentDesc.shaderStage = HgiShaderStageFragment;
  HgiShaderFunctionAddStageOutput(&idFragmentDesc, "outId", "int", uint32_t(0));
  HgiShaderFunctionAddStageOutput(&idFragmentDesc, "outInstanceId", "int", uint32_t(1));
  addConstants(&idFragmentDesc);
  idFragmentDesc.shaderCode = idFragmentCode;
  _idFragmentShader = _hgi->CreateShaderFunction(idFragmentDesc);

  HgiShaderProgramDesc programDesc;
  programDesc.debugName = "HdWolfi program";
  programDesc.shaderFunctions = {_vertexShader, _fragmentShader};
  _shaderProgram = _hgi->CreateShaderProgram(programDesc);
  HgiShaderProgramDesc idProgramDesc;
  idProgramDesc.debugName = "HdWolfi ID program";
  idProgramDesc.shaderFunctions = {_vertexShader, _idFragmentShader};
  _idShaderProgram = _hgi->CreateShaderProgram(idProgramDesc);
  if (std::getenv("HD_WOLFI_DUMP_SHADERS")) {
    TF_WARN("HdWolfi generated vertex shader:\n%s\nfragment shader:\n%s",
            generatedVertex.c_str(), generatedFragment.c_str());
  }
  if (!_vertexShader || !_vertexShader->IsValid() || !_fragmentShader ||
      !_fragmentShader->IsValid() || !_idFragmentShader ||
      !_idFragmentShader->IsValid() || !_shaderProgram || !_shaderProgram->IsValid() ||
      !_idShaderProgram || !_idShaderProgram->IsValid()) {
    TF_WARN(
        "HdWolfi Hgi shader creation failed: vertex='%s', fragment='%s', "
        "id='%s', program='%s'",
        _vertexShader ? _vertexShader->GetCompileErrors().c_str() : "null",
        _fragmentShader ? _fragmentShader->GetCompileErrors().c_str() : "null",
        _idFragmentShader ? _idFragmentShader->GetCompileErrors().c_str() : "null",
        _shaderProgram ? _shaderProgram->GetCompileErrors().c_str() : "null");
    _DestroyPipelines();
    return false;
  }

  HgiVertexAttributeDesc position;
  position.format = HgiFormatFloat32Vec3;
  position.offset = 0;
  position.shaderBindLocation = 0;
  HgiVertexBufferDesc vertexBuffer;
  vertexBuffer.bindingIndex = 0;
  vertexBuffer.vertexStride = sizeof(glm::vec3);
  vertexBuffer.vertexAttributes = {position};

  auto makePipeline = [&](HgiPrimitiveType primitiveType, const char* name) {
    HgiGraphicsPipelineDesc desc;
    desc.debugName = name;
    desc.primitiveType = primitiveType;
    desc.shaderProgram = _shaderProgram;
    desc.vertexBuffers = {vertexBuffer};
    desc.shaderConstantsDesc.byteSize = sizeof(PushConstants);
    desc.shaderConstantsDesc.stageUsage = HgiShaderStageVertex | HgiShaderStageFragment;
    desc.depthState.depthTestEnabled = true;
    desc.depthState.depthWriteEnabled = false;
    desc.depthState.depthCompareFn = HgiCompareFunctionLEqual;
    desc.rasterizationState.cullMode = HgiCullModeNone;
    desc.rasterizationState.winding = HgiWindingCounterClockwise;
    for (const HgiFormat format : {HgiFormatUNorm8Vec4}) {
      HgiAttachmentDesc attachment;
      attachment.format = format;
      attachment.usage = HgiTextureUsageBitsColorTarget | HgiTextureUsageBitsShaderRead;
      desc.colorAttachmentDescs.push_back(attachment);
    }
    desc.depthAttachmentDesc.format = HgiFormatFloat32;
    desc.depthAttachmentDesc.usage =
        HgiTextureUsageBitsDepthTarget | HgiTextureUsageBitsShaderRead;
    return _hgi->CreateGraphicsPipeline(desc);
  };
  _meshPipeline = makePipeline(HgiPrimitiveTypeTriangleList, "HdWolfi mesh");
  _curvePipeline = makePipeline(HgiPrimitiveTypeLineList, "HdWolfi curves");
  HgiGraphicsPipelineDesc idDesc;
  idDesc.debugName = "HdWolfi IDs";
  idDesc.primitiveType = HgiPrimitiveTypeTriangleList;
  idDesc.shaderProgram = _idShaderProgram;
  idDesc.vertexBuffers = {vertexBuffer};
  idDesc.shaderConstantsDesc.byteSize = sizeof(PushConstants);
  idDesc.shaderConstantsDesc.stageUsage = HgiShaderStageVertex | HgiShaderStageFragment;
  idDesc.depthState.depthTestEnabled = true;
  idDesc.depthState.depthWriteEnabled = true;
  idDesc.depthState.depthCompareFn = HgiCompareFunctionLEqual;
  idDesc.rasterizationState.cullMode = HgiCullModeNone;
  idDesc.rasterizationState.winding = HgiWindingCounterClockwise;
  HgiAttachmentDesc idAttachment;
  idAttachment.format = HgiFormatInt32;
  idAttachment.usage = HgiTextureUsageBitsColorTarget | HgiTextureUsageBitsShaderRead;
  idDesc.colorAttachmentDescs = {idAttachment, idAttachment};
  idDesc.depthAttachmentDesc.format = HgiFormatFloat32;
  idDesc.depthAttachmentDesc.usage =
      HgiTextureUsageBitsDepthTarget | HgiTextureUsageBitsShaderRead;
  _idPipeline = _hgi->CreateGraphicsPipeline(idDesc);
  return _meshPipeline && _curvePipeline && _idPipeline;
}

void HdWolfiRenderer::_DestroyPipelines() {
  if (!_hgi) {
    return;
  }
  if (_idPipeline) _hgi->DestroyGraphicsPipeline(&_idPipeline);
  if (_curvePipeline) _hgi->DestroyGraphicsPipeline(&_curvePipeline);
  if (_meshPipeline) _hgi->DestroyGraphicsPipeline(&_meshPipeline);
  if (_shaderProgram) _hgi->DestroyShaderProgram(&_shaderProgram);
  if (_idShaderProgram) _hgi->DestroyShaderProgram(&_idShaderProgram);
  if (_idFragmentShader) _hgi->DestroyShaderFunction(&_idFragmentShader);
  if (_fragmentShader) _hgi->DestroyShaderFunction(&_fragmentShader);
  if (_vertexShader) _hgi->DestroyShaderFunction(&_vertexShader);
}

void HdWolfiRenderer::_DestroyGeometry() {
  if (!_hgi) return;
  for (auto& [path, curve] : _gpuCurves) _hgi->DestroyBuffer(&curve.vertices);
  _gpuCurves.clear();
}

void HdWolfiRenderer::_SyncGeometry(const HdWolfiSceneSnapshot& snapshot) {
  for (auto it = _gpuCurves.begin(); it != _gpuCurves.end();) {
    if (!snapshot.curves.contains(it->first)) {
      _hgi->DestroyBuffer(&it->second.vertices);
      it = _gpuCurves.erase(it);
    } else
      ++it;
  }
  for (const auto& [path, curve] : snapshot.curves) {
    auto it = _gpuCurves.find(path);
    if (it != _gpuCurves.end() && it->second.geometry == curve.geometry) continue;
    if (it != _gpuCurves.end()) {
      _hgi->DestroyBuffer(&it->second.vertices);
      _gpuCurves.erase(it);
    }
    if (!curve.geometry) continue;
    const auto& geometry = *curve.geometry;
    std::vector<glm::vec3> lines;
    size_t offset = 0;
    for (int count : geometry.curveVertexCounts) {
      if (count > 1 && offset + size_t(count) <= geometry.points.size()) {
        for (int i = 1; i < count; ++i) {
          lines.push_back(geometry.points[offset + i - 1]);
          lines.push_back(geometry.points[offset + i]);
        }
      }
      offset += size_t(std::max(count, 0));
    }
    if (lines.empty()) continue;
    HgiBufferDesc desc;
    desc.debugName = "HdWolfi curve vertices";
    desc.usage = HgiBufferUsageVertex;
    desc.vertexStride = sizeof(glm::vec3);
    desc.byteSize = lines.size() * sizeof(glm::vec3);
    desc.initialData = lines.data();
    GpuPrimitive gpu;
    gpu.geometry = curve.geometry;
    gpu.vertices = _hgi->CreateBuffer(desc);
    gpu.vertexCount = uint32_t(lines.size());
    _gpuCurves[path] = gpu;
    ++_curveUploads;
  }
}

void HdWolfiRenderer::_Render(const HdxRenderTaskParams& params,
                              const HdRprimCollection& collection,
                              const TfTokenVector& renderTags) {
  const auto snapshotStart = std::chrono::steady_clock::now();
  const HdWolfiSceneSnapshot snapshot = _session->GetSceneSnapshot();
  _snapshotMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - snapshotStart)
                    .count();
  _ConfigureRenderBuffers(params.aovBindings, params, snapshot.activeRenderSettings);
  if (!_CreatePipelines()) {
    return;
  }
  const auto syncStart = std::chrono::steady_clock::now();
  _SyncGeometry(snapshot);
  if (!_surface) _surface = std::make_unique<HdWolfiSurfaceRenderer>(_hgi);
  if (!_surface->Sync(snapshot)) return;
  _resourceSyncMs = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - syncStart)
                        .count();
  const auto drawStart = std::chrono::steady_clock::now();
  if (std::getenv("HD_WOLFI_DUMP_SHADERS")) {
    TF_WARN("HdWolfi draw snapshot: %zu meshes, %zu GPU meshes", snapshot.meshes.size(),
            snapshot.meshes.size());
  }

  auto findAov = [&](const TfToken& name) -> HdWolfiRenderBuffer* {
    for (const HdRenderPassAovBinding& binding : params.aovBindings) {
      if (binding.aovName == name) {
        return _GetRenderBuffer(binding.renderBufferId);
      }
    }
    return _GetRenderBuffer(kInternalAovScope.AppendChild(name));
  };
  HdWolfiRenderBuffer* color = findAov(HdAovTokens->color);
  HdWolfiRenderBuffer* primId = findAov(HdAovTokens->primId);
  HdWolfiRenderBuffer* instanceId = findAov(HdAovTokens->instanceId);
  HdWolfiRenderBuffer* depth = findAov(HdAovTokens->depth);
  if (!color || !primId || !instanceId || !depth || !color->GetTexture() ||
      !primId->GetTexture() || !instanceId->GetTexture() || !depth->GetTexture()) {
    return;
  }

  glm::mat4 view(1.0f);
  glm::mat4 viewProjection(1.0f);
  SdfPath cameraPath = params.camera;
  if (cameraPath.IsEmpty() && snapshot.activeRenderSettings &&
      !snapshot.activeRenderSettings->cameraPath.IsEmpty()) {
    cameraPath = snapshot.activeRenderSettings->cameraPath;
  }
  auto camera = snapshot.cameras.find(cameraPath);
  if (camera == snapshot.cameras.end() && !snapshot.activeCamera.IsEmpty()) {
    camera = snapshot.cameras.find(snapshot.activeCamera);
  }
  if (camera != snapshot.cameras.end()) {
    const float aspect =
        static_cast<float>(color->GetWidth()) / std::max(color->GetHeight(), 1u);
    view = glm::inverse(camera->second.transform);
    viewProjection = _Projection(camera->second, aspect) * view;
  }

  const glm::vec3 cameraPosition(glm::inverse(view)[3]);

  // Establish the application-owned attachment layouts before the separate
  // color and integer-ID passes. HgiVulkan applies these clears when the
  // command object is submitted, even though this pass has no draw calls.
  HgiGraphicsCmdsDesc clearDesc;
  clearDesc.colorTextures = {color->GetTexture(), primId->GetTexture(),
                             instanceId->GetTexture()};
  clearDesc.colorAttachmentDescs = {
      _Attachment(color->GetTexture(),
                  _ClearValue(HdAovTokens->color, params.aovBindings)),
      _Attachment(primId->GetTexture(),
                  _ClearValue(HdAovTokens->primId, params.aovBindings)),
      _Attachment(instanceId->GetTexture(),
                  _ClearValue(HdAovTokens->instanceId, params.aovBindings))};
  clearDesc.depthTexture = depth->GetTexture();
  clearDesc.depthAttachmentDesc = _Attachment(
      depth->GetTexture(), _ClearValue(HdAovTokens->depth, params.aovBindings));
  HgiGraphicsCmdsUniquePtr clearCommands = _hgi->CreateGraphicsCmds(clearDesc);
  clearCommands->PushDebugGroup("HdWolfi clear AOVs");
  clearCommands->PopDebugGroup();
  _hgi->SubmitCmds(clearCommands.get(), HgiSubmitWaitTypeNoWait);

  // Build visibility once and share it across the MRT ID and color passes.
  std::vector<std::pair<const SdfPath*, const HdWolfiMeshData*>> visibleMeshes;
  visibleMeshes.reserve(snapshot.meshes.size());
  for (const auto& [path, mesh] : snapshot.meshes) {
    const SdfPath source = mesh.sourcePath.IsEmpty() ? path : mesh.sourcePath;
    if (mesh.visible && mesh.geometry && !mesh.geometry->indices.empty() &&
        _InCollection(source, collection) && _InRenderTags(mesh.purpose, renderTags))
      visibleMeshes.push_back({&path, &mesh});
  }
  // Both ID outputs share a single geometry/depth pass. Color consumes the
  // depth written here, including material cutout evaluation.
  HgiGraphicsCmdsDesc idDesc;
  idDesc.colorTextures = {primId->GetTexture(), instanceId->GetTexture()};
  idDesc.colorAttachmentDescs = {_Attachment(primId->GetTexture(), GfVec4f(-1)),
                                 _Attachment(instanceId->GetTexture(), GfVec4f(-1))};
  idDesc.depthTexture = depth->GetTexture();
  idDesc.depthAttachmentDesc = _Attachment(depth->GetTexture(), GfVec4f(1));
  auto idCommands = _hgi->CreateGraphicsCmds(idDesc);
  idCommands->PushDebugGroup("HdWolfi prim and instance IDs");
  idCommands->SetViewport(GfVec4i(0, 0, primId->GetWidth(), primId->GetHeight()));
  if (visibleMeshes.empty()) {
    idCommands->BindPipeline(_idPipeline);
    idCommands->Draw(0, 0, 1, 0);
  } else {
    _surface->BeginPass(idCommands.get(), true);
    for (const auto& [path, mesh] : visibleMeshes)
      _surface->Draw(idCommands.get(), *path, viewProjection, cameraPosition, false,
                     mesh->primId, mesh->instanceId);
  }
  idCommands->PopDebugGroup();
  _hgi->SubmitCmds(idCommands.get(), HgiSubmitWaitTypeNoWait);

  HgiGraphicsCmdsDesc colorRetryDesc;
  colorRetryDesc.colorTextures = {color->GetTexture()};
  colorRetryDesc.colorAttachmentDescs = {_Attachment(
      color->GetTexture(), _ClearValue(HdAovTokens->color, params.aovBindings))};
  colorRetryDesc.depthTexture = depth->GetTexture();
  colorRetryDesc.depthAttachmentDesc = _Attachment(depth->GetTexture(), GfVec4f(1.0f));
  colorRetryDesc.depthAttachmentDesc.loadOp = HgiAttachmentLoadOpLoad;
  HgiGraphicsCmdsUniquePtr colorRetry = _hgi->CreateGraphicsCmds(colorRetryDesc);
  colorRetry->SetViewport(GfVec4i(0, 0, color->GetWidth(), color->GetHeight()));
  colorRetry->BindPipeline(_meshPipeline);
  bool drewMesh = false;
  // Opaque/cutout surfaces use prepass depth; no per-frame depth sort is needed.
  if (!visibleMeshes.empty()) _surface->BeginPass(colorRetry.get(), false);
  for (const auto& [path, mesh] : visibleMeshes) {
    _surface->Draw(colorRetry.get(), *path, viewProjection, cameraPosition,
                   mesh->selected);
    drewMesh = true;
  }
  if (!drewMesh) {
    colorRetry->Draw(0, 0, 1, 0);
  }
  _hgi->SubmitCmds(colorRetry.get(), HgiSubmitWaitTypeNoWait);

  HgiGraphicsCmdsDesc curveDesc = colorRetryDesc;
  curveDesc.colorAttachmentDescs.front().loadOp = HgiAttachmentLoadOpLoad;
  curveDesc.depthAttachmentDesc.loadOp = HgiAttachmentLoadOpLoad;
  HgiGraphicsCmdsUniquePtr curveCommands;
  for (const auto& [path, curve] : snapshot.curves) {
    const auto gpu = _gpuCurves.find(path);
    if (!curve.visible || !_InCollection(path, collection) ||
        !_InRenderTags(curve.purpose, renderTags) || gpu == _gpuCurves.end()) {
      continue;
    }
    if (!curveCommands) {
      curveCommands = _hgi->CreateGraphicsCmds(curveDesc);
      curveCommands->SetViewport(GfVec4i(0, 0, color->GetWidth(), color->GetHeight()));
      curveCommands->BindPipeline(_curvePipeline);
    }
    PushConstants constants;
    constants.modelViewProjection = viewProjection * curve.transform;
    const glm::vec3 curveColor = curve.geometry->colors.empty()
                                     ? glm::vec3(0.35f)
                                     : curve.geometry->colors.front();
    constants.colorR = curveColor.r;
    constants.colorG = curveColor.g;
    constants.colorB = curveColor.b;
    curveCommands->BindVertexBuffers({{gpu->second.vertices, 0, 0}});
    curveCommands->SetConstantValues(_curvePipeline,
                                     HgiShaderStageVertex | HgiShaderStageFragment, 0,
                                     sizeof(constants), &constants);
    curveCommands->Draw(gpu->second.vertexCount, 0, 1, 0);
  }
  if (curveCommands) {
    _hgi->SubmitCmds(curveCommands.get(), HgiSubmitWaitTypeWaitUntilCompleted);
  }

  for (const HdRenderPassAovBinding& binding : params.aovBindings) {
    if (HdWolfiRenderBuffer* buffer = _GetRenderBuffer(binding.renderBufferId)) {
      buffer->SetConverged(true);
      _legacyRenderControl._taskContext[binding.aovName.GetString()] =
          VtValue(buffer->GetTexture());
    }
  }
  if (!curveCommands) {
    auto finish = _hgi->CreateBlitCmds();
    finish->InsertMemoryBarrier(HgiMemoryBarrierAll);
    _hgi->SubmitCmds(finish.get(), HgiSubmitWaitTypeWaitUntilCompleted);
  }
  _drawMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                      drawStart)
                .count();
  _session->MarkRendererSynced(snapshot.sceneVersion);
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
  const glm::mat4 inverse = glm::inverse(viewProjection);
  glm::vec4 near4 = inverse * glm::vec4(0, 0, 0, 1);
  glm::vec4 far4 = inverse * glm::vec4(0, 0, 1, 1);
  near4 /= near4.w;
  far4 /= far4.w;
  const glm::vec3 origin(near4);
  const glm::vec3 direction = glm::normalize(glm::vec3(far4 - near4));
  const bool regionPick = context.resolveMode == HdxPickTokens->resolveUnique ||
                          context.resolveMode == HdxPickTokens->resolveAll ||
                          context.resolveMode == HdxPickTokens->resolveDeep;

  struct Candidate {
    HdxPickHit hit;
    float distance;
  };
  std::vector<Candidate> candidates;
  const HdWolfiSceneSnapshot snapshot = _session->GetSceneSnapshot();
  for (const auto& [path, mesh] : snapshot.meshes) {
    const SdfPath sourcePath = mesh.sourcePath.IsEmpty() ? path : mesh.sourcePath;
    if (!mesh.geometry || !mesh.visible ||
        !_InCollection(sourcePath, context.collection)) {
      continue;
    }
    for (size_t index = 0; index + 2 < mesh.geometry->indices.size(); index += 3) {
      const glm::vec3 a =
          glm::vec3(mesh.transform *
                    glm::vec4(mesh.geometry->points[mesh.geometry->indices[index]], 1));
      const glm::vec3 b = glm::vec3(
          mesh.transform *
          glm::vec4(mesh.geometry->points[mesh.geometry->indices[index + 1]], 1));
      const glm::vec3 c = glm::vec3(
          mesh.transform *
          glm::vec4(mesh.geometry->points[mesh.geometry->indices[index + 2]], 1));
      float distance = 0.0f;
      glm::vec3 normal(0.0f);
      glm::vec3 point(0.0f);
      if (_RayTriangle(origin, direction, a, b, c, &distance, &normal)) {
        point = origin + direction * distance;
      } else {
        if (!regionPick) {
          continue;
        }
        glm::vec3 ndcMin(std::numeric_limits<float>::infinity());
        glm::vec3 ndcMax(-std::numeric_limits<float>::infinity());
        bool valid = true;
        for (const glm::vec3& vertex : {a, b, c}) {
          const glm::vec4 clip = viewProjection * glm::vec4(vertex, 1.0f);
          if (std::abs(clip.w) <= std::numeric_limits<float>::epsilon()) {
            valid = false;
            break;
          }
          const glm::vec3 ndc = glm::vec3(clip) / clip.w;
          ndcMin = glm::min(ndcMin, ndc);
          ndcMax = glm::max(ndcMax, ndc);
        }
        if (!valid || ndcMax.x < -1.0f || ndcMin.x > 1.0f || ndcMax.y < -1.0f ||
            ndcMin.y > 1.0f || ndcMax.z < 0.0f || ndcMin.z > 1.0f) {
          continue;
        }
        point = (a + b + c) / 3.0f;
        distance = glm::length(point - origin);
        normal = glm::normalize(glm::cross(b - a, c - a));
      }
      HdxPickHit hit;
      hit.objectId = sourcePath;
      hit.instancerId = mesh.instancerPath;
      hit.instanceIndex = mesh.instanceId;
      hit.elementIndex = static_cast<int>(index / 3);
      hit.edgeIndex = -1;
      hit.pointIndex = -1;
      hit.worldSpaceHitPoint = GfVec3d(point.x, point.y, point.z);
      hit.worldSpaceHitNormal = GfVec3f(normal.x, normal.y, normal.z);
      const glm::vec4 clip = viewProjection * glm::vec4(point, 1.0f);
      hit.normalizedDepth = clip.w != 0.0f ? clip.z / clip.w : 1.0f;
      candidates.push_back({hit, distance});
    }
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
  for (const auto& [path, buffer] : _renderer->_renderBuffers) {
    if (!buffer->IsConverged()) return false;
  }
  return true;
}
bool HdWolfiRenderer::LegacyRenderControl::GetTaskContextData(const TfToken& name,
                                                              VtValue* data) const {
  const auto it = _taskContext.find(name.GetString());
  if (it == _taskContext.end() || !data) return false;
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
  return {};
}
VtValue HdWolfiRenderer::LegacyRenderControl::GetRenderSetting(
    const TfToken& name) const {
  const auto it = _renderer->_settings.find(name);
  return it == _renderer->_settings.end() ? VtValue() : it->second;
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
  if (_renderer->_surface) _renderer->_surface->GetStats(&result);
  result["wolfiCurveVertexUploads"] = VtValue(int64_t(_renderer->_curveUploads));
  result["wolfiSnapshotMs"] = VtValue(_renderer->_snapshotMs);
  result["wolfiResourceSyncMs"] = VtValue(_renderer->_resourceSyncMs);
  result["wolfiDrawMs"] = VtValue(_renderer->_drawMs);
  return result;
}
SdfPath HdWolfiRenderer::LegacyRenderControl::GetRprimPathFromPrimId(int primIdx) {
  return _renderer->_session->GetRprimPathFromPrimId(primIdx);
}

PXR_NAMESPACE_CLOSE_SCOPE
