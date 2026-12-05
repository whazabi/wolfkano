#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <thread>
#include <vector>

#include "MeshUpload.h"
#include "core/Context.h"
#include "core/FrameBuffer.h"
#include "core/RenderPass.h"
#include "core/Sampler.h"
#include "core/Texture.h"
#include "core/Utils.h"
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

  std::vector<std::shared_ptr<whzcore::Buffer>> buffers;
  whzengine::RingBuffer camBuffer(framesInFlight, context, sizeof(UniformTransforms));
  auto sampler = context.createSampler(
      VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT,
      VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_REPEAT, 10.0f,
      "default sampler");

  uint32_t numMeshes = 0;
  std::vector<int32_t> textureImages;
  std::optional<whzengine::GLTFScene> asset;
  whzengine::CullingComputePass cullingPass;
  std::vector<whzengine::CullingComputePass::MeshBBoxBuffer> bounds;
  whzengine::GLTFLoader gltfLoader;
  {
    const auto cmdBuffer = cmdMgr.getCmdBufferToBegin();
    {
      const auto exePath = utils::getExecutablePath();
      const auto modelDir = exePath.parent_path() / "resources/models/";
      asset = gltfLoader.loadForRendering((modelDir / "Bistro.glb").string());
      if (!asset) return 1;
      const whzexample::MeshUpload meshUpload(asset->scene);
      textureImages = meshUpload.IndirectTextureImages();
      meshUpload.UploadIndirect(context, cmdMgr, cmdBuffer, textureImages, buffers);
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
  const auto hardwareThreads = std::thread::hardware_concurrency();
  BS::thread_pool<BS::tp::pause> textureWorkers(hardwareThreads > 2 ? hardwareThreads - 2 : 1);
  whzexample::IndirectTextures textures(context, *asset, textureImages, framesInFlight,
                                        textureWorkers);
  asset.reset();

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
                      0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, textures.capacity(),
                      VK_SHADER_STAGE_FRAGMENT_BIT),
              },
      },
      {
          .set = SAMPLER_SET,  // set number
          .bindings =
              {
                  VkDescriptorSetLayoutBinding(
                      0, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT),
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
  auto pipeline = context.createGraphicsPipeline(gpDesc, "main");
  std::vector<std::array<VkDescriptorSet, 4>> descriptorSets(framesInFlight);
  const auto samplerSet = pipeline->allocateDescriptorSet(SAMPLER_SET);
  const auto storageSet = pipeline->allocateDescriptorSet(STORAGE_BUFFER_SET);
  const VkDescriptorImageInfo samplerInfo{.sampler = sampler->vkSampler()};
  const std::array storageBuffers{buffers[0], buffers[1], cullingPass.culledIndirectDrawBuffer(),
                                 buffers[2]};
  std::array<VkDescriptorBufferInfo, 4> storageInfo;
  for (size_t i = 0; i < storageBuffers.size(); ++i)
    storageInfo[i] = {storageBuffers[i]->vkBuffer(), 0, storageBuffers[i]->size()};
  const std::array writes{
      whzcore::Pipeline::imageDescriptorWrite(samplerSet, 0, VK_DESCRIPTOR_TYPE_SAMPLER,
                                             std::span(&samplerInfo, 1)),
      whzcore::Pipeline::bufferDescriptorWrite(storageSet, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                              storageInfo),
  };
  pipeline->updateDescriptorSets(writes);
  for (uint32_t slot = 0; slot < framesInFlight; ++slot) {
    auto& sets = descriptorSets[slot];
    sets = {pipeline->allocateDescriptorSet(CAMERA_SET),
            pipeline->allocateDescriptorSet(TEXTURES_SET), samplerSet, storageSet};
    pipeline->updateBufferDescriptor(sets[CAMERA_SET], 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                     *camBuffer.buffer(slot));
  }

  float r = 0.6f, g = 0.6f, b = 1.0f;
  size_t frame = 0;
  size_t previousFrame = 0;
  const std::array<VkClearValue, 2> clearValues = {VkClearValue{.color = {r, g, b, 0.0f}},
                                                   VkClearValue{.depthStencil = {whzengine::kDepthClear, 0}}};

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

    if (camera.isDirty()) {
      transform.view = camera.viewMatrix();
      transform.projection = camera.projectionMatrix();
      camera.setNotDirty();
    }

    const auto texture = context.swapchain()->acquireImage();
    const auto index = context.swapchain()->currentImageIdx();

    const auto slot = static_cast<uint32_t>(frame % framesInFlight);
    auto commandBuffer = cmdMgr.startRecordCommands();
    const auto& sets = descriptorSets[slot];
    textures.record(commandBuffer, slot, *pipeline, sets[TEXTURES_SET]);

    const auto& cameraBuffer = camBuffer.buffer(slot);
    cameraBuffer->copyDataToBuffer(&transform, sizeof(UniformTransforms));
    cameraBuffer->upload();
    cullingPass.cull(commandBuffer, slot);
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

    pipeline->bindDescriptorSets(commandBuffer, sets);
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
  }

  vkDeviceWaitIdle(context.device());

  return 0;
}
