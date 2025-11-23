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
#include "engine/DeferredShading.h"
#include "engine/FullScreenPass.h"
#include "engine/GLFWUtils.h"
#include "engine/GLTFLoader.h"
#include "engine/HierarchicalDepthBufferPass.h"
#include "engine/Light.h"
#include "engine/LightingPass.h"
#include "engine/RingBuffer.h"
#include "engine/SSAOPass.h"
#include "engine/ShadowPass.h"

GLFWwindow* window = nullptr;
whzengine::Camera camera(glm::vec3(-1000.f, -200.f, -200.f),
                         glm::vec3(100.f, 100.f, -200.f));

int main(int argc, char** argv) {
  void* windowHandle = initWindow(&window, &camera);

  const std::vector<std::string> instExtension = {
#ifdef USE_WIN32
      VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#elif defined(USE_X11)
      VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
#elif defined(USE_WAYLAND)
      VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
#endif
      VK_KHR_SURFACE_EXTENSION_NAME,
      VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
      VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
  };

  const std::vector<std::string> deviceExtension = {
      VK_KHR_SWAPCHAIN_EXTENSION_NAME,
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

  whzcore::Context context(
      windowHandle, validationLayers, instExtension, deviceExtension,
      VkQueueFlags(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT));

  // init swapchain
  const VkExtent2D extents =
      context.physicalDevice().surfaceCapabilities().minImageExtent;
  const VkFormat swapchainFormat = VK_FORMAT_B8G8R8A8_UNORM;

  context.createSwapchain(swapchainFormat, VK_COLORSPACE_SRGB_NONLINEAR_KHR,
                          VK_PRESENT_MODE_MAILBOX_KHR, extents);

  static const uint32_t framesInFlight =
      static_cast<uint32_t>(context.swapchain()->imageCount());

  auto cmdMgr =
      context.createGraphicsCommandQueue(framesInFlight, framesInFlight, "main command");

  UniformTransforms transform = {.model = glm::mat4(1.0f),
                                 .view = camera.viewMatrix(),
                                 .projection = camera.projectionMatrix()};

  constexpr uint32_t CAMERA_SET = 0;
  constexpr uint32_t TEXTURES_SET = 1;
  constexpr uint32_t SAMPLER_SET = 2;
  constexpr uint32_t STORAGE_BUFFER_SET = 3;

  constexpr uint32_t BINDING_0 = 0;
  constexpr uint32_t BINDING_1 = 1;
  constexpr uint32_t BINDING_2 = 2;
  constexpr uint32_t BINDING_3 = 3;
  auto emptyTexture =
      context.createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                            VkExtent3D{.width = static_cast<uint32_t>(1),
                                       .height = static_cast<uint32_t>(1),
                                       .depth = static_cast<uint32_t>(1)},
                            1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
                            VK_SAMPLE_COUNT_1_BIT, "empty texture");

  std::vector<std::shared_ptr<whzcore::Buffer>> buffers;
  std::vector<std::shared_ptr<whzcore::Texture>> textures;
  std::vector<std::shared_ptr<whzcore::Sampler>> samplers;
  samplers.emplace_back(context.createSampler(
      VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT,
      VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_REPEAT, 10.0f,
      "default sampler"));
  whzengine::RingBuffer camBuffer(framesInFlight, context, sizeof(UniformTransforms));
  whzengine::RingBuffer lightCamBuffer(framesInFlight, context,
                                       sizeof(UniformTransforms));

  uint32_t numMeshes = 0;

  std::shared_ptr<whzengine::Model> scene;
  BS::thread_pool<BS::tp::pause> pool(std::thread::hardware_concurrency() - 2);
  pool.pause();

  whzengine::CullingComputePass cullingPass;

  whzengine::DeferredShading gBuffer;
  gBuffer.init(&context, context.swapchain()->extent().width,
               context.swapchain()->extent().height);

  whzengine::ShadowPass shadowPass;
  shadowPass.init(&context);

  // whzengine::NoisePass noisePass;
  // noisePass.init(&context);

  whzengine::HierarchicalDepthBufferPass hierarchicalDepthBufferPass;
  hierarchicalDepthBufferPass.init(&context, gBuffer.depthTexture());

  whzengine::SSAOPass ssaoPass;
  ssaoPass.init(&context, gBuffer.depthTexture());

  whzengine::FullScreenPass fullscreenPass;
  fullscreenPass.init(&context, {swapchainFormat});

  whzengine::Light light;
  light.setPos(glm::vec3(-1300.f, -250.f, -500.f));
  light.setAmbientColor(glm::vec3(0.05f, 0.2f, 0.4f));
  light.setColor(glm::vec3(1.0f, 1.0f, 1.0f));
  light.initCam();
  light.cam.setEulerAngles(glm::vec3(0, 90, 0));
  light.recalculateVP();

  UniformTransforms lightCamTransform = {.model = glm::mat4(1.0f),
                                         .view = light.cam.viewMatrix(),
                                         .projection = light.cam.projectionMatrix()};

  whzengine::LightingPass lightingPass;
  lightingPass.init(&context, gBuffer.normalTexture(), gBuffer.specularTexture(),
                    gBuffer.baseColorTexture(), gBuffer.positionTexture(),
                    hierarchicalDepthBufferPass.hierarchicalDepthTexture(),
                    ssaoPass.ssaoTexture(), shadowPass.shadowDepthTexture());

  // whzengine::SSRIntersectPass ssrPass;
  // ssrPass.init(&context, &camera, gBuffer.normalTexture(), gBuffer.specularTexture(),
  //              lightingPass.texture(), gBuffer.positionTexture(),
  //              gBuffer.depthTexture(), ssaoPass.ssaoTexture(),
  //              shadowPass.shadowDepthTexture());

  auto textureToDisplay = lightingPass.texture();
  fullscreenPass.pipeline()->bindResource(0, 0, 0, {&textureToDisplay, 1}, samplers[0]);

  std::shared_ptr<whzcore::Pipeline> deferredPipeline = gBuffer.pipeline();
  std::shared_ptr<whzcore::Pipeline> shadowPipeline = shadowPass.pipeline();

  auto textureReadyCB = [&deferredPipeline, &shadowPipeline, &textures](int textureIndex,
                                                                        int modelId) {
    deferredPipeline->bindResource(TEXTURES_SET, BINDING_0, 0,
                                   {textures.begin() + textureIndex, 1}, nullptr,
                                   textureIndex);

    shadowPipeline->bindResource(TEXTURES_SET, BINDING_0, 0,
                                 {textures.begin() + textureIndex, 1}, nullptr,
                                 textureIndex);
  };

  whzengine::AsyncDataUploader dataUploader(context, textureReadyCB);

  std::function<void(int, int)> gltfTextureDataLoadedCB = [&context, &scene, &textures,
                                                           &dataUploader](int textureId,
                                                                          int modelId) {
    whzengine::AsyncDataUploader::TextureLoadTask t;
    textures[textureId] = context.createTexture(
        VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VkExtent3D{.width = static_cast<uint32_t>(scene->textures[textureId]->width),
                   .height = static_cast<uint32_t>(scene->textures[textureId]->height),
                   .depth = 1},
        1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, VK_SAMPLE_COUNT_1_BIT,
        std::to_string(textureId));
    t.texture = textures[textureId].get();
    t.data = scene->textures[textureId]->data;

    t.index = textureId;
    t.modelIndex = modelId;

    dataUploader.queueTextureUploadTasks(std::move(t));
  };

  // load model
  whzengine::GLTFLoader gltfLoader;
  {
    const auto cmdBuffer = cmdMgr.getCmdBufferToBegin();
    {
      emptyTexture->transitionImageLayout(cmdBuffer,
                                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
      samplers.emplace_back(context.createSampler(
          VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT,
          VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_REPEAT, 10.0f,
          "default sampler"));

      const auto exePath = utils::getExecutablePath();
      const auto modelDir = exePath.parent_path() / "resources/models/";
      scene = gltfLoader.load((modelDir / "Bistro.glb").string(), pool,
                              gltfTextureDataLoadedCB);
      std::cout << "Loaded GLTF model" << (modelDir / "Bistro.glb").string() << std::endl;
      gltfLoader.convertModel2SingleBuffer(context, cmdMgr, cmdBuffer, *scene.get(),
                                           buffers, samplers);
      textures.resize(scene->textures.size(), emptyTexture);
      numMeshes = scene->meshes.size();
    }
    cmdMgr.endCmdBuffer(cmdBuffer);
    const VkPipelineStageFlags flags = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const auto submitInfo =
        context.swapchain()->createSubmitInfo(&cmdBuffer, &flags, false, false);
    cmdMgr.submit(&submitInfo);
    cmdMgr.waitForCompletion();
  }

  // init pipeline
  cullingPass.init(&context, &camera, *scene.get(), buffers[3]);
  cullingPass.upload(cmdMgr);

  // noisePass.upload(cmdMgr);

  deferredPipeline->bindResource(CAMERA_SET, BINDING_0, 0, camBuffer.buffer(0), 0,
                                 sizeof(UniformTransforms),
                                 VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  deferredPipeline->bindResource(CAMERA_SET, BINDING_0, 1, camBuffer.buffer(1), 0,
                                 sizeof(UniformTransforms),
                                 VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  deferredPipeline->bindResource(CAMERA_SET, BINDING_0, 2, camBuffer.buffer(2), 0,
                                 sizeof(UniformTransforms),
                                 VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  deferredPipeline->bindResource(STORAGE_BUFFER_SET, BINDING_0, 0,
                                 {buffers[0], buffers[1], buffers[3], buffers[2]},
                                 VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
  deferredPipeline->bindResource(TEXTURES_SET, BINDING_0, 0,
                                 {textures.begin(), textures.end()});
  deferredPipeline->bindResource(SAMPLER_SET, BINDING_0, 0, {samplers.begin(), 1});

  shadowPipeline->bindResource(CAMERA_SET, BINDING_0, 0, lightCamBuffer.buffer(0), 0,
                               sizeof(UniformTransforms),
                               VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  shadowPipeline->bindResource(CAMERA_SET, BINDING_0, 1, lightCamBuffer.buffer(1), 0,
                               sizeof(UniformTransforms),
                               VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  shadowPipeline->bindResource(CAMERA_SET, BINDING_0, 2, lightCamBuffer.buffer(2), 0,
                               sizeof(UniformTransforms),
                               VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  shadowPipeline->bindResource(STORAGE_BUFFER_SET, BINDING_0, 0,
                               {buffers[0], buffers[1], buffers[3], buffers[2]},
                               VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
  shadowPipeline->bindResource(TEXTURES_SET, BINDING_0, 0,
                               {textures.begin(), textures.end()});
  shadowPipeline->bindResource(SAMPLER_SET, BINDING_0, 0, {samplers.begin(), 1});

  float r = 1.0f, g = 0.3f, b = 0.3f;
  size_t frame = 0;
  size_t previousFrame = 0;
  const std::array<VkClearValue, 2> clearValues = {
      VkClearValue{.color = {r, g, b, 0.0f}}};

  const glm::mat4 view = glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.5f});
  auto time = glfwGetTime();
  dataUploader.startProcessing();
  pool.unpause();
  gltfLoader.waitforLoaded();

  // start window loop
  static int displayMode = 4;
  while (!glfwWindowShouldClose(window)) {
    const auto now = glfwGetTime();
    const auto delta = now - time;
    if (delta > 1) {
      const auto fps = static_cast<double>(frame - previousFrame) / delta;
      std::cerr << "FPS: " << fps << std::endl;
      previousFrame = frame;
      time = now;
    }

    if (camera.isDirty()) {
      transform.view = camera.viewMatrix();
      camera.setNotDirty();
    }

    camBuffer.buffer()->copyDataToBuffer(&transform, sizeof(UniformTransforms));

    if (light.cam.isDirty()) {
      lightCamTransform.view = light.cam.viewMatrix();
      lightCamTransform.projection = light.cam.projectionMatrix();
    }
    lightCamBuffer.buffer()->copyDataToBuffer(&lightCamTransform,
                                              sizeof(UniformTransforms));

    cmdMgr.waitForCompletion();
    const auto texture = context.swapchain()->acquireImage();
    const auto index = context.swapchain()->currentImageIdx();

    auto commandBuffer = cmdMgr.getCmdBufferToBegin();

    cullingPass.cull(commandBuffer, index);
    cullingPass.addBarrierForCulledBuffers(
        commandBuffer, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
        context.physicalDevice().graphicsFamilyIndex().value(),
        context.physicalDevice().graphicsFamilyIndex().value());

    gBuffer.render(commandBuffer, index,
                   {
                       {.set = CAMERA_SET, .bindIdx = (uint32_t)index},
                       {.set = TEXTURES_SET, .bindIdx = 0},
                       {.set = SAMPLER_SET, .bindIdx = 0},
                       {.set = STORAGE_BUFFER_SET, .bindIdx = 0},
                   },
                   buffers[1]->vkBuffer(),
                   cullingPass.culledIndirectDrawBuffer()->vkBuffer(),
                   cullingPass.culledIndirectDrawCountBuffer()->vkBuffer(), numMeshes,
                   sizeof(whzengine::IndirectDrawAndMeshData));
    shadowPass.render(commandBuffer, index,
                      {
                          {.set = CAMERA_SET, .bindIdx = (uint32_t)index},
                          {.set = TEXTURES_SET, .bindIdx = 0},
                          {.set = SAMPLER_SET, .bindIdx = 0},
                          {.set = STORAGE_BUFFER_SET, .bindIdx = 0},
                      },
                      buffers[1]->vkBuffer(), buffers[3]->vkBuffer(), numMeshes,
                      sizeof(whzengine::IndirectDrawAndMeshData));
    light.cam.setNotDirty();

    // noisePass.generateNoise(commandBuffer);
    // hierarchicalDepthBufferPass.generateHierarchicalDepthBuffer(commandBuffer);

    ssaoPass.run(commandBuffer);

    lightingPass.render(commandBuffer, index, light, camera.viewMatrix(),
                        camera.projectionMatrix());

    // ssrPass.run(commandBuffer);

    fullscreenPass.render(commandBuffer, index, false);
    cmdMgr.endCmdBuffer(commandBuffer);

    const VkPipelineStageFlags flags = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const auto submitInfo = context.swapchain()->createSubmitInfo(&commandBuffer, &flags);
    cmdMgr.submit(&submitInfo);
    cmdMgr.goToNextCmdBuffer();

    context.swapchain()->present();
    glfwPollEvents();

    ++frame;

    camBuffer.nextBuffer();
    lightCamBuffer.nextBuffer();

    // Handle input (add this after glfwPollEvents())
    static bool keyPressed = false;
    if (glfwGetKey(window, GLFW_KEY_R) == GLFW_PRESS && !keyPressed) {
      displayMode = (displayMode + 1) % 4;  // cycle through 4 modes
      keyPressed = true;

      std::shared_ptr<whzcore::Texture> textureToDisplay;
      switch (displayMode) {
        case 0:
          textureToDisplay = gBuffer.normalTexture();
          break;
        case 1:
          textureToDisplay = gBuffer.baseColorTexture();
          break;
        case 2:
          textureToDisplay = gBuffer.specularTexture();
          break;
        case 3:
          textureToDisplay = gBuffer.positionTexture();
          break;
        case 4:
          textureToDisplay = lightingPass.texture();
          break;
      }
      fullscreenPass.pipeline()->bindResource(0, 0, 0, {&textureToDisplay, 1},
                                              samplers[0]);
    } else if (glfwGetKey(window, GLFW_KEY_R) == GLFW_RELEASE) {
      keyPressed = false;
    }
  }

  vkDeviceWaitIdle(context.device());

  return 0;
}
