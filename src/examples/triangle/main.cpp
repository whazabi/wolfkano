#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "core/Context.h"
#include "core/FrameBuffer.h"
#include "engine/GLFWUtils.h"

GLFWwindow* _window = nullptr;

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

int main(int argc, char** argv) {
  void* windowHandle = initWindow(&_window, "Triangle");

  std::vector<std::string> validationLayers;
#ifdef _DEBUG
  validationLayers.push_back("VK_LAYER_KHRONOS_validation");
#endif

  whzcore::Context::enableDefaultFeatures();
  // void* windowHandle = (void*)glfwGetX11Window(_window);
  whzcore::Context context(windowHandle, validationLayers,
                           {
#ifdef USE_WIN32
                               VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#elif defined(USE_X11)
                               VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
#elif defined(USE_WAYLAND)
                               VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
#endif
                               VK_KHR_SURFACE_EXTENSION_NAME,
                               VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
                               VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
                               VK_KHR_SHADER_NON_SEMANTIC_INFO_EXTENSION_NAME,
                           },
                           {VK_KHR_SWAPCHAIN_EXTENSION_NAME}, VK_QUEUE_GRAPHICS_BIT);

  // Create the swapchain
  const VkExtent2D extents =
      context.physicalDevice().surfaceCapabilities().minImageExtent;
  const VkFormat swapchainFormat = VK_FORMAT_B8G8R8A8_UNORM;
  context.createSwapchain(swapchainFormat, VK_COLORSPACE_SRGB_NONLINEAR_KHR,
                          VK_PRESENT_MODE_FIFO_KHR, extents);
  const VkRect2D renderArea = {.offset = {.x = 0, .y = 0}, .extent = extents};

  // Create shader modules
  const auto executablePath = getExecutablePath();
  const auto executableDir = executablePath.parent_path();
  const auto shadersPath = executableDir / "resources/shaders";
  const auto vertexShaderPath = shadersPath / "triangle.vert";
  const auto fragmentShaderPath = shadersPath / "triangle.frag";
  const auto vertexShader =
      context.createShaderModule(vertexShaderPath.string(), VK_SHADER_STAGE_VERTEX_BIT);
  const auto fragmentShader = context.createShaderModule(fragmentShaderPath.string(),
                                                         VK_SHADER_STAGE_FRAGMENT_BIT);

  // Create framebuffers
  std::vector<std::shared_ptr<whzcore::FrameBuffer>> framebuffers(
      context.swapchain()->imageCount());

  // Create render pass
  std::shared_ptr<whzcore::RenderPass> renderPass = context.createRenderPass(
      {context.swapchain()->texture(0)}, {VK_ATTACHMENT_LOAD_OP_CLEAR},
      {VK_ATTACHMENT_STORE_OP_STORE}, {VK_IMAGE_LAYOUT_PRESENT_SRC_KHR},
      VK_PIPELINE_BIND_POINT_GRAPHICS);

  const VkViewport viewport = {
      .x = 0.0f,
      .y = 0.0f,
      .width = static_cast<float>(context.swapchain()->extent().width),
      .height = static_cast<float>(context.swapchain()->extent().height),
      .minDepth = 0.0f,
      .maxDepth = 1.0f,
  };

  // Create pipeline
  auto pipeline = context.createGraphicsPipeline(
      whzcore::Pipeline::GraphicsPipelineDescriptor{
          .vertexShader = vertexShader,
          .fragmentShader = fragmentShader,
          .colorTextureFormats = {swapchainFormat},
          .frontFace = VK_FRONT_FACE_CLOCKWISE,
          .viewport = viewport,
          .depthTestEnabled = false,
      },
      renderPass->vkRenderPass());

  // Create command manager
  auto cmdManager = context.createGraphicsCommandQueue(context.swapchain()->imageCount(),
                                                       context.swapchain()->imageCount());

  while (!glfwWindowShouldClose(_window)) {
    const auto image = context.swapchain()->acquireImage();
    const auto swapchainImageIdx = context.swapchain()->currentImageIdx();

    if (framebuffers[swapchainImageIdx] == nullptr) {
      framebuffers[swapchainImageIdx] = context.createFramebuffer(
          renderPass->vkRenderPass(), {image}, nullptr, nullptr);
    }

    auto cmdBuffer = cmdManager.getCmdBufferToBegin();

    constexpr VkClearValue clearColor{0.0f, 0.0f, 0.0f, 0.0f};
    const VkRenderPassBeginInfo renderPassInfo = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = renderPass->vkRenderPass(),
        .framebuffer = framebuffers[swapchainImageIdx]->vkFramebuffer(),
        .renderArea = renderArea,
        .clearValueCount = 1,
        .pClearValues = &clearColor,
    };
    vkCmdBeginRenderPass(cmdBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

    pipeline->bind(cmdBuffer);

    vkCmdDraw(cmdBuffer, 3, 1, 0, 0);

    vkCmdEndRenderPass(cmdBuffer);

    cmdManager.endCmdBuffer(cmdBuffer);

    constexpr VkPipelineStageFlags flags = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const auto submitInfo = context.swapchain()->createSubmitInfo(&cmdBuffer, &flags);
    cmdManager.submit(&submitInfo);
    cmdManager.goToNextCmdBuffer();

    context.swapchain()->present();

    glfwPollEvents();
  }

  cmdManager.waitForAllCompletions();

  glfwDestroyWindow(_window);
  glfwTerminate();

  return 0;
}