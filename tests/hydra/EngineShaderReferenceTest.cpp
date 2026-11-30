#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <iostream>
#include <stdexcept>

#include "core/Buffer.h"
#include "core/DynamicRendering.h"
#include "core/Pipeline.h"
#include "core/Sampler.h"
#include "core/Texture.h"
#include "engine/Camera.h"
#include "engine/EnvironmentPass.h"
#include "engine/FrameData.h"
#include "engine/LightingPass.h"
#include "engine/MeshData.h"
#include "engine/Renderer.h"
#include "engine/SSAOPass.h"

// Numerical fixtures use the original examples' equations and explicitly chosen
// inputs, so resource/matrix adapters cannot hide behind a successful compile.
int main(int argc, char**) {
  using whzcore::DynamicRendering;
  using whzcore::Pipeline;

  auto ctx = std::make_shared<whzcore::Context>(
      nullptr,
      argc > 1 ? std::vector<std::string>{"VK_LAYER_KHRONOS_validation"}
               : std::vector<std::string>{},
      std::vector<std::string>{}, std::vector<std::string>{},
      VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
  auto queue = ctx->createGraphicsCommandQueue(1, 1);
  auto submit = [&](auto record) {
    auto cmd = queue.getCmdBufferToBegin();
    record(cmd);
    queue.endCmdBuffer(cmd);
    VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    info.commandBufferCount = 1;
    info.pCommandBuffers = &cmd;
    queue.submit(&info);
    queue.waitForCompletion();
  };
  auto transition = [&](VkCommandBuffer cmd, whzcore::Texture& image,
                        VkImageLayout next) {
    whzengine::ExternalImageDesc external{
        image.vkImage(),
        image.vkImageView(),
        image.vkFormat(),
        {image.vkExtents().width, image.vkExtents().height},
        image.vkLayout()};
    whzengine::TransitionExternalImage(*ctx, cmd, external, next);
    image.setImageLayout(next);
  };
  auto buffer = [&](const void* data, size_t bytes, VkBufferUsageFlags usage) {
    auto b = ctx->createPersistentBuffer(bytes, usage);
    b->copyDataToBuffer(data, bytes);
    b->upload();
    return b;
  };
  auto image = [&](VkFormat format, uint32_t width, uint32_t height, const void* data,
                   size_t bytes, bool array = false) {
    auto texture = std::make_shared<whzcore::Texture>(*ctx,
        VK_IMAGE_TYPE_2D, format, 0,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            (format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                            : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT),
        VkExtent3D{width, height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        false, VK_SAMPLE_COUNT_1_BIT, "", array);
    if (data) {
      auto staging = buffer(data, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
      submit([&](VkCommandBuffer cmd) {
        transition(cmd, *texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VkImageAspectFlags(format == VK_FORMAT_D32_SFLOAT
                                     ? VK_IMAGE_ASPECT_DEPTH_BIT
                                     : VK_IMAGE_ASPECT_COLOR_BIT),
                                 0, 0, 1};
        copy.imageExtent = {width, height, 1};
        ctx->vk().vkCmdCopyBufferToImage(cmd, staging->vkBuffer(), texture->vkImage(),
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        transition(cmd, *texture,
                   format == VK_FORMAT_D32_SFLOAT
                       ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                       : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
      });
    }
    return texture;
  };
  auto read = [&](whzcore::Texture& texture, size_t bytes) {
    auto result = ctx->createReadbackBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    submit([&](VkCommandBuffer cmd) {
      transition(cmd, texture, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      VkBufferImageCopy copy{};
      copy.imageSubresource = {texture.isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                 : VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = texture.vkExtents();
      ctx->vk().vkCmdCopyImageToBuffer(cmd, texture.vkImage(),
                                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       result->vkBuffer(), 1, &copy);
      transition(cmd, texture, texture.isDepth() ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                                 : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    });
    result->invalidate();
    return result;
  };
  auto expect = [](glm::vec4 actual, glm::vec4 expected, const char* name,
                   float tolerance = 1e-5f) {
    for (int i = 0; i < 4; ++i)
      if (!std::isfinite(actual[i]) || std::abs(actual[i] - expected[i]) > tolerance) {
        std::cerr << name << " channel " << i << ": " << actual[i]
                  << " != " << expected[i] << "\n";
        throw std::runtime_error("Shader differs from reference fixture");
      }
  };
  whzengine::detail::FrameData frame;
  frame.settings.y = 1.f;
  frame.settings.w = .001f;
  frame.camera = {0, 0, 2, 1};
  frame.ambientCount = {.03f, .12f, .24f, 1};
  auto& light = frame.lights[0];
  light.position = {0, 0, 2, whzengine::RenderLight::Spot};
  light.direction = {0, 0, 1, 0};
  light.color = {.0004f, .0002f, .0001f, 0};
  light.cone = {.34f, .86f, 0, 0};
  light.shadowVp[0] = glm::mat4(1);
  light.shadowVp[0][2][2] = -1.f;
  light.shadowVp[0][3][2] = 1.f;
  auto uniform = buffer(&frame, sizeof(frame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
  const UniformTransforms transforms{
      glm::mat4(1), glm::mat4(1), glm::mat4(1),
      glm::translate(glm::mat4(1), glm::vec3(.1f, .2f, 0))};
  static_assert(sizeof(UniformTransforms) == 320);
  auto viewTransforms = buffer(&transforms, sizeof(transforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
  auto nearest = ctx->createSampler(
      VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0);
  auto comparison = std::make_shared<whzcore::Sampler>(
      *ctx, VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0,
      true, whzengine::kDepthCompareOp);
  const std::array<glm::vec4, 4> texels{{{.2f, .4f, .6f, .1f},
                                       {0, .5f, .8f, 1},
                                       {.6f, .3f, 1, 1},
                                       {.05f, .1f, .15f, 1}}};
  std::array<std::shared_ptr<whzcore::Texture>, texels.size()> maps;
  std::array<VkDescriptorImageInfo, texels.size()> images;
  for (size_t i = 0; i < texels.size(); ++i) {
    maps[i] = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &texels[i], sizeof(texels[i]));
    images[i] = {VK_NULL_HANDLE, maps[i]->vkImageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  }
  const whzengine::Material surface{.baseColorTextureId = 0,
                                   .metallicRoughnessTextureId = 1,
                                   .normalTextureId = 2,
                                   .emissiveTextureId = 3,
                                   .metallicFactor = .3f,
                                   .roughnessFactor = .7f,
                                   .padding = {},
                                   .baseColor = glm::vec4(1)};
  static_assert(sizeof(whzengine::Material) == 64);
  constexpr auto storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  auto material = buffer(&surface, sizeof(surface), storage);
  constexpr auto vertexStage = VK_SHADER_STAGE_VERTEX_BIT;
  constexpr auto fragmentStage = VK_SHADER_STAGE_FRAGMENT_BIT;
  // Keep full precision for the numerical G-buffer and lighting assertions.
  std::vector<VkFormat> formats(5, VK_FORMAT_R32G32B32A32_SFLOAT);
  formats.insert(formats.end(),
                 {VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32_SINT, VK_FORMAT_R32_SINT});
  const std::string shaders = ENGINE_TEST_SHADERS;
  const std::string gbufferShader = shaders + "/gbuffer.slang";
  const auto geometryVertex = ctx->createShaderModule(gbufferShader, vertexStage, "vertexMain");
  const auto geometryFragment =
      ctx->createShaderModule(gbufferShader, fragmentStage, "fragmentWithPicking");
  auto geometry = ctx->createGraphicsPipeline({
      .sets = {
          {0, {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, vertexStage}}},
          {1, {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, static_cast<uint32_t>(texels.size()),
               fragmentStage}}},
          {2, {{0, VK_DESCRIPTOR_TYPE_SAMPLER, 2, fragmentStage}}},
          {3, {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4, vertexStage | fragmentStage},
               {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, fragmentStage},
               {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, vertexStage}}},
      },
      .vertexShader = geometryVertex,
      .fragmentShader = geometryFragment,
      .dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR},
      .colorTextureFormats = formats,
      .depthTextureFormat = VK_FORMAT_D32_SFLOAT,
      .cullMode = VK_CULL_MODE_NONE,
      .depthCompareOp = whzengine::kDepthCompareOp,
      .descriptorSetMode = Pipeline::DescriptorSetMode::Recyclable,
  });
  std::array<VkDescriptorSet, 4> geometrySets;
  for (uint32_t i = 0; i < geometrySets.size(); ++i)
    geometrySets[i] = geometry->allocateDescriptorSet(i);
  const VkDescriptorBufferInfo transformInfo{viewTransforms->vkBuffer(), 0, viewTransforms->size()};
  const VkDescriptorImageInfo sampler{nearest->vkSampler()};
  std::vector<std::shared_ptr<whzcore::Texture>> outputs;
  std::vector<VkImageView> views;
  for (auto format : formats) {
    outputs.push_back(image(format, 4, 4, nullptr, 0));
    views.push_back(outputs.back()->vkImageView());
  }
  auto depth = image(VK_FORMAT_D32_SFLOAT, 4, 4, nullptr, 0);
  std::array<whzengine::Vertex, 4> vertices{};
  static_assert(sizeof(whzengine::Vertex) == 64);
  for (int i = 0; i < 4; ++i) {
    vertices[i].position = {i & 1 ? 1.f : -1.f, i & 2 ? 1.f : -1.f, .5f};
    vertices[i].normal = {0, 0, 1};
    vertices[i].tangent = {1, 0, 0, 1};
  }
  auto vertex = buffer(vertices.data(), sizeof(vertices), storage);
  const std::array<uint32_t, 6> indices{0, 1, 2, 2, 1, 3};
  auto index = buffer(indices.data(), sizeof(indices), storage | VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
  const whzengine::IndirectDrawAndMeshData draw{{indices.size(), 1, 0, 0, 0}, 1, 0};
  static_assert(sizeof(whzengine::IndirectDrawAndMeshData) == 28);
  auto drawBuffer = buffer(&draw, sizeof(draw), storage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
  const std::array<glm::ivec2, 2> pickingIds{{{-1, -1}, {17, 42}}};
  auto ids = buffer(pickingIds.data(), sizeof(pickingIds), storage);
  const std::array<VkDescriptorBufferInfo, 4> geometryBuffers{{
      {vertex->vkBuffer(), 0, vertex->size()},
      {index->vkBuffer(), 0, index->size()},
      {drawBuffer->vkBuffer(), 0, drawBuffer->size()},
      {material->vkBuffer(), 0, material->size()},
  }};
  const VkDescriptorBufferInfo idBuffer{ids->vkBuffer(), 0, ids->size()};
  // The draw's meshIndex (1) selects an identity object-to-world transform.
  const std::array drawTransforms{whzengine::MakeDrawTransform(glm::mat4(1)),
                                  whzengine::MakeDrawTransform(glm::mat4(1))};
  auto transformsBuffer = buffer(drawTransforms.data(), sizeof(drawTransforms), storage);
  const VkDescriptorBufferInfo transformBuffer{transformsBuffer->vkBuffer(), 0,
                                               transformsBuffer->size()};
  const std::array geometryWrites{
      Pipeline::bufferDescriptorWrite(geometrySets[0], 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                      std::span(&transformInfo, 1)),
      Pipeline::imageDescriptorWrite(geometrySets[1], 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, images),
      Pipeline::imageDescriptorWrite(geometrySets[2], 0, VK_DESCRIPTOR_TYPE_SAMPLER,
                                     std::span(&sampler, 1)),
      Pipeline::bufferDescriptorWrite(geometrySets[3], 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                      geometryBuffers),
      Pipeline::bufferDescriptorWrite(geometrySets[3], 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                      std::span(&idBuffer, 1)),
      Pipeline::bufferDescriptorWrite(geometrySets[3], 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                      std::span(&transformBuffer, 1))};
  geometry->updateDescriptorSets(geometryWrites);
  auto drawGeometry = [&] {
    submit([&](VkCommandBuffer cmd) {
      for (auto& target : outputs)
        transition(cmd, *target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      transition(cmd, *depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
      std::array<VkClearValue, 9> clears{};
      clears[8].depthStencil = {whzengine::kDepthClear, 0};
      DynamicRendering::beginRenderingCmd(ctx->vk(), cmd, {4, 4}, views, depth->vkImageView(), clears);
      geometry->bind(cmd);
      geometry->bindDescriptorSets(cmd, geometrySets);
      geometry->bindIndexBuffer(cmd, index->vkBuffer());
      ctx->vk().vkCmdDrawIndexedIndirect(cmd, drawBuffer->vkBuffer(), 0, 1, sizeof(draw));
      ctx->vk().vkCmdEndRendering(cmd);
    });
  };
  drawGeometry();
  constexpr size_t pixel = 2 * 4 + 2;
  const glm::vec3 normal(.2f, .4f, std::sqrt(.8f));
  const glm::vec3 position(.25f, -.25f, .5f);
  std::array<glm::vec4, 5> expected{{texels[0],
                                     glm::vec4(normal, 1),
                                     glm::vec4(glm::vec3(texels[3]), 1),
                                     {.24f, .35f, 0, 0},
                                     glm::vec4(position, 1)}};
  for (int i = 0; i < 5; ++i) {
    auto result = read(*outputs[i], 16 * 16);
    expect(static_cast<const glm::vec4*>(result->map())[pixel], expected[i], "G-buffer");
  }
  auto velocity = read(*outputs[5], 16 * 8);
  expect(glm::vec4(static_cast<const glm::vec2*>(velocity->map())[pixel], 0, 0),
         {-.05f, .1f, 0, 0}, "Velocity");
  for (int i = 6; i < 8; ++i) {
    auto result = read(*outputs[i], 16 * 4);
    if (static_cast<const int*>(result->map())[pixel] != (i == 6 ? 17 : 42))
      throw std::runtime_error("G-buffer ID mismatch");
  }
  std::cout << "PASS: six G-buffer channels, normal reconstruction, velocity and IDs\n";

  glm::vec4 ao(.4f);
  auto aoMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &ao, 16);
  std::array<float, 16> shadowDepth;
  for (int i = 0; i < 16; ++i) shadowDepth[i] = i % 4 < 2 ? .75f : .25f;
  auto shadow =
      image(VK_FORMAT_D32_SFLOAT, 4, 4, shadowDepth.data(), sizeof(shadowDepth), true);
  auto lit = image(VK_FORMAT_R32G32B32A32_SFLOAT, 4, 4, nullptr, 0);
  auto publishedDepth = image(VK_FORMAT_D32_SFLOAT, 4, 4, nullptr, 0);
  std::array<float, 16> reversedDepth;
  reversedDepth.fill(.25f);
  auto cameraDepth =
      image(VK_FORMAT_D32_SFLOAT, 4, 4, reversedDepth.data(), sizeof(reversedDepth));
  whzengine::LightingPass lightingPass;
  lightingPass.initPipeline(*ctx, shaders, lit->vkFormat(), publishedDepth->vkFormat());
  auto lighting = lightingPass.pipeline();
  auto lightSet = lighting->allocateDescriptorSet();
  constexpr auto sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  std::array inputs{outputs[1], outputs[3], outputs[0], cameraDepth,
                    outputs[4], aoMap,      shadow,     outputs[2]};
  for (int i = 0; i < 8; ++i) {
    const auto layout = i == 3 || i == 6 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                         : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    lighting->updateImageDescriptor(lightSet, i, sampled, *inputs[i],
                                    i == 6 ? comparison->vkSampler() : nearest->vkSampler(), layout);
  }
  lighting->updateBufferDescriptor(lightSet, 8, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, *uniform);
  // A constant dome image for the background.
  whzengine::EnvironmentPass environmentPass;
  environmentPass.init(ctx);
  const glm::vec4 sky(.5f, .25f, 1.f, 1.f);
  whzengine::DecodedImage skyImage;
  skyImage.width = 8;
  skyImage.height = 4;
  skyImage.floatingPoint = true;
  for (int i = 0; i < skyImage.width * skyImage.height; ++i)
    skyImage.floats.insert(skyImage.floats.end(), {sky.r, sky.g, sky.b, sky.a});
  auto environment = environmentPass.create(skyImage);
  std::vector<std::shared_ptr<whzcore::Buffer>> environmentUploads;
  submit([&](VkCommandBuffer cmd) { environmentPass.record(cmd, *environment, environmentUploads); });
  lighting->updateImageDescriptor(lightSet, 9, sampled, *environment->source,
                                  environmentPass.latLongSampler());
  const std::array lightViews{lit->vkImageView()};
  auto cpuLight = [&](float visibility = .75f) {
    const glm::vec3 base(texels[0]), emissive(texels[3]);
    glm::vec3 V = glm::normalize(glm::vec3(0, 0, 2) - position);
    glm::vec3 L = glm::normalize(glm::vec3(light.position) - position),
              H = glm::normalize(V + L);
    auto dot = [](glm::vec3 a, glm::vec3 b) { return std::max(glm::dot(a, b), 0.f); };
    float nv = dot(normal, V), nl = dot(normal, L), nh = dot(normal, H), vh = dot(V, H);
    glm::vec3 f0 = glm::mix(glm::vec3(.04f), base, .24f);
    glm::vec3 F = f0 + (1.f - f0) * std::pow(1 - vh, 5.f);
    float a2 = std::pow(.35f, 4), denom = nh * nh * (a2 - 1) + 1;
    float D = a2 / (3.14159265359f * denom * denom);
    float r2 = std::pow((.35f + 1) * .5f, 2);
    float G = nv / (nv * (1 - r2) + r2) * nl / (nl * (1 - r2) + r2);
    glm::vec3 specular = D * G * F / (4 * nv * nl + .0001f);
    glm::vec3 diffuse = (1.f - F) * base / 3.14159265359f;
    float distance = glm::length(glm::vec3(light.position) - position) * frame.settings.w;
    float cone = glm::smoothstep(light.cone.x, light.cone.y,
                                 glm::dot(glm::normalize(glm::vec3(light.direction)), L));
    glm::vec3 direct = nl * cone / (distance * distance + .0001f) *
                       glm::vec3(light.color) * (diffuse + specular);
    // At this pixel the 4x4 PCF's horizontal bilinear comparisons are
    // 0.25, 0.75, 1, 1, repeated across four rows: fractional visibility 0.75.
    return glm::vec4((direct * visibility + glm::vec3(frame.ambientCount) * base + emissive) * .4f,
                     1);
  };
  auto drawLighting = [&] {
    uniform->copyDataToBuffer(&frame, sizeof(frame));
    uniform->upload();
    submit([&](VkCommandBuffer cmd) {
      transition(cmd, *lit, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      transition(cmd, *publishedDepth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
      DynamicRendering::beginRenderingCmd(ctx->vk(), cmd, {4, 4}, lightViews,
                                          publishedDepth->vkImageView());
      lighting->bind(cmd);
      lighting->bindDescriptorSets(cmd, std::span(&lightSet, 1));
      ctx->vk().vkCmdDraw(cmd, 4, 1, 0, 0);
      ctx->vk().vkCmdEndRendering(cmd);
    });
    return read(*lit, 16 * 16);
  };
  const auto referenceFrame = frame;
  glm::vec4 zeroRoughness(.24f, 0, 0, 1);
  auto zeroRoughMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &zeroRoughness, 16);
  for (int scenario = 0; scenario < 5; ++scenario) {
    if (scenario == 1) light.direction = {0, 0, -1, 0};
    if (scenario == 2) {
      light.direction = {0, 0, 1, 0};
      light.position.z = 1000;
    }
    if (scenario == 3) {
      light.position.z = 2;
      frame.settings.w = 1;
    }
    if (scenario == 4) {
      light.color = glm::vec4(0);
      lighting->updateImageDescriptor(lightSet, 1, sampled, *zeroRoughMap, nearest->vkSampler());
    }
    auto result = drawLighting();
    expect(static_cast<const glm::vec4*>(result->map())[pixel], cpuLight(),
           "Reference spotlight/PCF/AO", 3e-5f);
  }
  auto depthResult = read(*publishedDepth, sizeof(reversedDepth));
  if (static_cast<const float*>(depthResult->map())[pixel] != .25f)
    throw std::runtime_error("Lighting failed to preserve native reversed depth");
  frame.settings.x = 1.f;
  drawLighting();
  depthResult = read(*publishedDepth, sizeof(reversedDepth));
  if (static_cast<const float*>(depthResult->map())[pixel] != .75f)
    throw std::runtime_error("Lighting failed to publish forward depth for OpenUSD");
  std::cout << "PASS: spotlight BRDF, cone rejection, distance scaling, "
               "ambient/emissive/AO and fractional PCF\n";

  {
    // A constant dome has no suns; its radiance becomes the ambient fill.
    const auto& uniformDome = environment->lighting;
    if (!uniformDome.suns.empty())
      throw std::runtime_error("Uniform dome produced suns");
    expect(glm::vec4(uniformDome.ambient, 1), glm::vec4(glm::vec3(sky), 1), "Dome ambient",
           1e-4f);

    // Bright spots become suns, brightest first, carrying their integrated
    // radiance. The remaining image becomes the ambient fill.
    constexpr int width = 256, height = 128;
    std::vector<float> spots(size_t(width) * height * 4, 0.f);
    for (size_t i = 0; i < spots.size(); i += 4)
      spots[i] = spots[i + 1] = spots[i + 2] = .1f;
    auto paint = [&](int x0, int y0, int size, float value) {
      double solidAngle = 0;
      for (int y = y0; y < y0 + size; ++y)
        for (int x = x0; x < x0 + size; ++x) {
          float* p = &spots[(size_t(y) * width + x) * 4];
          p[0] = p[1] = p[2] = value;
          solidAngle += 2 * glm::pi<double>() / width *
                        (std::cos(glm::pi<double>() * y / height) -
                         std::cos(glm::pi<double>() * (y + 1) / height));
        }
      return float(solidAngle * value);
    };
    // The image center faces +Z, u = 0.25 faces +X and v = 0.25 is 45 degrees up.
    const float strong = paint(127, 31, 2, 5000.f), weak = paint(63, 63, 2, 400.f);
    // Too dim relative to the image mean to become a sun.
    paint(10, 100, 2, .5f);
    const auto extracted = whzengine::EnvironmentPass::Extract(spots, width, height);
    if (extracted.suns.size() != 2) throw std::runtime_error("Expected two dome suns");
    const glm::vec3 up45(0, std::sqrt(.5f), std::sqrt(.5f));
    if (glm::dot(extracted.suns[0].direction, up45) < .999f ||
        glm::dot(extracted.suns[1].direction, glm::vec3(1, 0, 0)) < .999f)
      throw std::runtime_error("Dome suns point in the wrong directions");
    expect(glm::vec4(extracted.suns[0].irradiance, 1), glm::vec4(glm::vec3(strong), 1),
           "Strong dome sun", 1e-3f * strong);
    expect(glm::vec4(extracted.suns[1].irradiance, 1), glm::vec4(glm::vec3(weak), 1),
           "Weak dome sun", 1e-3f * weak);
    if (extracted.ambient.r <= .09f || extracted.ambient.r >= .12f)
      throw std::runtime_error("Dome ambient excludes the suns incorrectly");

    // At most five suns are extracted.
    for (int k = 0; k < 7; ++k) paint(8 + k * 32, 60, 2, 1000.f + k);
    if (whzengine::EnvironmentPass::Extract(spots, width, height).suns.size() !=
        whzengine::EnvironmentPass::maxSuns)
      throw std::runtime_error("Dome sun count is not capped");

    lighting->updateImageDescriptor(lightSet, 1, sampled, *outputs[3], nearest->vkSampler());
    frame = referenceFrame;
    frame.settings.y = 0.f;
    frame.ambientCount = {0, 0, 0, 0};
    frame.dome = {2, 2, 2, 0};
    frame.domeRotation = glm::rotate(glm::mat4(1), .7f, glm::vec3(0, 1, 0));
    const glm::vec3 radiance = glm::vec3(sky) * 2.f;

    // Background pixels show the dome image along the view ray.
    frame.display.x = 1;
    glm::vec4 noSurface(0);
    auto emptyPosition = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &noSurface, 16);
    lighting->updateImageDescriptor(lightSet, 4, sampled, *emptyPosition, nearest->vkSampler());
    auto background = drawLighting();
    expect(static_cast<const glm::vec4*>(background->map())[pixel], glm::vec4(radiance, 1),
           "Dome background", 1e-3f);
    lighting->updateImageDescriptor(lightSet, 4, sampled, *outputs[4], nearest->vkSampler());
  }
  std::cout << "PASS: dome sun extraction, ambient fill and background\n";
  // The receiver passes through the reference pixel with a light-space slope
  // in both UV axes. Its own depth texels should leave it fully lit.
  frame = referenceFrame;
  const auto receiverNormal = glm::normalize(glm::vec3(-.25f, .125f, 1.f));
  const glm::vec4 packedNormal(normal, receiverNormal.z);
  const glm::vec4 packedSurface(.24f, .35f, receiverNormal.x, receiverNormal.y);
  auto slopedNormals = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &packedNormal, 16);
  auto slopedSurface = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &packedSurface, 16);
  lighting->updateImageDescriptor(lightSet, 0, sampled, *slopedNormals, nearest->vkSampler());
  lighting->updateImageDescriptor(lightSet, 1, sampled, *slopedSurface, nearest->vkSampler());
  for (bool blocked : {false, true}) {
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x) {
        const float worldX = -.75f + x * .5f;
        const float worldY = .75f - y * .5f;
        shadowDepth[y * 4 + x] = .5f - .25f * (worldX - position.x) +
                                  .125f * (worldY - position.y) +
                                  (blocked && x < 2 ? .05f : 0.f);
      }
    }
    auto slopedShadow = image(VK_FORMAT_D32_SFLOAT, 4, 4, shadowDepth.data(), sizeof(shadowDepth), true);
    lighting->updateImageDescriptor(lightSet, 6, sampled, *slopedShadow, comparison->vkSampler(),
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    auto result = drawLighting();
    expect(static_cast<const glm::vec4*>(result->map())[pixel], cpuLight(blocked ? .75f : 1.f),
           "Sloped shadow receiver", 3e-5f);
  }
  // An unobstructed plane and zero-position background must both have neutral
  // AO. The previous test incorrectly accepted a completely black flat plane.
  frame.view =
      glm::lookAtRH(glm::vec3(0, 0, 2), glm::vec3(0, 0, .5f), glm::vec3(0, 1, 0));
  uniform->copyDataToBuffer(&frame, sizeof(frame));
  uniform->upload();
  glm::vec4 flatNormal(0, 0, 1, 1), background(0);
  auto normals = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &flatNormal, 16);
  auto empty = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &background, 16);
  auto aoOutput =
      ctx->createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                         {4, 4, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  whzengine::SSAOPass ssaoPass;
  ssaoPass.initPipeline(*ctx, shaders);
  auto ssao = ssaoPass.pipeline();
  auto aoSet = ssao->allocateDescriptorSet();
  ssao->updateImageDescriptor(aoSet, 1, sampled, *normals, nearest->vkSampler());
  ssao->updateImageDescriptor(aoSet, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, *aoOutput,
                              VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
  ssao->updateImageDescriptor(aoSet, 3, sampled, *outputs[3], nearest->vkSampler());
  ssao->updateBufferDescriptor(aoSet, 4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, *uniform);
  for (uint32_t scenario = 0; scenario < 6; ++scenario) {
    ssao->updateImageDescriptor(aoSet, 0, sampled, scenario < 3 ? *outputs[4] : *empty,
                                nearest->vkSampler());
    struct AO {
      glm::mat4 projection = whzengine::OrthographicProjection(-1, 1, -1, 1, .1, 10);
      glm::uvec2 resolution{4, 4};
      uint32_t frame, pad = 0;
    } constants;
    constants.frame = scenario;
    auto result = ctx->createReadbackBuffer(64, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    submit([&](VkCommandBuffer cmd) {
      transition(cmd, *aoOutput, VK_IMAGE_LAYOUT_GENERAL);
      ssao->bind(cmd);
      ssao->bindDescriptorSets(cmd, std::span(&aoSet, 1));
      ssao->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(constants), &constants);
      ctx->vk().vkCmdDispatch(cmd, 1, 1, 1);
      transition(cmd, *aoOutput, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {4, 4, 1};
      ctx->vk().vkCmdCopyImageToBuffer(cmd, aoOutput->vkImage(),
                                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       result->vkBuffer(), 1, &copy);
    });
    result->invalidate();
    auto bytes = static_cast<const unsigned char*>(result->map()) + pixel * 4;
    for (int c = 0; c < 4; ++c)
      if (bytes[c] != 255)
        throw std::runtime_error("SSAO differs from flat-plane/background reference");
  }
  std::cout << "PASS: 16-sample SSAO flat-plane and neutral background fixtures\n";
  // A raised half-plane must occlude the adjacent receiver, and the result
  // must survive a common world translation/rotation of geometry and camera.
  // This exercises view transforms, normal transforms, projection order/Y and
  // the depth comparison instead of merely accepting a constant neutral image.
  auto largeAO =
      ctx->createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                         {32, 32, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  ssao->updateImageDescriptor(aoSet, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, *largeAO,
                              VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
  std::vector<unsigned char> baseline;
  for (int testCase = 0; testCase < 8; ++testCase) {
    const int scenario = testCase % 3;
    const bool perspective = testCase >= 3;
    const bool slopedPlane = testCase >= 6;
    glm::mat4 world(1);
    if (!slopedPlane && scenario > 0) world = glm::translate(world, glm::vec3(123, -456, 200));
    if (!slopedPlane && scenario == 2) world = glm::rotate(world, .4f, glm::vec3(0, 1, 0));
    std::vector<glm::vec4> positions(32 * 32);
    for (int y = 0; y < 32; ++y)
      for (int x = 0; x < 32; ++x) {
        const float px = (x + .5f) / 16 - 1;
        const float py = 1 - (y + .5f) / 16;
        if (slopedPlane) {
          const float rayX = px * std::tan(glm::radians(30.f));
          const float rayY = py * std::tan(glm::radians(30.f));
          const float distance = (testCase == 6 ? 2.f : 1000.f) / (1.f - rayX);
          positions[y * 32 + x] = {distance * rayX, distance * rayY, 2.f - distance, 1};
          continue;
        }
        const float z = y < 16 ? .75f : .5f;
        const float spread = perspective ? (2 - z) * std::tan(glm::radians(30.f)) : 1;
        positions[y * 32 + x] = world * glm::vec4(px * spread, py * spread, z, 1);
      }
    const glm::vec3 planeNormal = glm::normalize(glm::vec3(slopedPlane ? 1.f : 0.f, 0, 1));
    glm::vec4 transformedNormal = world * glm::vec4(planeNormal, 0);
    const glm::vec4 packedSpecular(0, 0, transformedNormal.x, transformedNormal.y);
    transformedNormal.w = transformedNormal.z;
    auto positionsMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 32, 32, positions.data(),
                              positions.size() * sizeof(glm::vec4));
    auto normalsMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &transformedNormal, 16);
    auto specularMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &packedSpecular, 16);
    frame.view = glm::translate(glm::mat4(1), glm::vec3(0, 0, -2)) * glm::inverse(world);
    uniform->copyDataToBuffer(&frame, sizeof(frame));
    uniform->upload();
    ssao->updateImageDescriptor(aoSet, 0, sampled, *positionsMap, nearest->vkSampler());
    ssao->updateImageDescriptor(aoSet, 1, sampled, *normalsMap, nearest->vkSampler());
    ssao->updateImageDescriptor(aoSet, 3, sampled, *specularMap, nearest->vkSampler());
    struct AO {
      glm::mat4 projection = whzengine::OrthographicProjection(-1, 1, -1, 1, .1, 10);
      glm::uvec2 resolution{32, 32};
      uint32_t frame = 0, pad = 0;
    } constants;
    if (perspective)
      constants.projection = whzengine::PerspectiveProjection(glm::radians(60.0), 1, .1, 4000);
    auto result =
        ctx->createReadbackBuffer(32 * 32 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    submit([&](VkCommandBuffer cmd) {
      transition(cmd, *largeAO, VK_IMAGE_LAYOUT_GENERAL);
      ssao->bind(cmd);
      ssao->bindDescriptorSets(cmd, std::span(&aoSet, 1));
      ssao->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(constants), &constants);
      ctx->vk().vkCmdDispatch(cmd, 2, 2, 1);
      transition(cmd, *largeAO, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {32, 32, 1};
      ctx->vk().vkCmdCopyImageToBuffer(cmd, largeAO->vkImage(),
                                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       result->vkBuffer(), 1, &copy);
    });
    result->invalidate();
    auto actual = static_cast<const unsigned char*>(result->map());
    if (slopedPlane) {
      for (size_t i = 0; i < 32 * 32 * 4; ++i)
        if (actual[i] != 255) throw std::runtime_error("SSAO darkened an isolated sloped plane");
    } else if (scenario == 0) {
      baseline.assign(actual, actual + 32 * 32 * 4);
      int occluded = 0;
      for (int y = 16; y < 21; ++y)
        for (int x = 8; x < 24; ++x) occluded += actual[(y * 32 + x) * 4] < 250;
      if (occluded < 5 || actual[(30 * 32 + 16) * 4] != 255)
        throw std::runtime_error(
            "SSAO missed contact occlusion or darkened the distant plane");
    } else {
      for (size_t i = 0; i < baseline.size(); ++i)
        if (std::abs(int(actual[i]) - int(baseline[i])) > 2)
          throw std::runtime_error("SSAO changed under a common scene/camera transform");
    }
  }
  std::cout << "PASS: perspective/orthographic SSAO contact occlusion and scene/camera "
               "transform invariance\n";
  ssao->freeDescriptorSet(aoSet);

  for (auto& v : vertices) v.material = -1;
  vertex->copyDataToBuffer(vertices.data(), sizeof(vertices));
  vertex->upload();
  drawGeometry();
  std::array<glm::vec4, 4> fallback{
      {{.5f, .5f, .5f, 1}, {0, 0, 1, 1}, {0, 0, 0, 1}, {1, 1, 0, 0}}};
  for (int i = 0; i < 4; ++i) {
    auto result = read(*outputs[i], 16 * 16);
    expect(static_cast<const glm::vec4*>(result->map())[pixel], fallback[i],
           "Reference material fallback");
  }
  lighting->freeDescriptorSet(lightSet);
  for (auto set : geometrySets) geometry->freeDescriptorSet(set);
}
