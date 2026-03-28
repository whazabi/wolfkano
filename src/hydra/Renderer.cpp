#include "Renderer.h"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <pxr/base/gf/vec4f.h>
#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/materialSchema.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/tokens.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "RenderBuffer.h"
#include "core/Buffer.h"
#include "core/CommandQueueManager.h"
#include "core/Context.h"
#include "core/FrameBuffer.h"
#include "core/Pipeline.h"
#include "core/RenderPass.h"
#include "core/ShaderModule.h"
#include "core/Texture.h"

PXR_NAMESPACE_OPEN_SCOPE

namespace {

constexpr uint32_t kRenderWidth = 256;
constexpr uint32_t kRenderHeight = 256;
constexpr VkFormat kColorFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr size_t kColorBytesPerPixel = 4;
const SdfPath kColorAovPath("/wolfiAov/color");

struct Vertex {
  glm::vec3 position;
};

struct PushConstants {
  glm::mat4 mvp{1.0f};
};

glm::mat4 _ComputeProjection(const HdWolfiCameraData& camera, float aspect) {
  const float nearPlane = std::max(camera.clippingRange.x, 0.001f);
  const float farPlane = std::max(camera.clippingRange.y, nearPlane + 0.001f);

  if (camera.projection == HdCameraSchemaTokens->orthographic) {
    const float halfWidth = std::max(camera.horizontalAperture * 0.5f, 0.001f);
    const float halfHeight = std::max(camera.verticalAperture * 0.5f, 0.001f);
    return glm::orthoRH_ZO(-halfWidth, halfWidth, -halfHeight, halfHeight, nearPlane,
                           farPlane);
  }

  const float focalLength = std::max(camera.focalLength, 0.001f);
  const float verticalAperture = std::max(camera.verticalAperture, 0.001f);
  const float fovY = 2.0f * std::atan((verticalAperture * 0.5f) / focalLength);
  return glm::perspectiveRH_ZO(fovY, aspect, nearPlane, farPlane);
}

glm::mat4 _ComputeViewProjection(const HdWolfiSceneSnapshot& snapshot) {
  if (snapshot.cameras.empty()) {
    return glm::mat4(1.0f);
  }

  auto cameraIt = snapshot.cameras.find(snapshot.activeCamera);
  if (cameraIt == snapshot.cameras.end()) {
    cameraIt = snapshot.cameras.begin();
  }

  const HdWolfiCameraData& camera = cameraIt->second;
  const glm::mat4 view = glm::inverse(camera.transform);
  const float aspect = static_cast<float>(kRenderWidth) / static_cast<float>(kRenderHeight);
  return _ComputeProjection(camera, aspect) * view;
}

}  // namespace

HdRenderer::~HdRenderer() = default;

HdLegacyRenderControlInterface* HdRenderer::GetLegacyRenderControl() { return nullptr; }

HdWolfiRenderer::HdWolfiRenderer(const HdSceneIndexBaseRefPtr& sceneIndex,
                                 HdContainerDataSourceHandle const& rendererCreateArgs)
    : _rendererCreateArgs(rendererCreateArgs),
      _session(std::make_shared<HdWolfiSession>()),
      _sceneIndexObserver(std::make_unique<HdWolfiSceneIndex>(sceneIndex, _session.get())),
      _legacyRenderControl(this) {
  _InitializeSettings();
}

HdWolfiRenderer::~HdWolfiRenderer() = default;

const SdfPath& HdWolfiRenderer::GetColorAovPath() { return kColorAovPath; }

HdLegacyRenderControlInterface* HdWolfiRenderer::GetLegacyRenderControl() {
  return &_legacyRenderControl;
}

void HdWolfiRenderer::UpdateScene() { _sceneIndexObserver->Update(); }

HdRenderSettingDescriptorList HdWolfiRenderer::GetRenderSettingDescriptors() const {
  return _settingDescriptors;
}

VtValue HdWolfiRenderer::GetRenderSetting(const TfToken& key) const {
  const auto it = _settingsMap.find(key);
  return it != _settingsMap.end() ? it->second : VtValue();
}

void HdWolfiRenderer::SetRenderSetting(const TfToken& key, VtValue const& value) {
  _settingsMap[key] = value;
}

TfToken HdWolfiRenderer::GetMaterialBindingPurpose() const { return HdTokens->full; }

TfTokenVector HdWolfiRenderer::GetMaterialRenderContexts() const {
  return {HdWolfiRenderSettingsTokens->wolfi, HdMaterialSchemaTokens->universalRenderContext};
}

TfTokenVector HdWolfiRenderer::GetRenderSettingsNamespaces() const {
  return {HdWolfiRenderSettingsTokens->wolfi};
}

VtDictionary HdWolfiRenderer::GetRenderStats() const {
  VtDictionary stats;
  _session->UpdateRenderStats(stats);
  return stats;
}

bool HdWolfiRenderer::IsPauseSupported() const { return true; }

bool HdWolfiRenderer::Pause() {
  _session->StopRender();
  return true;
}

bool HdWolfiRenderer::Resume() { return true; }

bool HdWolfiRenderer::IsStopSupported() const { return true; }

bool HdWolfiRenderer::Stop(bool blocking) {
  _session->StopRender(blocking);
  return true;
}

bool HdWolfiRenderer::Restart() { return true; }

void HdWolfiRenderer::_InitializeSettings() {
  _settingDescriptors = {
      {"Enable Scene Lighting", HdWolfiRenderSettingsTokens->enableLighting, VtValue(true)},
      {"Maximum number of lights", HdWolfiRenderSettingsTokens->maxLights, VtValue(16)},
      {"Enable Ambient Occlusion", HdWolfiRenderSettingsTokens->enableAmbientOcclusion,
       VtValue(true)},
  };

  for (const HdRenderSettingDescriptor& descriptor : _settingDescriptors) {
    _settingsMap[descriptor.key] = descriptor.defaultValue;
  }
}

void HdWolfiRenderer::_EnsureOffscreenResources() {
  if (!_context) {
    whzcore::Context::enableDefaultFeatures();

    std::vector<std::string> validationLayers;
#ifdef _DEBUG
    validationLayers.push_back("VK_LAYER_KHRONOS_validation");
#endif

    _context = std::make_unique<whzcore::Context>(
        nullptr, validationLayers,
        std::vector<std::string>{
            VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
            VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
            VK_KHR_SHADER_NON_SEMANTIC_INFO_EXTENSION_NAME,
        },
        std::vector<std::string>{}, VK_QUEUE_GRAPHICS_BIT, "HdWolfi Offscreen");
  }

  if (!_graphicsQueue) {
    _graphicsQueue = std::make_unique<whzcore::CommandQueueManager>(
        *_context, _context->device(), 1, 1,
        _context->physicalDevice().graphicsFamilyIndex().value(), _context->graphicsQueue(),
        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, "HdWolfi Offscreen");
  }

  if (!_colorRenderBuffer) {
    _colorRenderBuffer = std::make_unique<HdWolfiRenderBuffer>(GetColorAovPath());
  }

  if (_colorRenderBuffer->GetWidth() != kRenderWidth ||
      _colorRenderBuffer->GetHeight() != kRenderHeight ||
      _colorRenderBuffer->GetDepth() != 1 ||
      _colorRenderBuffer->GetFormat() != HdFormatUNorm8Vec4) {
    _colorRenderBuffer->Allocate(GfVec3i(kRenderWidth, kRenderHeight, 1), HdFormatUNorm8Vec4,
                                 false);
  }

  if (!_colorTexture) {
    _colorTexture = _context->createTexture(
        VK_IMAGE_TYPE_2D, kColorFormat, 0,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VkExtent3D{kRenderWidth, kRenderHeight, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        false, VK_SAMPLE_COUNT_1_BIT, "HdWolfi Color Target");
  }

  if (!_readbackBuffer) {
    _readbackBuffer = _context->createReadbackBuffer(
        kRenderWidth * kRenderHeight * kColorBytesPerPixel, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        "HdWolfi Readback Buffer");
  }

  if (!_renderPass) {
    _renderPass = std::make_shared<whzcore::RenderPass>(
        *_context, std::vector<VkFormat>{kColorFormat},
        std::vector<VkImageLayout>{VK_IMAGE_LAYOUT_UNDEFINED},
        std::vector<VkImageLayout>{VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        std::vector<VkAttachmentLoadOp>{VK_ATTACHMENT_LOAD_OP_CLEAR},
        std::vector<VkAttachmentStoreOp>{VK_ATTACHMENT_STORE_OP_STORE},
        VK_PIPELINE_BIND_POINT_GRAPHICS, std::vector<uint32_t>{}, UINT32_MAX, UINT32_MAX,
        VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, false,
        "HdWolfi Offscreen");
  }

  if (!_frameBuffer) {
    _frameBuffer = _context->createFramebuffer(_renderPass->vkRenderPass(), {_colorTexture},
                                               nullptr, nullptr,
                                               "HdWolfi Offscreen Framebuffer");
  }

  if (!_vertexShader || !_fragmentShader) {
    const std::string shaderDir = HD_WOLFI_SHADER_DIR;
    _vertexShader = _context->createShaderModule(shaderDir + "/flat_white.vert",
                                                 VK_SHADER_STAGE_VERTEX_BIT,
                                                 "HdWolfi Flat White Vertex");
    _fragmentShader = _context->createShaderModule(shaderDir + "/flat_white.frag",
                                                   VK_SHADER_STAGE_FRAGMENT_BIT,
                                                   "HdWolfi Flat White Fragment");
  }

  if (!_pipeline) {
    const VkVertexInputBindingDescription bindingDescription = {
        .binding = 0,
        .stride = sizeof(Vertex),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    const VkVertexInputAttributeDescription attributeDescription = {
        .location = 0,
        .binding = 0,
        .format = VK_FORMAT_R32G32B32_SFLOAT,
        .offset = offsetof(Vertex, position),
    };
    const VkPushConstantRange pushConstantRange = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        .offset = 0,
        .size = sizeof(PushConstants),
    };

    whzcore::Pipeline::GraphicsPipelineDescriptor descriptor;
    descriptor.vertexShader = _vertexShader;
    descriptor.fragmentShader = _fragmentShader;
    descriptor.pushConstants = {pushConstantRange};
    descriptor.colorTextureFormats = {kColorFormat};
    descriptor.viewport = VkExtent2D{kRenderWidth, kRenderHeight};
    descriptor.cullMode = VK_CULL_MODE_NONE;
    descriptor.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    descriptor.depthTestEnabled = false;
    descriptor.depthWriteEnabled = false;
    descriptor.vertexInputInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &bindingDescription,
        .vertexAttributeDescriptionCount = 1,
        .pVertexAttributeDescriptions = &attributeDescription,
    };

    _pipeline = _context->createGraphicsPipeline(descriptor, _renderPass->vkRenderPass(),
                                                 "HdWolfi Offscreen Pipeline");
  }
}

void HdWolfiRenderer::_RenderSnapshot(const HdWolfiSceneSnapshot& snapshot) {
  _EnsureOffscreenResources();

  HdWolfiRenderBuffer* colorRenderBuffer = _GetColorRenderBuffer();
  if (!colorRenderBuffer) {
    return;
  }

  _colorTexture->setImageLayout(VK_IMAGE_LAYOUT_UNDEFINED);
  colorRenderBuffer->SetConverged(false);

  std::vector<std::shared_ptr<whzcore::Buffer>> meshBuffers;
  const glm::mat4 viewProjection = _ComputeViewProjection(snapshot);

  VkCommandBuffer cmdBuffer = _graphicsQueue->getCmdBufferToBegin();

  constexpr VkClearValue clearValue = {
      .color = {
          {0.0f, 0.0f, 0.0f, 1.0f}
      }
  };
  const VkRenderPassBeginInfo renderPassInfo = {
      .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
      .renderPass = _renderPass->vkRenderPass(),
      .framebuffer = _frameBuffer->vkFramebuffer(),
      .renderArea =
          {
              .offset = {0, 0},
              .extent = {kRenderWidth, kRenderHeight},
          },
      .clearValueCount = 1,
      .pClearValues = &clearValue,
  };

  vkCmdBeginRenderPass(cmdBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
  _pipeline->bind(cmdBuffer);

  for (const auto& [path, mesh] : snapshot.meshes) {
    if (mesh.points.empty() || mesh.indices.empty()) {
      continue;
    }

    std::vector<Vertex> vertices;
    vertices.reserve(mesh.points.size());
    for (const glm::vec3& point : mesh.points) {
      vertices.push_back(Vertex{point});
    }

    const auto vertexBuffer = _context->createPersistentBuffer(
        vertices.size() * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        "HdWolfi Vertex Buffer");
    std::memcpy(vertexBuffer->map(), vertices.data(), vertices.size() * sizeof(Vertex));
    vertexBuffer->unmap();

    const auto indexBuffer = _context->createPersistentBuffer(
        mesh.indices.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        "HdWolfi Index Buffer");
    std::memcpy(indexBuffer->map(), mesh.indices.data(),
                mesh.indices.size() * sizeof(uint32_t));
    indexBuffer->unmap();

    meshBuffers.push_back(vertexBuffer);
    meshBuffers.push_back(indexBuffer);

    _pipeline->bindVertexBuffer(cmdBuffer, vertexBuffer->vkBuffer());
    _pipeline->bindIndexBuffer(cmdBuffer, indexBuffer->vkBuffer());

    const PushConstants pushConstants{viewProjection * mesh.transform};
    _pipeline->updatePushConstants(cmdBuffer, VK_SHADER_STAGE_VERTEX_BIT,
                                   sizeof(pushConstants), &pushConstants);
    vkCmdDrawIndexed(cmdBuffer, static_cast<uint32_t>(mesh.indices.size()), 1, 0, 0, 0);
  }

  vkCmdEndRenderPass(cmdBuffer);

  const VkBufferImageCopy copyRegion = {
      .bufferOffset = 0,
      .bufferRowLength = 0,
      .bufferImageHeight = 0,
      .imageSubresource =
          {
              .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
              .mipLevel = 0,
              .baseArrayLayer = 0,
              .layerCount = 1,
          },
      .imageOffset = {0, 0, 0},
      .imageExtent = {kRenderWidth, kRenderHeight, 1},
  };
  vkCmdCopyImageToBuffer(cmdBuffer, _colorTexture->vkImage(),
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, _readbackBuffer->vkBuffer(),
                         1, &copyRegion);

  _graphicsQueue->endCmdBuffer(cmdBuffer);

  const VkSubmitInfo submitInfo = {
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
      .commandBufferCount = 1,
      .pCommandBuffers = &cmdBuffer,
  };
  _graphicsQueue->submit(&submitInfo);
  _graphicsQueue->waitForAllCompletions();

  _readbackBuffer->invalidate();
  colorRenderBuffer->SetData(_readbackBuffer->map(),
                             kRenderWidth * kRenderHeight * kColorBytesPerPixel);
  _readbackBuffer->unmap();
  colorRenderBuffer->SetConverged(true);
}

HdAovDescriptor HdWolfiRenderer::_GetDefaultAovDescriptor(const TfToken& name) const {
  if (name == HdAovTokens->color) {
    return HdAovDescriptor(HdFormatUNorm8Vec4, false, VtValue(GfVec4f(0.0f, 0.0f, 0.0f, 1.0f)));
  }
  if (name == HdAovTokens->depth) {
    return HdAovDescriptor(HdFormatFloat32, false, VtValue(1.0f));
  }
  return HdAovDescriptor(HdFormatUNorm8Vec4, false, VtValue(GfVec4f(0.0f)));
}

HdWolfiRenderBuffer* HdWolfiRenderer::_GetColorRenderBuffer() const {
  return _colorRenderBuffer.get();
}

HdWolfiRenderer::LegacyRenderControl::LegacyRenderControl(HdWolfiRenderer* renderer)
    : _renderer(renderer) {}

void HdWolfiRenderer::LegacyRenderControl::Execute(const SdfPathVector&) {
  _renderer->UpdateScene();
  _renderer->_EnsureOffscreenResources();

  const HdWolfiSceneSnapshot snapshot = _renderer->_session->GetSceneSnapshot();
  _renderer->_session->BeginRender();
  _renderer->_RenderSnapshot(snapshot);
  _renderer->_session->MarkRendererSynced(snapshot.sceneVersion);
  _renderer->_session->EndRender();
}

bool HdWolfiRenderer::LegacyRenderControl::AreTasksConverged(const SdfPathVector&) const {
  const HdWolfiRenderBuffer* const renderBuffer = _renderer->_GetColorRenderBuffer();
  return renderBuffer ? renderBuffer->IsConverged() : false;
}

bool HdWolfiRenderer::LegacyRenderControl::GetTaskContextData(const TfToken& name,
                                                              VtValue* data) const {
  if (!data) {
    return false;
  }
  const auto it = _taskContext.find(name);
  if (it == _taskContext.end()) {
    return false;
  }
  *data = it->second;
  return true;
}

void HdWolfiRenderer::LegacyRenderControl::SetTaskContextData(const TfToken& name,
                                                              const VtValue& data) {
  _taskContext[name] = data;
}

HdAovDescriptor HdWolfiRenderer::LegacyRenderControl::GetDefaultAovDescriptor(
    const TfToken& name) const {
  return _renderer->_GetDefaultAovDescriptor(name);
}

HdRenderBuffer* HdWolfiRenderer::LegacyRenderControl::GetRenderBuffer(
    const SdfPath& path) const {
  if (path == HdWolfiRenderer::GetColorAovPath()) {
    return _renderer->_GetColorRenderBuffer();
  }
  return nullptr;
}

HdRenderSettingDescriptorList
HdWolfiRenderer::LegacyRenderControl::GetRenderSettingDescriptors() const {
  return _renderer->GetRenderSettingDescriptors();
}

VtValue HdWolfiRenderer::LegacyRenderControl::GetRenderSetting(const TfToken& name) const {
  return _renderer->GetRenderSetting(name);
}

void HdWolfiRenderer::LegacyRenderControl::SetRenderSetting(const TfToken& name,
                                                            VtValue const& value) {
  _renderer->SetRenderSetting(name, value);
}

HdCommandDescriptors HdWolfiRenderer::LegacyRenderControl::GetCommandDescriptors() { return {}; }

bool HdWolfiRenderer::LegacyRenderControl::InvokeCommand(TfToken const&,
                                                         const HdCommandArgs&) {
  return false;
}

bool HdWolfiRenderer::LegacyRenderControl::IsPauseSupported() const {
  return _renderer->IsPauseSupported();
}

bool HdWolfiRenderer::LegacyRenderControl::Pause() { return _renderer->Pause(); }

bool HdWolfiRenderer::LegacyRenderControl::Resume() { return _renderer->Resume(); }

bool HdWolfiRenderer::LegacyRenderControl::IsStopSupported() const {
  return _renderer->IsStopSupported();
}

bool HdWolfiRenderer::LegacyRenderControl::Stop(bool blocking) {
  return _renderer->Stop(blocking);
}

bool HdWolfiRenderer::LegacyRenderControl::Restart() { return _renderer->Restart(); }

TfToken HdWolfiRenderer::LegacyRenderControl::GetMaterialBindingPurpose() const {
  return _renderer->GetMaterialBindingPurpose();
}

TfTokenVector HdWolfiRenderer::LegacyRenderControl::GetMaterialRenderContexts() const {
  return _renderer->GetMaterialRenderContexts();
}

TfTokenVector HdWolfiRenderer::LegacyRenderControl::GetRenderSettingsNamespaces() const {
  return _renderer->GetRenderSettingsNamespaces();
}

bool HdWolfiRenderer::LegacyRenderControl::IsPrimvarFilteringNeeded() const { return false; }

TfTokenVector HdWolfiRenderer::LegacyRenderControl::GetShaderSourceTypes() const { return {}; }

bool HdWolfiRenderer::LegacyRenderControl::IsCoordSysSupported() const { return false; }

bool HdWolfiRenderer::LegacyRenderControl::RequiresStormTasks() const { return false; }

VtDictionary HdWolfiRenderer::LegacyRenderControl::GetRenderStats() {
  return _renderer->GetRenderStats();
}

SdfPath HdWolfiRenderer::LegacyRenderControl::GetRprimPathFromPrimId(int) {
  return SdfPath();
}

PXR_NAMESPACE_CLOSE_SCOPE
