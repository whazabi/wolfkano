#include <cmath>
#include <string>
#include <vector>

#include "core/Context.h"
#include "core/FrameBuffer.h"
#include "core/RenderPass.h"
#include "core/Texture.h"
#include "engine/AsyncDataUploader.h"
#include "engine/Camera.h"
#include "engine/GLFWUtils.h"
#include "engine/GLTFLoader.h"
#include "engine/RingBuffer.h"

std::filesystem::path getExecutablePath() {
#if defined(_WIN32)
  char path[MAX_PATH];
  GetModuleFileNameA(NULL, path, MAX_PATH);
  return std::filesystem::path(path);
#elif defined(__linux__)
  char result[PATH_MAX];
  ssize_t count = readlink("/proc/self/exe", result, PATH_MAX);
  return std::filesystem::path(std::string(result, (count > 0) ? count : 0));
#elif defined(__APPLE__)
  char path[PATH_MAX];
  uint32_t size = sizeof(path);
  if (_NSGetExecutablePath(path, &size) == 0) return std::filesystem::path(path);
  return std::filesystem::path();
#else
  return std::filesystem::path();
#endif
}

GLFWwindow* window = nullptr;
whzengine::Camera camera(glm::vec3(-9.f, 2.f, 2.f));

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
#if defined(VK_EXT_fragment_density_map)
      VK_EXT_FRAGMENT_DENSITY_MAP_EXTENSION_NAME,
#endif
  };

  std::vector<std::string> validationLayers;
#ifdef _DEBUG
  validationLayers.push_back("VK_LAYER_KHRONOS_validation");
#endif

  whzcore::Context::enableDefaultFeatures();
  whzcore::Context::enableIndirectRenderingFeature();
  whzcore::Context::enableSynchronization2Feature();
  whzcore::Context::enableBufferDeviceAddressFeature();
  whzcore::Context::enableFragmentDensityMapFeatures();

  whzcore::Context context(windowHandle, validationLayers, instExtension, deviceExtension,
                           VkQueueFlags(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_TRANSFER_BIT));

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
  whzengine::RingBuffer camBuffer(framesInFlight, context, sizeof(UniformTransforms));

  uint32_t numMeshes = 0;

  std::shared_ptr<whzengine::Model> scene;
  BS::thread_pool<BS::tp::pause> pool(30);  // std::thread::hardware_concurrency() - 2);
  pool.pause();

  std::shared_ptr<whzcore::Pipeline> pipeline;

  auto textureReadyCB = [&pipeline, &textures](int textureIndex, int modelId) {
    pipeline->bindResource(TEXTURES_SET, BINDING_0, 0,
                           {textures.begin() + textureIndex, 1}, nullptr, textureIndex);
  };

  whzengine::AsyncDataUploader dataUploader(context, textureReadyCB);

  std::function<void(int, int)> gltfTextureDataLoadedCB = [&context, &scene, &textures,
                                                           &dataUploader](int textureId,
                                                                          int modelId) {
    std::cout << "BLUBBCB: " << textureId << " " << scene->textures[textureId]->width
              << std::endl;
    std::cout << "BLUBBCB: " << textureId << " " << scene->textures[textureId]->height
              << std::endl;
    std::cout << "BLUBBCB: " << scene->textures[textureId]->width << std::endl;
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
    std::cout << "BLUBBCB\n";
    t.texture = textures[textureId].get();
    std::cout << "BLUBBCB\n";
    t.data = scene->textures[textureId]->data;
    std::cout << "BLUBBCB\n";
    t.index = textureId;
    std::cout << "BLUBBCB\n";
    t.modelIndex = modelId;
    std::cout << "BLUBB Uploading texture " << textureId << " for model " << modelId
              << std::endl;
    dataUploader.queueTextureUploadTasks(std::move(t));
  };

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

      const auto exePath = getExecutablePath();
      const auto modelDir = exePath.parent_path() / "resources/models/";
      scene = gltfLoader.load((modelDir / "Bistro.glb").string(), pool,
                              gltfTextureDataLoadedCB);
      std::cout << "Loaded GLTF model" << (modelDir / "Bistro.glb").string() << std::endl;
      gltfLoader.convertModel2SingleBuffer(context, cmdMgr, cmdBuffer, *scene.get(),
                                           buffers, samplers);
      textures.resize(scene->textures.size(), emptyTexture);
      std::cout << "BLUBB: textures size: " << textures.size() << std::endl;
      numMeshes = scene->meshes.size();
    }
    cmdMgr.endCmdBuffer(cmdBuffer);
    VkPipelineStageFlags flags = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const auto submitInfo =
        context.swapchain()->createSubmitInfo(&cmdBuffer, &flags, false, false);
    cmdMgr.submit(&submitInfo);
    cmdMgr.waitForCompletion();
  }

  auto depthTexture =
      context.createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, 0,
                            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                            {
                                .width = context.swapchain()->extent().width,
                                .height = context.swapchain()->extent().height,
                                .depth = 1,
                            },
                            1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
                            VK_SAMPLE_COUNT_1_BIT, "depth buffer");

  const auto deviceExtensions = context.physicalDevice().enabledExtensions();

  // Dynamic foveation
  std::shared_ptr<whzcore::Texture> fragmentDensityMap;
#if defined(VK_EXT_fragment_density_map)
  if (std::find(deviceExtensions.begin(), deviceExtensions.end(),
                std::string(VK_EXT_FRAGMENT_DENSITY_MAP_EXTENSION_NAME)) !=
      deviceExtensions.end()) {
    const glm::vec2 mapSize =
        glm::vec2(std::ceil(context.swapchain()->extent().width /
                            context.physicalDevice()
                                .fragmentDensityMapProperties()
                                .minFragmentDensityTexelSize.width),
                  std::ceil(context.swapchain()->extent().height /
                            context.physicalDevice()
                                .fragmentDensityMapProperties()
                                .minFragmentDensityTexelSize.height));
    // create density map
    fragmentDensityMap = std::make_shared<whzcore::Texture>(
        context, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8_UNORM,
        static_cast<VkImageCreateFlags>(0), VK_IMAGE_USAGE_FRAGMENT_DENSITY_MAP_BIT_EXT,
        VkExtent3D{static_cast<uint32_t>(mapSize.x), static_cast<uint32_t>(mapSize.y), 1},
        1, 2, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT,
        "fragment density map");

    // One layer. pre-filled with half-density (128)
    std::vector<uint8_t> fdmData(mapSize.x * mapSize.y * 2, 128);
    constexpr uint16_t high_res_radius = 8;
    const glm::vec2 center = mapSize / 2.0f;
    for (uint32_t x = 0; x < mapSize.x; ++x) {
      for (uint32_t y = 0; y < mapSize.y; ++y) {
        const float length = glm::length(glm::vec2(x, y) - center);
        if (length < high_res_radius) {
          const uint32_t index = (y * mapSize.x * 2) + x * 2;
          fdmData[index] = 255;  // full density
        }
      }
    }
    {
      // Upload FDM data
      auto textureUploadBuffer = context.createStagingBuffer(
          fragmentDensityMap->vkDeviceSize(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
          "FDM data upload buffer");

      const auto cmdBuffer = cmdMgr.getCmdBufferToBegin();
      fragmentDensityMap->uploadOnly(cmdBuffer, textureUploadBuffer.get(), fdmData.data(),
                                     0);
      fragmentDensityMap->uploadOnly(cmdBuffer, textureUploadBuffer.get(), fdmData.data(),
                                     1);
      fragmentDensityMap->transitionImageLayout(
          cmdBuffer, VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT);
      cmdMgr.disposeWhenSubmitCompletes(std::move(textureUploadBuffer));
      cmdMgr.endCmdBuffer(cmdBuffer);

      const VkPipelineStageFlags flags = VK_PIPELINE_STAGE_TRANSFER_BIT;
      const auto submitInfo =
          context.swapchain()->createSubmitInfo(&cmdBuffer, &flags, false, false);
      cmdMgr.submit(&submitInfo);
      cmdMgr.waitForCompletion();
    }
  }
#endif
  const auto exePath = getExecutablePath();
  const auto shaderDir = exePath.parent_path() / "resources/shaders/";
  const auto vertexShader = context.createShaderModule(
      (shaderDir / "indirect.vert").string(), VK_SHADER_STAGE_VERTEX_BIT, "main vertex");
  const auto fragmentShader =
      context.createShaderModule((shaderDir / "indirect.frag").string(),
                                 VK_SHADER_STAGE_FRAGMENT_BIT, "main fragment");
  const std::vector<whzcore::Pipeline::SetDescriptor> setLayout = {
      {
          .set = CAMERA_SET,  // set number
          .bindings = {VkDescriptorSetLayoutBinding(
              0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
              VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT)},
      },
      {
          .set = TEXTURES_SET,  // set number
          .bindings =
              {
                  VkDescriptorSetLayoutBinding(
                      0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000,
                      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT),
              },
      },
      {
          .set = SAMPLER_SET,  // set number
          .bindings =
              {
                  VkDescriptorSetLayoutBinding(
                      0, VK_DESCRIPTOR_TYPE_SAMPLER, 1000,
                      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT),
              },
      },
      {
          .set = STORAGE_BUFFER_SET,  // for vertices, indices, indirect, material
          .bindings = {VkDescriptorSetLayoutBinding(
              0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4,
              VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT)},
      }};

  const whzcore::Pipeline::GraphicsPipelineDescriptor gpDesc = {
      .sets = setLayout,
      .vertexShader = vertexShader,
      .fragmentShader = fragmentShader,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                        VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE},
      .colorTextureFormats = {swapchainFormat},
      .depthTextureFormat = depthTexture->vkFormat(),
      .sampleCount = VK_SAMPLE_COUNT_1_BIT,
      .cullMode = VK_CULL_MODE_NONE,
      .viewport = context.swapchain()->extent(),
      .depthTestEnabled = true,
      .depthWriteEnabled = true,
      .depthCompareOp = VK_COMPARE_OP_LESS,
  };

  std::vector<std::unique_ptr<whzcore::FrameBuffer>> framebuffers(
      context.swapchain()->imageCount());
  std::shared_ptr<whzcore::RenderPass> renderPass = context.createRenderPass(
      {context.swapchain()->texture(0), depthTexture},
      {VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_CLEAR},
      {VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_STORE_OP_DONT_CARE},
      {VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL},
      VK_PIPELINE_BIND_POINT_GRAPHICS, {}, "swapchain render pass");

  for (size_t idx = 0; idx < framesInFlight; ++idx) {
    framebuffers[idx] = context.createFramebuffer(
        renderPass->vkRenderPass(), {context.swapchain()->texture(idx), depthTexture},
        nullptr, nullptr, "swapchain framebuffer " + std::to_string(framebuffers.size()));
  }

  pipeline = context.createGraphicsPipeline(gpDesc, renderPass->vkRenderPass(), "main");
  pipeline->allocateDescriptors({
      {.set = CAMERA_SET, .count = 3},
      {.set = TEXTURES_SET, .count = 1},
      {.set = SAMPLER_SET, .count = 1},
      {.set = STORAGE_BUFFER_SET, .count = 1},
  });

  pipeline->bindResource(CAMERA_SET, BINDING_0, 0, camBuffer.buffer(0), 0,
                         sizeof(UniformTransforms), VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  pipeline->bindResource(CAMERA_SET, BINDING_0, 1, camBuffer.buffer(1), 0,
                         sizeof(UniformTransforms), VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  pipeline->bindResource(CAMERA_SET, BINDING_0, 2, camBuffer.buffer(2), 0,
                         sizeof(UniformTransforms), VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  pipeline->bindResource(STORAGE_BUFFER_SET, BINDING_0, 0,
                         {buffers[0], buffers[1], buffers[3], buffers[2]},
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
  pipeline->bindResource(TEXTURES_SET, BINDING_0, 0, {textures.begin(), textures.end()});
  pipeline->bindResource(SAMPLER_SET, BINDING_0, 0, {samplers.begin(), 1});

  float r = 0.6f, g = 0.6f, b = 1.0f;
  size_t frame = 0;
  size_t previousFrame = 0;
  const std::array<VkClearValue, 2> clearValues = {VkClearValue{.color = {r, g, b, 0.0f}},
                                                   VkClearValue{.depthStencil = {1.0f}}};

  const glm::mat4 view = glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.5f});
  auto time = glfwGetTime();
  std::cout << "BLUBB\n";
  dataUploader.startProcessing();
  std::cout << "BLUBB\n";
  pool.unpause();
  std::cout << "BLUBB\n";
  gltfLoader.waitforLoaded();
  std::cout << "BLUBB\n";
  while (!glfwWindowShouldClose(window)) {
    const auto now = glfwGetTime();
    const auto delta = now - time;
    if (delta > 1) {
      const auto fps = static_cast<double>(frame - previousFrame) / delta;
      std::cerr << "FPS: " << fps << std::endl;
      previousFrame = frame;
      time = now;
    }
    const auto texture = context.swapchain()->acquireImage();
    const auto index = context.swapchain()->currentImageIdx();

    auto commandBuffer = cmdMgr.getCmdBufferToBegin();
    const VkRenderPassBeginInfo renderpassInfo = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = renderPass->vkRenderPass(),
        .framebuffer = framebuffers[index]->vkFramebuffer(),
        .renderArea = {.offset =
                           {
                               0,
                               0,
                           },
                       .extent =
                           {
                               .width = texture->vkExtents().width,
                               .height = texture->vkExtents().height,
                           }},
        .clearValueCount = static_cast<uint32_t>(clearValues.size()),
        .pClearValues = clearValues.data(),
    };

    vkCmdBeginRenderPass(commandBuffer, &renderpassInfo, VK_SUBPASS_CONTENTS_INLINE);

    const VkViewport viewport = {
        .x = 0.0f,
        .y = static_cast<float>(context.swapchain()->extent().height),
        .width = static_cast<float>(context.swapchain()->extent().width),
        .height = -static_cast<float>(context.swapchain()->extent().height),
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    const VkRect2D scissor = {
        .offset =
            {
                0,
                0,
            },
        .extent = context.swapchain()->extent(),
    };
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
    vkCmdSetDepthTestEnable(commandBuffer, VK_TRUE);

    pipeline->bind(commandBuffer);

    if (camera.isDirty()) {
      transform.view = camera.viewMatrix();
      camera.setNotDirty();
    }
    camBuffer.buffer()->copyDataToBuffer(&transform, sizeof(UniformTransforms));

    pipeline->bindDescriptorSets(commandBuffer,
                                 {{.set = CAMERA_SET, .bindIdx = (uint32_t)index},
                                  {.set = TEXTURES_SET, .bindIdx = 0},
                                  {.set = SAMPLER_SET, .bindIdx = 0},
                                  {.set = STORAGE_BUFFER_SET, .bindIdx = 0}});
    pipeline->updateDescriptorSets();
    vkCmdBindIndexBuffer(commandBuffer, buffers[1]->vkBuffer(), 0, VK_INDEX_TYPE_UINT32);

    vkCmdDrawIndexedIndirect(commandBuffer, buffers[3]->vkBuffer(), 0, numMeshes,
                             sizeof(whzengine::IndirectDrawAndMeshData));

    vkCmdEndRenderPass(commandBuffer);

    cmdMgr.endCmdBuffer(commandBuffer);

    const VkPipelineStageFlags flags = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const auto submitInfo = context.swapchain()->createSubmitInfo(&commandBuffer, &flags);
    cmdMgr.submit(&submitInfo);
    cmdMgr.goToNextCmdBuffer();

    context.swapchain()->present();
    glfwPollEvents();

    ++frame;

    camBuffer.nextBuffer();
  }

  vkDeviceWaitIdle(context.device());

  return 0;
}