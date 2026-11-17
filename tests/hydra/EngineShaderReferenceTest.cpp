#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <stdexcept>

#include "core/Sampler.h"
#include "engine/OffscreenPass.h"
#include "engine/RenderScene.h"

// Numerical fixtures use the original examples' equations and explicitly chosen
// inputs, so resource/matrix adapters cannot hide behind a successful compile.
int main(int argc, char**) {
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
                   size_t bytes) {
    auto texture = ctx->createTexture(
        VK_IMAGE_TYPE_2D, format, 0,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            (format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                            : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT),
        {width, height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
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
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = texture.vkExtents();
      ctx->vk().vkCmdCopyImageToBuffer(cmd, texture.vkImage(),
                                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       result->vkBuffer(), 1, &copy);
      transition(cmd, texture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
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
  struct Frame {
    glm::mat4 vp{1}, inverseVp{1}, shadowVp{1};
    glm::vec4 camera{}, viewport{}, settings{};
    glm::mat4 view{1}, projection{1}, previous{1};
    glm::mat4 lightingVp{1}, lightingInverse{1}, lightingViewInverse{1};
    glm::vec4 pos{0, 0, 2, 1}, dir{0, 0, 1, 0}, color{.0004f, .0002f, .0001f, 1},
        ambient{.03f, .12f, .24f, 1};
    glm::mat4 lightVp{1};
    glm::vec4 cones{.523599f, 1.22173f, 0, 0};
  } frame;
  static_assert(sizeof(Frame) == 768);
  frame.settings.w = .001f;
  frame.previous = glm::translate(glm::mat4(1), glm::vec3(.1f, .2f, 0));
  frame.lightingViewInverse = glm::translate(glm::mat4(1), glm::vec3(0, 0, 2));
  auto uniform = buffer(&frame, sizeof(frame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
  std::array<glm::vec4, 58> surface{};
  surface[1].w = .7f;
  surface[2] = {.3f, 0, 1, 1};
  surface[15].y = surface[18].y = surface[19].y = 1;
  for (int i = 0; i < 4; ++i) surface[51 + i] = glm::mat4(1)[i];
  for (int i = 0; i < 3; ++i) surface[55 + i] = glm::vec4(glm::mat3(1)[i], 0);
  auto material =
      buffer(surface.data(), sizeof(surface), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
  auto nearest = ctx->createSampler(
      VK_FILTER_NEAREST, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0);
  auto comparison = std::make_shared<whzcore::Sampler>(
      *ctx, VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0,
      true, VK_COMPARE_OP_LESS_OR_EQUAL);
  std::array<glm::vec4, 6> texels{{{.2f, .4f, .6f, .1f},
                                   {0, .5f, .8f, 1},
                                   {1, 1, 1, 1},
                                   {.6f, .3f, 1, 1},
                                   {.05f, .1f, .15f, 1},
                                   {0, 0, 0, 0}}};
  std::array<std::shared_ptr<whzcore::Texture>, 6> maps;
  for (int i = 0; i < 6; ++i)
    maps[i] = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &texels[i], 16);
  using B = whzengine::OffscreenPass::Binding;
  std::vector<B> bindings;
  for (uint32_t i = 0; i < 6; ++i)
    bindings.push_back(
        {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT});
  for (uint32_t i = 6; i < 8; ++i)
    bindings.push_back({i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT});
  std::vector<VkFormat> formats(5, VK_FORMAT_R32G32B32A32_SFLOAT);
  formats.insert(formats.end(),
                 {VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32_SINT, VK_FORMAT_R32_SINT});
  const std::string shaders = ENGINE_TEST_SHADERS;
  whzengine::OffscreenPass geometry(*ctx);
  geometry.Init(shaders + "/gbuffer.slang", shaders + "/gbuffer.slang", formats,
                VK_FORMAT_D32_SFLOAT, bindings, 96, true);
  auto set = geometry.Allocate();
  for (int i = 0; i < 6; ++i) geometry.Image(set, i, *maps[i], nearest->vkSampler());
  geometry.Buffer(set, 6, *material);
  geometry.Buffer(set, 7, *uniform);
  std::vector<std::shared_ptr<whzcore::Texture>> outputs;
  std::vector<VkImageView> views;
  for (auto format : formats) {
    outputs.push_back(image(format, 4, 4, nullptr, 0));
    views.push_back(outputs.back()->vkImageView());
  }
  auto depth = image(VK_FORMAT_D32_SFLOAT, 4, 4, nullptr, 0);
  views.push_back(depth->vkImageView());
  auto framebuffer = geometry.Framebuffer(views, {4, 4});
  struct Vertex {
    glm::vec3 p, n;
    glm::vec2 uv[6];
    glm::vec4 tangent;
  };
  std::array<Vertex, 4> vertices{};
  for (int i = 0; i < 4; ++i) {
    vertices[i].p = {i & 1 ? 1.f : -1.f, i & 2 ? 1.f : -1.f, .5f};
    vertices[i].n = {0, 0, 1};
    vertices[i].tangent = {1, 0, 0, 1};
  }
  auto vertex =
      buffer(vertices.data(), sizeof(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
  const std::array<uint32_t, 6> indices{0, 1, 2, 2, 1, 3};
  auto index = buffer(indices.data(), sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
  struct Draw {
    glm::mat4 vp{1};
    glm::vec4 camera{};
    float selected = 0;
    int object = 17, instance = 42;
    float pad = 0;
  } draw;
  auto drawGeometry = [&] {
    submit([&](VkCommandBuffer cmd) {
      for (auto& target : outputs)
        transition(cmd, *target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      transition(cmd, *depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
      std::vector<VkClearValue> clears(9);
      clears[8].depthStencil = {1, 0};
      geometry.Begin(cmd, framebuffer, {4, 4}, clears);
      geometry.Bind(cmd, set);
      auto vb = vertex->vkBuffer();
      VkDeviceSize offset = 0;
      ctx->vk().vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &offset);
      ctx->vk().vkCmdBindIndexBuffer(cmd, index->vkBuffer(), 0, VK_INDEX_TYPE_UINT32);
      ctx->vk().vkCmdPushConstants(
          cmd, geometry.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
          0, sizeof(draw), &draw);
      ctx->vk().vkCmdDrawIndexed(cmd, 6, 1, 0, 0, 0);
      geometry.End(cmd);
    });
  };
  drawGeometry();
  constexpr size_t pixel = 2 * 4 + 2;
  const glm::vec3 normal(.2f, .4f, std::sqrt(.8f));
  const glm::vec3 position(.25f, -.25f, .5f);
  std::array<glm::vec4, 5> expected{{texels[0],
                                     glm::vec4(normal, 1),
                                     glm::vec4(glm::vec3(texels[4]), 1),
                                     {.24f, .35f, 0, 1},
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
  for (int i = 0; i < 16; ++i) shadowDepth[i] = i % 4 < 2 ? .25f : .75f;
  auto shadow =
      image(VK_FORMAT_D32_SFLOAT, 4, 4, shadowDepth.data(), sizeof(shadowDepth));
  auto lit = image(VK_FORMAT_R32G32B32A32_SFLOAT, 4, 4, nullptr, 0);
  whzengine::OffscreenPass lighting(*ctx);
  bindings.clear();
  for (uint32_t i = 0; i < 8; ++i)
    bindings.push_back(
        {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT});
  bindings.push_back(
      {8, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT});
  lighting.Init(shaders + "/fullscreen.slang", shaders + "/lighting.slang",
                {lit->vkFormat()}, VK_FORMAT_UNDEFINED, bindings);
  auto lightSet = lighting.Allocate();
  std::array inputs{outputs[1], outputs[3], outputs[0], depth,
                    outputs[4], aoMap,      shadow,     outputs[2]};
  for (int i = 0; i < 8; ++i)
    lighting.Image(lightSet, i, *inputs[i],
                   i == 6 ? comparison->vkSampler() : nearest->vkSampler(),
                   i == 3 || i == 6 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                    : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  lighting.Buffer(lightSet, 8, *uniform);
  auto lightFb = lighting.Framebuffer({lit->vkImageView()}, {4, 4});
  submit([&](VkCommandBuffer cmd) {
    transition(cmd, *depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
  });
  auto cpuLight = [&] {
    const glm::vec3 base(texels[0]), emissive(texels[4]);
    glm::vec3 V = glm::normalize(glm::vec3(0, 0, 2) - position);
    glm::vec3 L = glm::normalize(glm::vec3(frame.pos) - position),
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
    float distance = glm::length(glm::vec3(frame.pos) - position) * frame.settings.w;
    float cone = glm::smoothstep(frame.cones.x, frame.cones.y,
                                 glm::dot(glm::normalize(glm::vec3(frame.dir)), L));
    glm::vec3 direct = nl * cone / (distance * distance + .0001f) *
                       glm::vec3(frame.color) * (diffuse + specular);
    // At this pixel the 4x4 PCF's horizontal bilinear comparisons are
    // 0.25, 0.75, 1, 1, repeated across four rows: fractional visibility 0.75.
    return glm::vec4((direct * .75f + glm::vec3(frame.ambient) * base + emissive) * .4f,
                     1);
  };
  glm::vec4 zeroRoughness(.24f, 0, 0, 1);
  auto zeroRoughMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &zeroRoughness, 16);
  for (int scenario = 0; scenario < 5; ++scenario) {
    if (scenario == 1) frame.dir = {0, 0, -1, 0};
    if (scenario == 2) {
      frame.dir = {0, 0, 1, 0};
      frame.pos.z = 1000;
    }
    if (scenario == 3) {
      frame.pos.z = 2;
      frame.settings.w = 1;
    }
    if (scenario == 4) {
      frame.color = glm::vec4(0);
      lighting.Image(lightSet, 1, *zeroRoughMap, nearest->vkSampler());
    }
    uniform->copyDataToBuffer(&frame, sizeof(frame));
    uniform->upload();
    submit([&](VkCommandBuffer cmd) {
      transition(cmd, *lit, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      lighting.Begin(cmd, lightFb, {4, 4}, {VkClearValue{}});
      lighting.Bind(cmd, lightSet);
      ctx->vk().vkCmdDraw(cmd, 4, 1, 0, 0);
      lighting.End(cmd);
    });
    auto result = read(*lit, 16 * 16);
    expect(static_cast<const glm::vec4*>(result->map())[pixel], cpuLight(),
           "Reference spotlight/PCF/AO", 3e-5f);
  }
  std::cout << "PASS: spotlight BRDF, cone rejection, distance scaling, "
               "ambient/emissive/AO and fractional PCF\n";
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
  whzengine::OffscreenPass ssao(*ctx);
  ssao.InitCompute(
      shaders + "/ssao.slang",
      {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT},
       {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT},
       {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT},
       {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT},
       {4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT}},
      80);
  auto aoSet = ssao.Allocate();
  ssao.Image(aoSet, 1, *normals, nearest->vkSampler());
  ssao.Image(aoSet, 2, *aoOutput, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
  ssao.Image(aoSet, 3, *depth, nearest->vkSampler(),
             VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
  ssao.Buffer(aoSet, 4, *uniform);
  for (uint32_t scenario = 0; scenario < 6; ++scenario) {
    ssao.Image(aoSet, 0, scenario < 3 ? *outputs[4] : *empty, nearest->vkSampler());
    struct AO {
      glm::mat4 projection = glm::orthoRH_ZO(-1.f, 1.f, -1.f, 1.f, .1f, 10.f);
      glm::uvec2 resolution{4, 4};
      uint32_t frame, pad = 0;
    } constants;
    constants.frame = scenario;
    auto result = ctx->createReadbackBuffer(64, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    submit([&](VkCommandBuffer cmd) {
      transition(cmd, *aoOutput, VK_IMAGE_LAYOUT_GENERAL);
      ssao.Bind(cmd, aoSet);
      ctx->vk().vkCmdPushConstants(cmd, ssao.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                   sizeof(constants), &constants);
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
  ssao.Image(aoSet, 2, *largeAO, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
  std::vector<unsigned char> baseline;
  for (int testCase = 0; testCase < 6; ++testCase) {
    const int scenario = testCase % 3;
    const bool perspective = testCase >= 3;
    glm::mat4 world(1);
    if (scenario > 0) world = glm::translate(world, glm::vec3(123, -456, 200));
    if (scenario == 2) world = glm::rotate(world, .4f, glm::vec3(0, 1, 0));
    std::vector<glm::vec4> positions(32 * 32);
    for (int y = 0; y < 32; ++y)
      for (int x = 0; x < 32; ++x) {
        const float z = y < 16 ? .75f : .5f;
        const float spread = perspective ? (2 - z) * std::tan(glm::radians(30.f)) : 1;
        positions[y * 32 + x] = world * glm::vec4(((x + .5f) / 16 - 1) * spread,
                                                  (1 - (y + .5f) / 16) * spread, z, 1);
      }
    glm::vec4 transformedNormal = world * glm::vec4(0, 0, 1, 0);
    auto positionsMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 32, 32, positions.data(),
                              positions.size() * sizeof(glm::vec4));
    auto normalsMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &transformedNormal, 16);
    frame.view = glm::translate(glm::mat4(1), glm::vec3(0, 0, -2)) * glm::inverse(world);
    uniform->copyDataToBuffer(&frame, sizeof(frame));
    uniform->upload();
    ssao.Image(aoSet, 0, *positionsMap, nearest->vkSampler());
    ssao.Image(aoSet, 1, *normalsMap, nearest->vkSampler());
    struct AO {
      glm::mat4 projection = glm::orthoRH_ZO(-1.f, 1.f, -1.f, 1.f, .1f, 10.f);
      glm::uvec2 resolution{32, 32};
      uint32_t frame = 0, pad = 0;
    } constants;
    if (perspective)
      constants.projection = glm::perspectiveRH_ZO(glm::radians(60.f), 1.f, .1f, 10.f);
    auto result =
        ctx->createReadbackBuffer(32 * 32 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    submit([&](VkCommandBuffer cmd) {
      transition(cmd, *largeAO, VK_IMAGE_LAYOUT_GENERAL);
      ssao.Bind(cmd, aoSet);
      ctx->vk().vkCmdPushConstants(cmd, ssao.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                   sizeof(constants), &constants);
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
    if (scenario == 0) {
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
  ssao.Free(aoSet);

  frame.view = glm::mat4(1);
  uniform->copyDataToBuffer(&frame, sizeof(frame));
  uniform->upload();

  surface[2].z = 0;
  material->copyDataToBuffer(surface.data(), sizeof(surface));
  material->upload();
  drawGeometry();
  std::array<glm::vec4, 4> fallback{
      {{.5f, .5f, .5f, 1}, {0, 0, 1, 1}, {0, 0, 0, 1}, {1, 1, 0, 1}}};
  for (int i = 0; i < 4; ++i) {
    auto result = read(*outputs[i], 16 * 16);
    expect(static_cast<const glm::vec4*>(result->map())[pixel], fallback[i],
           "Reference material fallback");
  }
  lighting.Free(lightSet);
  geometry.Free(set);
  ctx->vk().vkDestroyFramebuffer(ctx->device(), lightFb, nullptr);
  ctx->vk().vkDestroyFramebuffer(ctx->device(), framebuffer, nullptr);
}
