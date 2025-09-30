#include <string>
#include <vector>

#include "core/Context.h"
#include "core/DynamicRendering.h"
#include "core/RenderPass.h"
#include "core/Texture.h"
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
  };

  std::vector<std::string> validationLayers;
#ifdef _DEBUG
  validationLayers.push_back("VK_LAYER_KHRONOS_validation");
#endif

  whzcore::Context::enableDefaultFeatures();
  whzcore::Context::enableBufferDeviceAddressFeature();
  whzcore::Context::enableDynamicRenderingFeature();

  whzcore::Context context(windowHandle, validationLayers, instExtension, deviceExtension,
                           0);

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

  std::vector<std::shared_ptr<whzcore::Buffer>> buffers;
  std::vector<std::shared_ptr<whzcore::Texture>> textures;
  std::vector<std::shared_ptr<whzcore::Sampler>> samplers;

  whzengine::RingBuffer camBuffer(framesInFlight, context, sizeof(UniformTransforms));

  uint32_t numMeshes = 0;
  std::shared_ptr<whzengine::Model> scene;

  const auto cmdBuffer = cmdMgr.getCmdBufferToBegin();

  samplers.emplace_back(context.createSampler(
      VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT,
      VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_REPEAT, 10.0f,
      "default sampler"));

  whzengine::GLTFLoader gltfLoader;
  const auto exePath = getExecutablePath();
  const auto modelPath =
      //   exePath.parent_path() /
      //   "resources/models/black_dragon_with_idle_animation.glb";
      exePath.parent_path() / "resources/models/Bistro.glb";
  scene = gltfLoader.load(modelPath.string());
  std::cout << "Loaded GLTF model" << modelPath.string() << std::endl;
  gltfLoader.convert1MeshPerBuffer(context, cmdMgr, cmdBuffer, *scene.get(), buffers,
                                   textures, samplers);

  if (textures.size() == 0) {
    textures.push_back(context.createTexture(
        VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VkExtent3D{
            .width = 1,
            .height = 1,
            .depth = 1,
        },
        1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false, VK_SAMPLE_COUNT_1_BIT,
        "Default Texture"));
  }
  numMeshes = buffers.size() >> 1;

  cmdMgr.endCmdBuffer(cmdBuffer);
  const VkPipelineStageFlags flags = VK_PIPELINE_STAGE_TRANSFER_BIT;
  const auto submitInfo =
      context.swapchain()->createSubmitInfo(&cmdBuffer, &flags, false, false);
  cmdMgr.submit(&submitInfo);
  cmdMgr.waitForCompletion();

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
  const auto shaderDir = exePath.parent_path() / "resources/shaders/";
  constexpr uint32_t CAMERA_SET = 0;
  constexpr uint32_t TEXTURES_AND_SAMPLER_SET = 1;
  constexpr uint32_t BINDING_0 = 0;
  constexpr uint32_t BINDING_1 = 1;
  const auto vertexShader = context.createShaderModule(
      (shaderDir / "bindfull.vert").string(), VK_SHADER_STAGE_VERTEX_BIT, "main vertex");
  const auto fragmentShader =
      context.createShaderModule((shaderDir / "bindfull.frag").string(),
                                 VK_SHADER_STAGE_FRAGMENT_BIT, "main fragment");

  const std::vector<whzcore::Pipeline::SetDescriptor> setLayout = {
      {
          .set = CAMERA_SET,  // set number
          .bindings = {VkDescriptorSetLayoutBinding(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                                    1, VK_SHADER_STAGE_VERTEX_BIT)},
      },
      {
          .set = TEXTURES_AND_SAMPLER_SET,  // set number
          .bindings = {VkDescriptorSetLayoutBinding(0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                                    1, VK_SHADER_STAGE_FRAGMENT_BIT),
                       VkDescriptorSetLayoutBinding(1, VK_DESCRIPTOR_TYPE_SAMPLER, 1,
                                                    VK_SHADER_STAGE_FRAGMENT_BIT)},
      }};

  const VkVertexInputBindingDescription bindingDesc = {
      .binding = 0,
      .stride = sizeof(whzengine::Vertex),
      .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
  };

  const std::vector<std::pair<VkFormat, size_t>> vertexInputAttributes = {
      {VK_FORMAT_R32G32B32_SFLOAT, offsetof(whzengine::Vertex, position)},
      {VK_FORMAT_R32G32B32_SFLOAT, offsetof(whzengine::Vertex, normal)},
      {VK_FORMAT_R32G32B32_SFLOAT, offsetof(whzengine::Vertex, tangent)},
      {VK_FORMAT_R32G32_SFLOAT, offsetof(whzengine::Vertex, texCoord)},
      {VK_FORMAT_R32G32_SFLOAT, offsetof(whzengine::Vertex, texCoord1)},
      {VK_FORMAT_R32_SINT, offsetof(whzengine::Vertex, material)}};

  std::vector<VkVertexInputAttributeDescription> vertexInputAttrDescs;
  for (uint32_t i = 0; i < vertexInputAttributes.size(); ++i) {
    auto [format, offset] = vertexInputAttributes[i];
    vertexInputAttrDescs.push_back(VkVertexInputAttributeDescription{
        .location = i,
        .binding = 0,
        .format = format,
        .offset = static_cast<uint32_t>(offset),
    });
  }

  uint32_t noTextureSpecialization = 0;

  const std::vector<VkSpecializationMapEntry> specializationMapEntries = {
      {.constantID = 0, .offset = 0, .size = sizeof(noTextureSpecialization)},
  };

  const whzcore::Pipeline::GraphicsPipelineDescriptor gpDesc = {
      .sets = setLayout,
      .vertexShader = vertexShader,
      .fragmentShader = fragmentShader,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                        VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE},
      .useDynamicRendering = true,
      .colorTextureFormats = {swapchainFormat},
      .depthTextureFormat = depthTexture->vkFormat(),
      .sampleCount = VK_SAMPLE_COUNT_1_BIT,
      .cullMode = VK_CULL_MODE_NONE,
      .viewport = context.swapchain()->extent(),
      .depthTestEnabled = true,
      .depthWriteEnabled = true,
      .depthCompareOp = VK_COMPARE_OP_LESS,
      .vertexInputInfo =
          {
              .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
              .vertexBindingDescriptionCount = 1u,
              .pVertexBindingDescriptions = &bindingDesc,
              .vertexAttributeDescriptionCount =
                  static_cast<uint32_t>(vertexInputAttrDescs.size()),
              .pVertexAttributeDescriptions = vertexInputAttrDescs.data(),
          },
      .fragmentSpecConstants = specializationMapEntries,
      .fragmentSpecializationData = &noTextureSpecialization};

  auto pipelineWithTexture = context.createGraphicsPipeline(
      gpDesc, VK_NULL_HANDLE, "Pipeline With BaseColorTexture");
  noTextureSpecialization = 1;
  auto pipelineWithoutTexture = context.createGraphicsPipeline(
      gpDesc, VK_NULL_HANDLE, "Pipeline Without BaseColorTexture");

  pipelineWithTexture->allocateDescriptors({
      {.set = CAMERA_SET, .count = 3},
      {.set = TEXTURES_AND_SAMPLER_SET,
       .count = static_cast<uint32_t>(textures.size()) + 1},
  });

  pipelineWithoutTexture->allocateDescriptors({
      {.set = CAMERA_SET, .count = 3},
      {.set = TEXTURES_AND_SAMPLER_SET, .count = 1},
  });

  pipelineWithTexture->bindResource(CAMERA_SET, BINDING_0, 0, camBuffer.buffer(0), 0,
                                    sizeof(UniformTransforms),
                                    VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  pipelineWithTexture->bindResource(CAMERA_SET, BINDING_0, 1, camBuffer.buffer(1), 0,
                                    sizeof(UniformTransforms),
                                    VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  pipelineWithTexture->bindResource(CAMERA_SET, BINDING_0, 2, camBuffer.buffer(2), 0,
                                    sizeof(UniformTransforms),
                                    VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);

  pipelineWithoutTexture->bindResource(CAMERA_SET, BINDING_0, 0, camBuffer.buffer(0), 0,
                                       sizeof(UniformTransforms),
                                       VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  pipelineWithoutTexture->bindResource(CAMERA_SET, BINDING_0, 1, camBuffer.buffer(1), 0,
                                       sizeof(UniformTransforms),
                                       VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  pipelineWithoutTexture->bindResource(CAMERA_SET, BINDING_0, 2, camBuffer.buffer(2), 0,
                                       sizeof(UniformTransforms),
                                       VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);

  pipelineWithoutTexture->bindResource(TEXTURES_AND_SAMPLER_SET, BINDING_0, 0,
                                       {textures.begin(), 1});
  pipelineWithoutTexture->bindResource(TEXTURES_AND_SAMPLER_SET, BINDING_1, 0,
                                       {samplers.begin(), 1});

  for (uint32_t i = 0; i < textures.size(); ++i) {
    pipelineWithTexture->bindResource(TEXTURES_AND_SAMPLER_SET, BINDING_0, i,
                                      {textures.begin() + i, 1});
    pipelineWithTexture->bindResource(TEXTURES_AND_SAMPLER_SET, BINDING_1, i,
                                      {samplers.begin(), 1});
  }

  float r = 0.6f, g = 0.6f, b = 1.0f;
  size_t frame = 0;
  size_t previousFrame = 0;
  const std::array<VkClearValue, 2> clearValues = {VkClearValue{.color = {r, g, b, 0.0f}},
                                                   VkClearValue{.depthStencil = {1.0f}}};

  const glm::mat4 view = glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.5f});
  auto time = glfwGetTime();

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

    const whzcore::DynamicRendering::AttachmentDescription colorAttachmentDesc{
        .imageView = texture->vkImageView(),
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .resolveModeFlagBits = VK_RESOLVE_MODE_NONE,
        .resolveImageView = VK_NULL_HANDLE,
        .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = clearValues[0]};

    const whzcore::DynamicRendering::AttachmentDescription depthAttachmentDesc{
        .imageView = depthTexture->vkImageView(),
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .resolveModeFlagBits = VK_RESOLVE_MODE_NONE,
        .resolveImageView = VK_NULL_HANDLE,
        .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .clearValue = clearValues[1]};

    auto commandBuffer = cmdMgr.getCmdBufferToBegin();

    whzcore::DynamicRendering::beginRenderingCmd(
        commandBuffer, texture->vkImage(), 0,
        {{0, 0}, {texture->vkExtents().width, texture->vkExtents().height}}, 1, 0,
        {colorAttachmentDesc}, &depthAttachmentDesc, nullptr);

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
        .offset = {0, 0},
        .extent = context.swapchain()->extent(),
    };
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
    vkCmdSetDepthTestEnable(commandBuffer, VK_TRUE);

    if (camera.isDirty()) {
      transform.view = camera.viewMatrix();
      camera.setNotDirty();
    }
    camBuffer.buffer()->copyDataToBuffer(&transform, sizeof(UniformTransforms));

    for (uint32_t meshId = 0; meshId < numMeshes; ++meshId) {
      whzengine::Material mat;
      if (scene->meshes[meshId].material != -1) {
        mat = scene->materials[scene->meshes[meshId].material];
      }

      auto pipeline = pipelineWithTexture;

      if (mat.baseColorTextureId == -1) {
        pipeline = pipelineWithoutTexture;
      }

      auto vertexBufferIdx = meshId * 2;
      auto indexBufferIdx = meshId * 2 + 1;

      pipeline->bind(commandBuffer);
      pipeline->bindVertexBuffer(commandBuffer, buffers[vertexBufferIdx]->vkBuffer());
      pipeline->bindIndexBuffer(commandBuffer, buffers[indexBufferIdx]->vkBuffer());
      pipeline->bindDescriptorSets(
          commandBuffer,
          {
              {.set = CAMERA_SET, .bindIdx = static_cast<uint32_t>(index)},
              {.set = TEXTURES_AND_SAMPLER_SET,
               .bindIdx = static_cast<uint32_t>(
                   mat.baseColorTextureId == -1 ? 0 : mat.baseColorTextureId)},
          });

      const auto vertexCount = buffers[indexBufferIdx]->size() / sizeof(uint32_t);

      vkCmdDrawIndexed(commandBuffer, vertexCount, 1, 0, 0, 0);
    }

    whzcore::DynamicRendering::endRenderingCmd(commandBuffer, texture->vkImage());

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