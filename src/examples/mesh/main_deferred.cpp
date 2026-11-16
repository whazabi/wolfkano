#include <cmath>
#include <string>
#include <vector>

#include "core/Context.h"
#include "core/FrameBuffer.h"
#include "core/RenderPass.h"
#include "core/Texture.h"
#include "core/Utils.h"
#include "engine/AsyncDataUploader.h"
#include "engine/Camera.h"
#include "engine/CullingComputePass.h"
#include "engine/FullScreenPass.h"
#include "engine/GLFWUtils.h"
#include "engine/GLTFLoader.h"
#include "engine/Light.h"
#include "engine/LightingPass.h"
#include "engine/RenderModel.h"
#include "engine/Renderer.h"
#include "engine/RingBuffer.h"
#include "engine/SSAOPass.h"
#include "engine/ShadowPass.h"

GLFWwindow* window = nullptr;
whzengine::Camera camera(glm::vec3(-1000.f, -200.f, -200.f),
                         glm::vec3(100.f, 100.f, -200.f));

int main(int argc, char** argv) {
  whzengine::Light light;
  light.setPos(glm::vec3(-1300.f, -250.f, -500.f));
  light.setAmbientColor(glm::vec3(0.05f, 0.2f, 0.4f) * 0.6f);
  light.setColor(glm::vec3(5.0f, 5.0f, 5.0f));
  light.initCam();
  light.cam.setEulerAngles(glm::vec3(0, 90, 0));
  light.recalculateVP();

  void* windowHandle = initWindow(&window, &camera, &light);

  const std::vector<std::string> instExtension = {
#ifdef USE_WIN32
      VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#elif defined(USE_X11)
      VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
#elif defined(USE_WAYLAND)
      VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
#endif
      VK_KHR_SURFACE_EXTENSION_NAME,
      VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME,
      VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME,
      VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
      VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
  };

  const std::vector<std::string> deviceExtension = {
      VK_KHR_SWAPCHAIN_EXTENSION_NAME,
      VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME,
      VK_EXT_MEMORY_BUDGET_EXTENSION_NAME,
  };

  std::vector<std::string> validationLayers;
#ifdef _DEBUG
  validationLayers.push_back("VK_LAYER_KHRONOS_validation");
#endif

  whzcore::Context::enableDefaultFeatures();
  whzcore::Context::enableIndirectRenderingFeature();
  whzcore::Context::enableSynchronization2Feature();
  whzcore::Context::enableBufferDeviceAddressFeature();
  whzcore::Context::enableSwapchainMaintenance1Feature();

  whzcore::Context context(
      windowHandle, validationLayers, instExtension, deviceExtension,
      VkQueueFlags(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT),
      "", getWindowDisplay());

  // init swapchain
  const VkExtent2D extents =
      getSwapchainExtent(window, context.physicalDevice().surfaceCapabilities());
  const VkFormat swapchainFormat = VK_FORMAT_B8G8R8A8_UNORM;

  context.createSwapchain(swapchainFormat, VK_COLORSPACE_SRGB_NONLINEAR_KHR,
                          VK_PRESENT_MODE_MAILBOX_KHR, extents);

  auto cmdMgr = context.createGraphicsCommandQueue(1, 1, "shared deferred engine");
  // The application supplies only device ownership, scene data, frame inputs and
  // presentation.
  auto borrowedContext = std::shared_ptr<whzcore::Context>(&context, [](auto*) {});
  whzengine::RendererCreateInfo info;
  info.context = borrowedContext;
  info.shaderDirectory =
      (utils::getExecutablePath().parent_path() / "resources" / "engine-shaders")
          .string();
  info.frameSlots = 1;
  info.submitImmediate = [&](const std::function<void(VkCommandBuffer)>& record) {
    auto cmd = cmdMgr.getCmdBufferToBegin();
    record(cmd);
    cmdMgr.endCmdBuffer(cmd);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    cmdMgr.submit(&submit);
    cmdMgr.waitForCompletion();
  };
  whzengine::Renderer renderer(info);
  whzengine::GLTFLoader loader;
  auto model = loader.load(argc > 1 ? argv[1]
                                    : (utils::getExecutablePath().parent_path() /
                                       "resources/models/Bistro.glb")
                                          .string());
  if (!model) return 1;
  auto scene = whzengine::MakeRenderScene(model);
  whzengine::RenderLight sun;
  sun.type = whzengine::RenderLight::Spot;
  sun.transform = glm::inverse(light.cam.viewMatrix());
  sun.shadowViewProjection = light.VP;
  sun.color = glm::vec3(light.color);
  sun.ambientColor = glm::vec3(light.ambientColor);
  scene.lights["main"] = sun;
  renderer.Sync(scene, whzengine::MakeImageProvider(model));
  std::array<std::shared_ptr<whzcore::Texture>, 3> attachments;
  for (int i = 0; i < 3; ++i)
    attachments[i] = context.createTexture(
        VK_IMAGE_TYPE_2D, i ? VK_FORMAT_R32_SINT : VK_FORMAT_D32_SFLOAT, 0,
        (i ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
           : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) |
            VK_IMAGE_USAGE_SAMPLED_BIT,
        {extents.width, extents.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  whzengine::FrameRequest frame;
  frame.enableSSAO = frame.enableShadows = true;
  for (const auto& [key, mesh] : scene.meshes) frame.visibleMeshes.insert(key);
  while (!glfwWindowShouldClose(window)) {
    if (light.cam.isDirty()) {
      auto& source = scene.lights.at("main");
      source.transform = glm::inverse(light.cam.viewMatrix());
      light.recalculateVP();
      source.shadowViewProjection = light.VP;
      source.color = glm::vec3(light.color);
      source.ambientColor = glm::vec3(light.ambientColor);
      ++scene.lightingVersion;
      ++scene.sceneVersion;
      renderer.Sync(scene, whzengine::MakeImageProvider(model));
      light.cam.setNotDirty();
    }
    cmdMgr.waitForCompletion();
    auto color = context.swapchain()->acquireImage();
    auto cmd = cmdMgr.getCmdBufferToBegin();
    frame.view = camera.viewMatrix();
    frame.projection = camera.projectionMatrix();
    frame.camera = glm::vec3(glm::inverse(camera.viewMatrix())[3]);
    auto describe = [](auto& texture) {
      auto extent = texture->vkExtents();
      return whzengine::ExternalImageDesc{texture->vkImage(),
                                          texture->vkImageView(),
                                          texture->vkFormat(),
                                          {extent.width, extent.height},
                                          texture->vkLayout()};
    };
    frame.outputs[0] = describe(color);
    for (int i = 0; i < 3; ++i) frame.outputs[i + 1] = describe(attachments[i]);
    for (int i = 0; i < 4; ++i) {
      auto layout = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                           : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      whzengine::TransitionExternalImage(context, cmd, frame.outputs[i], layout);
      frame.outputs[i].layout = layout;
    }
    auto result = renderer.Record(cmd, frame, 0);
    auto output = frame.outputs[0];
    output.layout = result.layouts[0];
    whzengine::TransitionExternalImage(context, cmd, output,
                                       VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    color->setImageLayout(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    for (int i = 0; i < 3; ++i) attachments[i]->setImageLayout(result.layouts[i + 1]);
    cmdMgr.endCmdBuffer(cmd);
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    auto submit = context.swapchain()->createSubmitInfo(&cmd, &stage);
    cmdMgr.submit(&submit);
    cmdMgr.waitForCompletion();
    context.swapchain()->present();
    glfwPollEvents();
  }
  context.vk().vkDeviceWaitIdle(context.device());
  return 0;
}
