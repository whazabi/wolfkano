#include <cmath>
#include <string>
#include <vector>

#include "MeshUpload.h"
#include "core/Context.h"
#include "core/FrameBuffer.h"
#include "core/RenderPass.h"
#include "core/Texture.h"
#include "core/Utils.h"
#include "engine/AsyncDataUploader.h"
#include "engine/Camera.h"
#include "engine/Depth.h"
#include "engine/CullingComputePass.h"
#include "engine/GLFWUtils.h"
#include "engine/RingBuffer.h"

GLFWwindow* window = nullptr;
whzengine::Camera camera(glm::vec3(-1300.f, -250.f, -200.f),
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
      VkQueueFlags(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT),
      "", getWindowDisplay());

  const VkExtent2D extents =
      getSwapchainExtent(window, context.physicalDevice().surfaceCapabilities());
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

  std::optional<whzengine::GLTFScene> asset;
  BS::thread_pool<BS::tp::pause> pool(std::thread::hardware_concurrency() - 2);

  std::shared_ptr<whzcore::Pipeline> pipeline;

  whzengine::CullingComputePass cullingPass;

  auto textureReadyCB = [&pipeline, &textures](int textureIndex, int modelId) {
    pipeline->bindResource(TEXTURES_SET, BINDING_0, 0,
                           {textures.begin() + textureIndex, 1}, nullptr, textureIndex);
  };

  whzengine::AsyncDataUploader dataUploader(context, textureReadyCB);

  std::vector<whzengine::CullingComputePass::MeshBBoxBuffer> bounds;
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
      asset = gltfLoader.loadForRendering((modelDir / "Bistro.glb").string());
      if (!asset) return 1;
      const whzexample::MeshUpload meshUpload(asset->scene);
      meshUpload.UploadIndirect(context, cmdMgr, cmdBuffer, buffers);
      textures.resize(asset->imageCount, emptyTexture);
      numMeshes = meshUpload.MeshCount();
      bounds = meshUpload.Bounds();
    }
    cmdMgr.endCmdBuffer(cmdBuffer);
    const VkPipelineStageFlags flags = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const auto submitInfo =
        context.swapchain()->createSubmitInfo(&cmdBuffer, &flags, false, false);
    cmdMgr.submit(&submitInfo);
    cmdMgr.waitForCompletion();
  }

  auto depthTexture =
      context.createTexture(VK_IMAGE_TYPE_2D, whzengine::kDepthFormat, 0,
                            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                            {
                                .width = context.swapchain()->extent().width,
                                .height = context.swapchain()->extent().height,
                                .depth = 1,
                            },
                            1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false,
                            VK_SAMPLE_COUNT_1_BIT, "depth buffer");

  const auto deviceExtensions = context.physicalDevice().enabledExtensions();

  const auto exePath = utils::getExecutablePath();
  const auto shaderDir = exePath.parent_path() / "resources/shaders/MeshGPUCull";
  const auto shader = shaderDir / "indirect.slang";
  const auto vertexShader = context.createShaderModule(
      shader.string(), VK_SHADER_STAGE_VERTEX_BIT, "vertexMain");
  const auto fragmentShader = context.createShaderModule(
      shader.string(), VK_SHADER_STAGE_FRAGMENT_BIT, "fragmentMain");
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

  whzcore::Pipeline::GraphicsPipelineDescriptor gpDesc = {
      .sets = setLayout,
      .vertexShader = vertexShader,
      .fragmentShader = fragmentShader,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .colorTextureFormats = {swapchainFormat},
      .depthTextureFormat = depthTexture->vkFormat(),
      .sampleCount = VK_SAMPLE_COUNT_1_BIT,
      .cullMode = VK_CULL_MODE_NONE,
      .viewport = context.swapchain()->extent(),
      .depthTestEnabled = true,
      .depthWriteEnabled = true,
      .depthCompareOp = whzengine::kDepthCompareOp,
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

  cullingPass.init(
      &context, &camera, std::move(bounds), buffers[3],
      shaderDir.string());
  cullingPass.upload(cmdMgr);
  gpDesc.renderPass = renderPass->vkRenderPass();
  pipeline = context.createGraphicsPipeline(gpDesc, "main");
  pipeline->allocateDescriptors({
      {.set = CAMERA_SET, .count = framesInFlight},
      {.set = TEXTURES_SET, .count = 1},
      {.set = SAMPLER_SET, .count = 1},
      {.set = STORAGE_BUFFER_SET, .count = 1},
  });

  for (uint32_t i = 0; i < framesInFlight; ++i) {
    pipeline->bindResource(CAMERA_SET, BINDING_0, i, camBuffer.buffer(i), 0,
                           sizeof(UniformTransforms), VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  }
  pipeline->bindResource(
      STORAGE_BUFFER_SET, BINDING_0, 0,
      {buffers[0], buffers[1], cullingPass.culledIndirectDrawBuffer(), buffers[2]},
      VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
  pipeline->bindResource(TEXTURES_SET, BINDING_0, 0, {textures.begin(), textures.end()});
  pipeline->bindResource(SAMPLER_SET, BINDING_0, 0, {samplers.begin(), 1});

  float r = 0.6f, g = 0.6f, b = 1.0f;
  size_t frame = 0;
  size_t previousFrame = 0;
  const std::array<VkClearValue, 2> clearValues = {VkClearValue{.color = {r, g, b, 0.0f}},
                                                   VkClearValue{.depthStencil = {whzengine::kDepthClear, 0}}};

  const glm::mat4 view = glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.5f});
  auto time = glfwGetTime();
  dataUploader.startProcessing();
  whzexample::QueueTextures(*asset, context, pool, dataUploader, textures);
  asset.reset();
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
      transform.projection = camera.projectionMatrix();
      camera.setNotDirty();
    }

    camBuffer.buffer()->copyDataToBuffer(&transform, sizeof(UniformTransforms));
    cmdMgr.waitForCompletion();

    const auto texture = context.swapchain()->acquireImage();
    const auto index = context.swapchain()->currentImageIdx();

    auto commandBuffer = cmdMgr.getCmdBufferToBegin();

    cullingPass.cull(commandBuffer, frame % framesInFlight);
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

    pipeline->bind(commandBuffer);

    pipeline->bindDescriptorSets(commandBuffer,
                                 {{.set = CAMERA_SET, .bindIdx = (uint32_t)index},
                                  {.set = TEXTURES_SET, .bindIdx = 0},
                                  {.set = SAMPLER_SET, .bindIdx = 0},
                                  {.set = STORAGE_BUFFER_SET, .bindIdx = 0}});
    pipeline->updateDescriptorSets();
    vkCmdBindIndexBuffer(commandBuffer, buffers[1]->vkBuffer(), 0, VK_INDEX_TYPE_UINT32);

    context.vk().vkCmdDrawIndexedIndirectCount(
        commandBuffer, cullingPass.culledIndirectDrawBuffer()->vkBuffer(), 0,
        cullingPass.culledIndirectDrawCountBuffer()->vkBuffer(), 0, numMeshes,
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
