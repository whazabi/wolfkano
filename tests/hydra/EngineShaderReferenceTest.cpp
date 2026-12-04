#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/component_wise.hpp>
#include <iostream>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "core/Buffer.h"
#include "core/DynamicRendering.h"
#include "core/Pipeline.h"
#include "core/ShaderCompiler.h"
#include "core/Sampler.h"
#include "core/Texture.h"
#include "engine/BrdfLut.h"
#include "engine/Camera.h"
#include "engine/EnvironmentPass.h"
#include "engine/FrameData.h"
#include "engine/LightingPass.h"
#include "engine/MeshData.h"
#include "engine/Renderer.h"
#include "engine/SSAOPass.h"
#include "engine/ShadowNearestPass.h"
#include "engine/SamplerTable.h"
#include "engine/SurfaceVertex.h"

namespace {
// A CPU port of bsdf.slang over the lookup table the GPU computed.
constexpr float kPi = 3.14159265359f;

struct BsdfTable {
  int size = 0;
  std::vector<glm::vec4> texels;  // Rows of roughness, columns of NdotV
  // Bilinear and clamped to the edge, like the lighting pass's sampler.
  glm::vec3 operator()(float NdotV, float roughness) const {
    auto at = [&](int i, int j) {
      return glm::vec3(texels[size_t(std::clamp(j, 0, size - 1)) * size +
                              std::clamp(i, 0, size - 1)]);
    };
    const float x = NdotV * size - .5f, y = roughness * size - .5f;
    const int i = int(std::floor(x)), j = int(std::floor(y));
    const float tx = x - i, ty = y - j;
    return glm::mix(glm::mix(at(i, j), at(i + 1, j), tx),
                    glm::mix(at(i, j + 1), at(i + 1, j + 1), tx), ty);
  }
};

// GBufferSurface (gbuffer_pack.slang), without the fields lighting ignores.
struct CpuSurface {
  glm::vec3 baseColor{.8f};
  float specularWeight = 1;
  glm::vec3 specularColor{1};
  float specularF0 = .04f;
  float metallic = 0, roughness = .5f;
  glm::vec3 normal{0, 0, 1};
  float coatWeight = 0, coatRoughness = 0, coatF0 = .04f;
  glm::vec3 coatNormal{0, 0, 1};
  glm::vec3 sheenColor{0};
  float sheenRoughness = .3f, transmission = 0;
};

float DGgx(float nh, float alpha) {
  const float a2 = alpha * alpha, d = nh * nh * (a2 - 1) + 1;
  return a2 / (kPi * d * d);
}
float VSmithCorrelated(float nv, float nl, float alpha) {
  const float a2 = alpha * alpha;
  const float lambdaV = nl * std::sqrt(nv * nv * (1 - a2) + a2);
  const float lambdaL = nv * std::sqrt(nl * nl * (1 - a2) + a2);
  return .5f / std::max(lambdaV + lambdaL, 1e-7f);
}
glm::vec3 FSchlick(glm::vec3 f0, float f90, float vh) {
  return f0 + (f90 - f0) * std::pow(1 - vh, 5.f);
}
float DCharlie(float nh, float sheenRoughness) {
  const float invAlpha = 1 / (sheenRoughness * sheenRoughness);
  const float sin2h = std::max(1 - nh * nh, .0078125f);
  return (2 + invAlpha) * std::pow(sin2h, invAlpha * .5f) / (2 * kPi);
}
float VNeubelt(float nv, float nl) { return 1 / (4 * std::max(nl + nv - nl * nv, 1e-7f)); }
glm::vec3 SpecularAlbedo(glm::vec3 f0, float f90, glm::vec2 ab) {
  return (f0 * ab.x + f90 * ab.y) * (1.f + f0 * (1 / std::max(ab.x + ab.y, 1e-4f) - 1));
}

struct CpuBsdf {
  CpuSurface s;
  glm::vec3 V, f0, compensation, diffuse, transmission, specular, sheenAlbedo;
  float transmissionCompensation, nv, alpha, sheenRoughness, sheenScaling, coatNv, coatAlpha, coatCompensation,
      coatAlbedo, coatScaling;

  CpuBsdf(const CpuSurface& surface, glm::vec3 view, const BsdfTable& table)
      : s(surface), V(view) {
    nv = std::max(glm::dot(s.normal, V), 1e-4f);
    const float roughness = std::max(s.roughness, .04f);
    alpha = roughness * roughness;
    const glm::vec2 ab(table(nv, roughness));
    const glm::vec3 dielectricF0 = s.specularWeight * s.specularF0 * s.specularColor;
    f0 = glm::mix(dielectricF0, s.specularWeight * s.baseColor, s.metallic);
    compensation = 1.f + f0 * (1 / std::max(ab.x + ab.y, 1e-4f) - 1);
    specular = SpecularAlbedo(f0, s.specularWeight, ab);
    const glm::vec3 under = (1 - s.metallic) * s.baseColor *
                            (1.f - SpecularAlbedo(dielectricF0, s.specularWeight, ab));
    diffuse = under * (1 - s.transmission);
    transmission = under * s.transmission;
    transmissionCompensation = 1 / std::max(ab.x + ab.y, 1e-4f);
    sheenRoughness = std::max(s.sheenRoughness, .07f);
    const float sheenE = table(nv, sheenRoughness).z;
    sheenAlbedo = s.sheenColor * sheenE;
    sheenScaling = 1 - glm::compMax(s.sheenColor) * sheenE;
    coatNv = std::max(glm::dot(s.coatNormal, V), 1e-4f);
    const float coatRoughness = std::max(s.coatRoughness, .04f);
    coatAlpha = coatRoughness * coatRoughness;
    const glm::vec2 coatAb(table(coatNv, coatRoughness));
    coatCompensation = 1 + s.coatF0 * (1 / std::max(coatAb.x + coatAb.y, 1e-4f) - 1);
    coatAlbedo = s.coatWeight * SpecularAlbedo(glm::vec3(s.coatF0), 1, coatAb).x;
    coatScaling = 1 - coatAlbedo;
  }

  // Reflected and transmitted radiance per unit incident radiance from L,
  // with the cosine (evaluateBsdf in bsdf.slang).
  glm::vec3 operator()(glm::vec3 L) const {
    const glm::vec3 H = glm::normalize(V + L);
    const float vh = std::clamp(glm::dot(V, H), 0.f, 1.f);
    glm::vec3 result(0);
    const float nl = std::clamp(glm::dot(s.normal, L), 0.f, 1.f);
    const float backNl = -glm::dot(s.normal, L);
    if (backNl > 0 && glm::compMax(transmission) > 0) {
      const glm::vec3 mirrored = L + 2 * backNl * s.normal;
      const float nh = std::clamp(glm::dot(s.normal, glm::normalize(V + mirrored)), 0.f, 1.f);
      result = transmission * (DGgx(nh, alpha) * VSmithCorrelated(nv, backNl, alpha) *
                               transmissionCompensation * backNl * sheenScaling);
    }
    if (nl > 0) {
      const float nh = std::clamp(glm::dot(s.normal, H), 0.f, 1.f);
      const glm::vec3 base = DGgx(nh, alpha) * VSmithCorrelated(nv, nl, alpha) *
                                 FSchlick(f0, s.specularWeight, vh) * compensation +
                             diffuse / kPi;
      const glm::vec3 sheen =
          s.sheenColor * DCharlie(nh, sheenRoughness) * VNeubelt(nv, nl);
      result += (base * sheenScaling + sheen) * nl;
    }
    result *= coatScaling;
    const float coatNl = std::clamp(glm::dot(s.coatNormal, L), 0.f, 1.f);
    if (s.coatWeight > 0 && coatNl > 0) {
      const float coatNh = std::clamp(glm::dot(s.coatNormal, H), 0.f, 1.f);
      result += s.coatWeight * DGgx(coatNh, coatAlpha) *
                VSmithCorrelated(coatNv, coatNl, coatAlpha) *
                FSchlick(glm::vec3(s.coatF0), 1, vh).x * coatCompensation * coatNl;
    }
    return result;
  }

  glm::vec3 Ambient(glm::vec3 specularRadiance, glm::vec3 coatRadiance,
                    glm::vec3 transmittedRadiance, glm::vec3 diffuseRadiance,
                    float specularOcclusion) const {
    const glm::vec3 base = specular * specularRadiance * specularOcclusion +
                           diffuse * diffuseRadiance + transmission * transmittedRadiance;
    return (base * sheenScaling + sheenAlbedo * diffuseRadiance) * coatScaling +
           coatAlbedo * coatRadiance * specularOcclusion;
  }
};

// The lookup table's texel at (NdotV, roughness), integrated in double with
// the midpoint rule over the directions of light rather than by sampling
// like brdf_lut.slang.
glm::dvec3 IntegrateBsdfTable(double nv, double roughness) {
  constexpr int thetaSteps = 512, phiSteps = 1024;
  constexpr double pi = 3.14159265358979323846;
  constexpr double dTheta = pi / 2 / thetaSteps, dPhi = 2 * pi / phiSteps;
  const glm::dvec3 V(std::sqrt(1 - nv * nv), 0, nv);
  const double a2 = std::pow(roughness, 4);
  const double sheenRoughness = std::max(roughness, .07);
  const double invAlpha = 1 / (sheenRoughness * sheenRoughness);
  double a = 0, b = 0, e = 0;
  for (int i = 0; i < thetaSteps; ++i) {
    const double theta = (i + .5) * dTheta, nl = std::cos(theta);
    const double solidAngle = std::sin(theta) * dTheta * dPhi;
    for (int j = 0; j < phiSteps; ++j) {
      const double phi = (j + .5) * dPhi;
      const glm::dvec3 L(std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi), nl);
      const glm::dvec3 H = glm::normalize(V + L);
      const double nh = H.z, vh = std::clamp(glm::dot(V, H), 0., 1.);
      const double d = nh * nh * (a2 - 1) + 1;
      const double ggx = a2 / (pi * d * d) * .5 /
                         (nl * std::sqrt(nv * nv * (1 - a2) + a2) +
                          nv * std::sqrt(nl * nl * (1 - a2) + a2)) *
                         nl * solidAngle;
      const double fc = std::pow(1 - vh, 5);
      a += (1 - fc) * ggx;
      b += fc * ggx;
      const double charlie = (2 + invAlpha) *
                             std::pow(std::max(1 - nh * nh, .0078125), invAlpha * .5) / (2 * pi);
      e += charlie / (4 * (nl + nv - nl * nv)) * nl * solidAngle;
    }
  }
  return {a, b, std::min(e, 1.)};
}

// A surface packed into the G-buffer's RT2, RT3 and RT4 (gbuffer_pack.slang),
// with its fields quantized as lighting decodes them.
struct PackedSurface {
  CpuSurface s;
  glm::vec4 rt2, rt3;
  glm::uvec4 rt4;
};

PackedSurface PackSurface(CpuSurface s, glm::vec3 emission) {
  auto oct = [](glm::vec3 v) {
    v /= std::abs(v.x) + std::abs(v.y) + std::abs(v.z);
    glm::vec2 p(v);
    if (v.z < 0)
      p = (1.f - glm::abs(glm::vec2(p.y, p.x))) *
          glm::vec2(p.x >= 0 ? 1.f : -1.f, p.y >= 0 ? 1.f : -1.f);
    return p;
  };
  auto unorm8 = [](glm::vec3 rgb, float a) {
    const glm::uvec4 v(glm::round(glm::clamp(glm::vec4(rgb, a), 0.f, 1.f) * 255.f));
    return v.x | v.y << 8 | v.z << 16 | v.w << 24;
  };
  auto quantize8 = [](glm::vec3 v) { return glm::round(v * 255.f) / 255.f; };
  const glm::ivec2 coat(glm::round(oct(glm::normalize(s.coatNormal)) * 32767.f));
  PackedSurface p;
  p.rt2 = glm::vec4(emission, s.coatRoughness);
  p.rt3 = glm::vec4(s.metallic, s.roughness, s.specularF0, s.coatWeight);
  const uint32_t coatF0 = uint32_t(std::round(s.coatF0 * 65535.f));
  p.rt4 = {unorm8(s.specularColor, 0), unorm8(s.sheenColor, s.sheenRoughness),
           (uint32_t(coat.x) & 0xffffu) | uint32_t(coat.y) << 16,
           uint32_t(std::round(s.transmission * 255.f)) | 255u << 8 | coatF0 << 16};
  s.specularColor = quantize8(s.specularColor);
  s.sheenColor = quantize8(s.sheenColor);
  s.sheenRoughness = std::round(s.sheenRoughness * 255.f) / 255.f;
  s.transmission = std::round(s.transmission * 255.f) / 255.f;
  s.coatF0 = coatF0 / 65535.f;
  glm::vec3 n(glm::vec2(coat) / 32767.f, 0);
  n.z = 1 - std::abs(n.x) - std::abs(n.y);
  const float t = std::max(-n.z, 0.f);
  n.x += n.x >= 0 ? -t : t;
  n.y += n.y >= 0 ? -t : t;
  s.coatNormal = glm::normalize(n);
  p.s = s;
  return p;
}
}  // namespace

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
  // Direct radiance passes through a half-float target: about 1e-3 relative error.
  auto halfTolerance = [](glm::vec4 expected) {
    return 1e-3f * std::max(1.f, glm::compMax(glm::abs(glm::vec3(expected))));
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
  // gbuffer_pack.slang: octahedral normals, RT1 (shading, geometric) and RT3
  // (metallic, roughness, dielectric F0, coat weight).
  auto octEncode = [](glm::vec3 v) {
    v /= std::abs(v.x) + std::abs(v.y) + std::abs(v.z);
    glm::vec2 p(v);
    if (v.z < 0)
      p = (1.f - glm::abs(glm::vec2(p.y, p.x))) *
          glm::vec2(p.x >= 0 ? 1.f : -1.f, p.y >= 0 ? 1.f : -1.f);
    return p;
  };
  auto normalsTexel = [&](glm::vec3 shading, glm::vec3 geometric) {
    return glm::vec4(octEncode(glm::normalize(shading)), octEncode(glm::normalize(geometric)));
  };
  auto materialTexel = [](float metallic, float roughness) {
    return glm::vec4(metallic, roughness, .04f, 0);
  };
  whzengine::detail::FrameData frame;
  frame.settings.y = 1.f;
  frame.settings.w = .001f;
  // Lighting and SSAO reconstruct world positions from camera depth through
  // frame.camera and frame.inverseViewRotationProjection (frame.slang).
  auto useCamera = [&](const glm::mat4& projection, const glm::mat4& view) {
    frame.view = view;
    frame.camera = glm::inverse(view)[3];
    frame.inverseViewRotationProjection = glm::mat4(glm::inverse(
        glm::dmat4(projection) * glm::dmat4(glm::dmat3(glm::dmat4(view)))));
  };
  // The lighting camera: orthographic at (0, 0, 2) looking down -Z, whose
  // reversed depth 0.25 lies on the G-buffer quad's plane z = 0.5. Each pixel
  // of the 4x4 targets then reconstructs the position the G-buffer stores.
  const glm::mat4 lightingProjection =
      whzengine::OrthographicProjection(-1, 1, -1, 1, .5, 11. / 6.);
  useCamera(lightingProjection, glm::translate(glm::mat4(1), glm::vec3(0, 0, -2)));
  frame.view = glm::mat4(1);
  frame.ambientCount = {.03f, .12f, .24f, 1};
  auto& light = frame.lights[0];
  light.position = {0, 0, 2, whzengine::RenderLight::Spot};
  light.direction = {0, 0, 1, 0};
  light.color = {.0004f, .0002f, .0001f, 0};
  light.cone = {.34f, .86f, 0, 0};
  // Orthographic shadow depth z, reversed like the engine's: points nearer
  // the light above have larger depth (the receiver plane z = 0.5 has 0.5).
  light.shadowVp[0] = glm::mat4(1);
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
  // One default-shader record: header, then its parameter block.
  struct {
    whzengine::MaterialHeader header;
    whzengine::DefaultMaterialParams params;
  } surface;
  surface.header.baseColor = glm::vec4(1);
  surface.header.emission = glm::vec4(0, 0, 0, .3f);  // a: metallic
  surface.header.roughness = .7f;
  surface.header.paramOffset = sizeof(whzengine::MaterialHeader);
  surface.params.textures = {0, 1, 2, 3};  // base color, metal-rough, normal, emissive
  static_assert(sizeof(surface) == 96);
  constexpr auto storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  auto material = buffer(&surface, sizeof(surface), storage);
  constexpr auto vertexStage = VK_SHADER_STAGE_VERTEX_BIT;
  constexpr auto fragmentStage = VK_SHADER_STAGE_FRAGMENT_BIT;
  // Keep full precision for the numerical G-buffer and lighting assertions;
  // RT4 is the packed integer target.
  std::vector<VkFormat> formats(4, VK_FORMAT_R32G32B32A32_SFLOAT);
  formats.push_back(VK_FORMAT_R32G32B32A32_UINT);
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
          {2, {{0, VK_DESCRIPTOR_TYPE_SAMPLER, whzengine::kSamplerTableSize,
                fragmentStage}}},
          {3, {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5, vertexStage | fragmentStage},
               {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, fragmentStage},
               {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, vertexStage}}},
      },
      .vertexShader = geometryVertex,
      .fragmentShader = geometryFragment,
      .pushConstants = {{vertexStage, 0, sizeof(uint32_t)}},  // GBufferDraw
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
  // Every sampler-table entry: the 1x1 textures sample alike with any of them.
  const std::vector<VkDescriptorImageInfo> samplerTable(whzengine::kSamplerTableSize,
                                                        {nearest->vkSampler()});
  std::vector<std::shared_ptr<whzcore::Texture>> outputs;
  std::vector<VkImageView> views;
  for (auto format : formats) {
    outputs.push_back(image(format, 4, 4, nullptr, 0));
    views.push_back(outputs.back()->vkImageView());
  }
  auto depth = image(VK_FORMAT_D32_SFLOAT, 4, 4, nullptr, 0);
  // Batch vertices: a position stream and packed attributes (SurfaceVertex.h).
  std::array<glm::vec3, 4> positions{};
  std::array<whzengine::SurfaceAttributes, 4> attributes{};
  for (int i = 0; i < 4; ++i) {
    positions[i] = {i & 1 ? 1.f : -1.f, i & 2 ? 1.f : -1.f, .5f};
    attributes[i] = {whzengine::PackNormal({0, 0, 1}), whzengine::PackTangent({1, 0, 0, 1}),
                     glm::vec2(0)};
  }
  auto vertex = buffer(positions.data(), sizeof(positions), storage);
  auto attribute = buffer(attributes.data(), sizeof(attributes), storage);
  const std::array<uint32_t, 6> indices{0, 1, 2, 2, 1, 3};
  auto index = buffer(indices.data(), sizeof(indices), storage | VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
  const whzengine::SurfaceDrawCommand draw{{indices.size(), 1, 0, 0, 0}, 1, 0, 0};
  auto drawBuffer = buffer(&draw, sizeof(draw), storage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
  const std::array<glm::ivec2, 2> pickingIds{{{-1, -1}, {17, 42}}};
  auto ids = buffer(pickingIds.data(), sizeof(pickingIds), storage);
  const std::array<VkDescriptorBufferInfo, 5> geometryBuffers{{
      {vertex->vkBuffer(), 0, vertex->size()},
      {index->vkBuffer(), 0, index->size()},
      {drawBuffer->vkBuffer(), 0, drawBuffer->size()},
      {material->vkBuffer(), 0, material->size()},
      {attribute->vkBuffer(), 0, attribute->size()},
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
                                     samplerTable),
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
      const uint32_t first = 0;
      geometry->updatePushConstants(cmd, vertexStage, sizeof(first), &first);
      ctx->vk().vkCmdDrawIndexedIndirect(cmd, drawBuffer->vkBuffer(), 0, 1, sizeof(draw));
      ctx->vk().vkCmdEndRendering(cmd);
    });
  };
  drawGeometry();
  constexpr size_t pixel = 2 * 4 + 2;
  const glm::vec3 normal(.2f, .4f, std::sqrt(.8f));
  const glm::vec3 position(.25f, -.25f, .5f);
  const glm::vec3 faceNormal(0, 0, 1);
  // Base color and specular weight, normals, emission and coat roughness,
  // metallic/roughness/F0/coat weight.
  std::array<glm::vec4, 4> expected{{glm::vec4(glm::vec3(texels[0]), 1),
                                     normalsTexel(normal, faceNormal),
                                     glm::vec4(glm::vec3(texels[3]), 0),
                                     materialTexel(.24f, .35f)}};
  for (int i = 0; i < 4; ++i) {
    auto result = read(*outputs[i], 16 * 16);
    expect(static_cast<const glm::vec4*>(result->map())[pixel], expected[i], "G-buffer");
  }
  {
    // RT4 defaults: white specular color, no flags, no sheen (roughness
    // 0.3, 76 / 255), the shading normal as coat normal, no transmission, opaque,
    // coat F0 0.04 as unorm16.
    auto result = read(*outputs[4], 16 * 16);
    const glm::uvec4 layers = static_cast<const glm::uvec4*>(result->map())[pixel];
    auto snorm16 = [](uint32_t bits) { return std::max(float(int16_t(bits)) / 32767.f, -1.f); };
    const glm::vec2 coat(snorm16(layers.z & 0xffff), snorm16(layers.z >> 16));
    if (layers.x != 0x00ffffffu || layers.y != (76u << 24) || (layers.w & 0xffffu) != 0xff00u ||
        std::abs(float(layers.w >> 16) / 65535.f - .04f) > 1e-4f ||
        glm::length(coat - octEncode(normal)) > 1e-4f)
      throw std::runtime_error("G-buffer RT4 defaults differ");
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

  // SSAO input: a zero bent normal selects the surface normal.
  glm::vec4 ao(0, 0, 0, .4f);
  auto aoMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &ao, 16);
  glm::vec4 noIndirect(0);
  auto indirectMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &noIndirect, 16);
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
  auto directLighting = lightingPass.directPipeline();
  auto lightSet = lighting->allocateDescriptorSet();
  auto radiance = image(whzengine::LightingPass::radianceFormat, 4, 4, nullptr, 0);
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
  lighting->updateImageDescriptor(lightSet, 13, sampled, *shadow, nearest->vkSampler(),
                                  VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
  // The nearest-occluder pyramid of the bound shadow map, for PCSS.
  whzengine::ShadowNearestPass shadowNearestPass;
  shadowNearestPass.init(ctx, shaders);
  std::vector<std::shared_ptr<whzengine::ShadowNearestPass::Pyramid>> shadowPyramids;
  auto bindShadowPyramid = [&](const std::shared_ptr<whzcore::Texture>& shadowMap) {
    auto pyramid = shadowNearestPass.create(shadowMap);
    submit([&](VkCommandBuffer cmd) { shadowNearestPass.record(cmd, *pyramid, true); });
    const VkDescriptorImageInfo info{shadowNearestPass.sampler().vkSampler(),
                                     pyramid->sampledView, VK_IMAGE_LAYOUT_GENERAL};
    const auto write =
        whzcore::Pipeline::imageDescriptorWrite(lightSet, 15, sampled, std::span(&info, 1));
    lighting->updateDescriptorSets(std::span(&write, 1));
    shadowPyramids.push_back(std::move(pyramid));
  };
  bindShadowPyramid(shadow);
  // The BSDF's lookup table, and its texels for the CPU references.
  whzengine::BrdfLut brdfLut;
  brdfLut.init(*ctx, shaders);
  submit([&](VkCommandBuffer cmd) { brdfLut.record(cmd); });
  lighting->updateImageDescriptor(lightSet, 14, sampled, *brdfLut.texture(), brdfLut.sampler());
  BsdfTable table;
  {
    constexpr int size = whzengine::BrdfLut::size;
    auto texels = read(*brdfLut.texture(), size * size * 4 * sizeof(uint16_t));
    const auto* halves = static_cast<const uint16_t*>(texels->map());
    table.size = size;
    for (int i = 0; i < size * size; ++i) {
      glm::vec4 texel;
      for (int c = 0; c < 4; ++c) texel[c] = glm::unpackHalf1x16(halves[i * 4 + c]);
      table.texels.push_back(texel);
    }
  }
  // A constant dome image for the background and world probe.
  whzengine::EnvironmentPass environmentPass;
  environmentPass.init(ctx, shaders);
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
  lighting->updateImageDescriptor(lightSet, 9, sampled, *environment->background,
                                  environmentPass.cubeSampler());
  lighting->updateImageDescriptor(lightSet, 10, sampled, *indirectMap, nearest->vkSampler());
  lighting->updateImageDescriptor(lightSet, 11, sampled, *radiance, nearest->vkSampler());
  lighting->updateImageDescriptor(lightSet, 12, sampled, *environment->probe,
                                  environmentPass.cubeSampler());
  const std::array lightViews{lit->vkImageView()};
  const std::array radianceViews{radiance->vkImageView()};
  // Jimenez multi-bounce visibility, as in lighting.slang.
  auto multiBounce = [](float visibility, glm::vec3 albedo) {
    const glm::vec3 a = 2.0404f * albedo - .3324f, b = -4.7951f * albedo + .6417f,
                    c = 2.7552f * albedo + .6903f;
    return glm::clamp(glm::max(glm::vec3(visibility), ((visibility * a + b) * visibility + c) * visibility),
                      0.f, 1.f);
  };
  // The G-buffer fixture's surface as lighting decodes it: RT4 defaults
  // quantized (sheen roughness 76 / 255, coat F0 as unorm16).
  CpuSurface referenceSurface;
  referenceSurface.baseColor = glm::vec3(texels[0]);
  referenceSurface.metallic = .24f;
  referenceSurface.roughness = .35f;
  referenceSurface.normal = referenceSurface.coatNormal = normal;
  referenceSurface.sheenRoughness = 76.f / 255.f;
  referenceSurface.coatF0 = std::round(.04f * 65535.f) / 65535.f;
  auto cpuLight = [&](float visibility = .75f, const CpuSurface* surface = nullptr) {
    const CpuSurface& s = surface ? *surface : referenceSurface;
    const glm::vec3 base(s.baseColor), emissive(texels[3]);
    const glm::vec3 V = glm::normalize(glm::vec3(0, 0, 2) - position);
    const glm::vec3 L = glm::normalize(glm::vec3(light.position) - position);
    float distance = glm::length(glm::vec3(light.position) - position) * frame.settings.w;
    float cone = glm::smoothstep(light.cone.x, light.cone.y,
                                 glm::dot(glm::normalize(glm::vec3(light.direction)), L));
    glm::vec3 direct = cone / (distance * distance + .0001f) * glm::vec3(light.color) *
                       CpuBsdf(s, V, table)(L);
    // At this pixel the 4x4 PCF's horizontal bilinear comparisons are
    // 0.25, 0.75, 1, 1, repeated across four rows: fractional visibility 0.75.
    // Horizon visibility (0.4) occludes only the ambient fill.
    return glm::vec4(direct * visibility + emissive +
                         glm::vec3(frame.ambientCount) * base * multiBounce(ao.w, base),
                     1);
  };
  auto drawLighting = [&] {
    uniform->copyDataToBuffer(&frame, sizeof(frame));
    uniform->upload();
    submit([&](VkCommandBuffer cmd) {
      transition(cmd, *radiance, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      DynamicRendering::beginRenderingCmd(ctx->vk(), cmd, {4, 4}, radianceViews, VK_NULL_HANDLE);
      directLighting->bind(cmd);
      directLighting->bindDescriptorSets(cmd, std::span(&lightSet, 1));
      ctx->vk().vkCmdDraw(cmd, 4, 1, 0, 0);
      ctx->vk().vkCmdEndRendering(cmd);
      transition(cmd, *radiance, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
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
  glm::vec4 zeroRoughness = materialTexel(.24f, 0);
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
           "Reference spotlight/PCF/AO", halfTolerance(cpuLight()));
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

  // Coat over sheen over a tinted dielectric/metal base, and thin-walled
  // transmission, on the reference surface's base color and normal.
  std::vector<PackedSurface> layered;
  {
    CpuSurface coated = referenceSurface;
    coated.specularColor = {1, .8f, .6f};
    coated.coatWeight = .8f;
    coated.coatRoughness = .2f;
    coated.coatF0 = .06f;
    coated.coatNormal = glm::normalize(glm::vec3(.1f, -.2f, 1));
    coated.sheenColor = {.5f, .3f, .2f};
    coated.sheenRoughness = .4f;
    layered.push_back(PackSurface(coated, glm::vec3(texels[3])));
    CpuSurface thin = referenceSurface;
    thin.metallic = 0;
    thin.transmission = .6f;
    layered.push_back(PackSurface(thin, glm::vec3(texels[3])));
  }
  std::vector<std::shared_ptr<whzcore::Texture>> layeredMaps;
  for (const auto& p : layered) {
    layeredMaps.push_back(image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &p.rt2, 16));
    layeredMaps.push_back(image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &p.rt3, 16));
    layeredMaps.push_back(image(VK_FORMAT_R32G32B32A32_UINT, 1, 1, &p.rt4, 16));
  }
  // Binds layered surface i, or the G-buffer fixture's targets for -1.
  auto bindLayered = [&](int i) {
    std::array<whzcore::Texture*, 3> maps{outputs[2].get(), outputs[3].get(), outputs[4].get()};
    if (i >= 0)
      for (int k = 0; k < 3; ++k) maps[k] = layeredMaps[i * 3 + k].get();
    lighting->updateImageDescriptor(lightSet, 7, sampled, *maps[0], nearest->vkSampler());
    lighting->updateImageDescriptor(lightSet, 1, sampled, *maps[1], nearest->vkSampler());
    lighting->updateImageDescriptor(lightSet, 4, sampled, *maps[2], nearest->vkSampler());
  };
  {
    using whzengine::EnvironmentPass;
    // A constant dome has no suns; all of it lights through the world probe.
    const auto& uniformDome = environment->lighting;
    if (!uniformDome.suns.empty())
      throw std::runtime_error("Uniform dome produced suns");
    for (glm::vec3 n : {glm::vec3(0, 1, 0), glm::vec3(0, 0, -1), glm::normalize(glm::vec3(1, -1, 1))})
      expect(glm::vec4(EnvironmentPass::Irradiance(uniformDome, n), 1),
             glm::vec4(glm::vec3(sky) * glm::pi<float>(), 1), "Uniform dome irradiance", .05f);

    // Bright spots become suns, brightest first. Like EEVEE's sun threshold,
    // each sun takes the radiance above the threshold; its texels keep the rest.
    constexpr int width = 256, height = 128;
    std::vector<float> spots(size_t(width) * height * 4, 0.f);
    for (size_t i = 0; i < spots.size(); i += 4)
      spots[i] = spots[i + 1] = spots[i + 2] = .1f;
    auto rowSolidAngle = [&](int y) {
      return 2 * glm::pi<double>() / width *
             (std::cos(glm::pi<double>() * y / height) -
              std::cos(glm::pi<double>() * (y + 1) / height));
    };
    auto paint = [&](int x0, int y0, int size, float value) {
      double solidAngle = 0;
      for (int y = y0; y < y0 + size; ++y)
        for (int x = x0; x < x0 + size; ++x) {
          float* p = &spots[(size_t(y) * width + x) * 4];
          p[0] = p[1] = p[2] = value;
          solidAngle += rowSolidAngle(y);
        }
      return std::pair{float(solidAngle), value};
    };
    // The image center faces +Z, u = 0.25 faces +X and v = 0.25 is 45 degrees up.
    const auto strong = paint(127, 31, 2, 5000.f), weak = paint(63, 63, 2, 400.f);
    // Too dim relative to the image mean to become a sun.
    paint(10, 100, 2, .5f);
    double total = 0;
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x) total += spots[(size_t(y) * width + x) * 4] * rowSolidAngle(y);
    const auto extracted = EnvironmentPass::Extract(spots, width, height);
    if (extracted.suns.size() != 2) throw std::runtime_error("Expected two dome suns");
    const glm::vec3 up45(0, std::sqrt(.5f), std::sqrt(.5f));
    if (glm::dot(extracted.suns[0].direction, up45) < .999f ||
        glm::dot(extracted.suns[1].direction, glm::vec3(1, 0, 0)) < .999f)
      throw std::runtime_error("Dome suns point in the wrong directions");
    for (auto [sun, spot, name] : {std::tuple{extracted.suns[0], strong, "Strong dome sun"},
                                   std::tuple{extracted.suns[1], weak, "Weak dome sun"}}) {
      const float expected = (spot.second - extracted.threshold) * spot.first;
      expect(glm::vec4(sun.irradiance, 1), glm::vec4(glm::vec3(expected), 1), name,
             1e-3f * expected);
    }
    // Suns and residual together keep the image's energy: the residual's
    // band-zero irradiance is pi * 0.282095 times its integrated radiance.
    const float residual = extracted.irradiance[0].r / (glm::pi<float>() * .282095f);
    const float suns = extracted.suns[0].irradiance.r + extracted.suns[1].irradiance.r;
    if (std::abs(residual + suns - float(total)) > 1e-3f * float(total))
      throw std::runtime_error("Dome sun extraction does not conserve energy");

    // A speck above the threshold that would barely light the scene stays in the world.
    {
      std::vector<float> overcast(size_t(width) * height * 4, .1f);
      overcast[(size_t(64) * width + 100) * 4] = 2.f;
      if (!EnvironmentPass::Extract(overcast, width, height).suns.empty())
        throw std::runtime_error("A negligible bright speck became a dome sun");
    }

    // At most five suns are extracted.
    for (int k = 0; k < 7; ++k) paint(8 + k * 32, 60, 2, 1000.f + k);
    if (EnvironmentPass::Extract(spots, width, height).suns.size() != EnvironmentPass::maxSuns)
      throw std::runtime_error("Dome sun count is not capped");

    // World lighting of the uniform dome: diffuse irradiance from spherical
    // harmonics and specular from the prefiltered probe, both occluded by the
    // SSAO, plus its indirect light. Scene lights are off.
    lighting->updateImageDescriptor(lightSet, 1, sampled, *outputs[3], nearest->vkSampler());
    glm::vec4 bounce(.05f, .1f, .2f, 0);
    auto bounceMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &bounce, 16);
    lighting->updateImageDescriptor(lightSet, 10, sampled, *bounceMap, nearest->vkSampler());
    frame = referenceFrame;
    frame.settings.y = 0.f;
    frame.ambientCount = {0, 0, 0, 0};
    frame.dome.scaleMips = {2, 2, 2, EnvironmentPass::probeMips};
    frame.dome.rotation = glm::rotate(glm::mat4(1), .7f, glm::vec3(0, 1, 0));
    for (int k = 0; k < 9; ++k) frame.dome.irradiance[k] = glm::vec4(uniformDome.irradiance[k], 0);
    const glm::vec3 base(texels[0]), emissive(texels[3]);
    const float roughness = .35f;
    const glm::vec3 V = glm::normalize(glm::vec3(0, 0, 2) - position);
    const CpuBsdf bsdf(referenceSurface, V, table);
    const glm::vec3 radiance = glm::vec3(sky) * 2.f;
    const glm::vec3 world =
        2.f * EnvironmentPass::Irradiance(uniformDome, glm::mat3(frame.dome.rotation) * normal) /
        glm::pi<float>();
    const float specularOcclusion = std::clamp(
        std::pow(bsdf.nv + ao.w, std::exp2(-16 * roughness - 1)) - 1 + ao.w, 0.f, 1.f);
    const glm::vec3 dome =
        bsdf.Ambient(radiance, glm::vec3(0), glm::vec3(0),
                     world * multiBounce(ao.w, base) + glm::vec3(bounce), specularOcclusion);
    auto result = drawLighting();
    expect(static_cast<const glm::vec4*>(result->map())[pixel], glm::vec4(dome + emissive, 1),
           "Dome world lighting", 2e-3f);
    // The uniform probe sends the same radiance along the coat's reflection
    // and through thin-walled surfaces.
    for (int i = 0; i < int(layered.size()); ++i) {
      bindLayered(i);
      const CpuBsdf layeredBsdf(layered[i].s, V, table);
      const float occlusion = std::clamp(
          std::pow(layeredBsdf.nv + ao.w, std::exp2(-16 * roughness - 1)) - 1 + ao.w, 0.f, 1.f);
      const glm::vec3 expected = layeredBsdf.Ambient(
          radiance, radiance, radiance, world * multiBounce(ao.w, base) + glm::vec3(bounce),
          occlusion);
      auto layeredResult = drawLighting();
      expect(static_cast<const glm::vec4*>(layeredResult->map())[pixel],
             glm::vec4(expected + emissive, 1),
             i == 0 ? "Dome lighting of coat and sheen" : "Dome lighting of transmission",
             2e-3f);
    }
    bindLayered(-1);
    lighting->updateImageDescriptor(lightSet, 10, sampled, *indirectMap, nearest->vkSampler());

    // Background pixels show the dome image along the view ray.
    frame.dome.flags.x = 1;
    // Background pixels keep the camera's clear depth (0, reversed).
    const std::array<float, 16> clearDepth{};
    auto emptyDepth = image(VK_FORMAT_D32_SFLOAT, 4, 4, clearDepth.data(), sizeof(clearDepth));
    lighting->updateImageDescriptor(lightSet, 3, sampled, *emptyDepth, nearest->vkSampler(),
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    auto background = drawLighting();
    expect(static_cast<const glm::vec4*>(background->map())[pixel], glm::vec4(radiance, 1),
           "Dome background", 1e-3f);

    // Minified background detail filters to its mean instead of aliasing: one
    // bright column in eight (mean 1), seen through a 120-degree view where a
    // pixel spans about 30 degrees. A full-resolution lookup returns 0 or 8.
    whzengine::DecodedImage dots;
    dots.width = 1024;
    dots.height = 512;
    dots.floatingPoint = true;
    for (int y = 0; y < dots.height; ++y)
      for (int x = 0; x < dots.width; ++x) {
        const float value = x % 8 == 0 ? 8.f : 0.f;
        dots.floats.insert(dots.floats.end(), {value, value, value, 1.f});
      }
    auto dotted = environmentPass.create(dots);
    submit([&](VkCommandBuffer cmd) { environmentPass.record(cmd, *dotted, environmentUploads); });
    if (dotted->background->vkExtents().width != 256 ||
        dotted->background->numMipLevels() != 9) {
      std::cerr << "Dome background cube should be a quarter of the image width with "
                   "a full mip chain\n";
      return 1;
    }
    lighting->updateImageDescriptor(lightSet, 9, sampled, *dotted->background,
                                    environmentPass.cubeSampler());
    frame.inverseViewRotationProjection =
        glm::inverse(glm::perspective(glm::radians(120.f), 1.f, .1f, 100.f));
    auto minified = drawLighting();
    const auto* minifiedPixels = static_cast<const glm::vec4*>(minified->map());
    for (int i = 0; i < 16; ++i)
      expect(minifiedPixels[i], glm::vec4(glm::vec3(frame.dome.scaleMips), 1),
             "Minified dome background", .15f * frame.dome.scaleMips.x);
    lighting->updateImageDescriptor(lightSet, 9, sampled, *environment->background,
                                    environmentPass.cubeSampler());
    lighting->updateImageDescriptor(lightSet, 3, sampled, *cameraDepth, nearest->vkSampler(),
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
  }
  std::cout << "PASS: dome sun extraction, energy split, world probe lighting and background\n";
  frame = referenceFrame;
  for (int i = 0; i < int(layered.size()); ++i) {
    bindLayered(i);
    auto result = drawLighting();
    const glm::vec4 expected = cpuLight(.75f, &layered[i].s);
    expect(static_cast<const glm::vec4*>(result->map())[pixel], expected,
           i == 0 ? "Spotlight on coat and sheen" : "Spotlight on transmission",
           halfTolerance(expected));
  }
  {
    // Thin-walled transmission of a light behind the surface: the spotlight
    // mirrored through the shaded point, shadows off. Without transmission
    // the pixel would get no direct light at all.
    bindLayered(1);
    frame.settings.y = 0.f;
    light.position = glm::vec4(2.f * position - glm::vec3(light.position), light.position.w);
    light.direction = glm::vec4(-glm::vec3(light.direction), light.direction.w);
    auto result = drawLighting();
    const glm::vec4 expected = cpuLight(1.f, &layered[1].s);
    const glm::vec4 unlit = cpuLight(0.f, &layered[1].s);
    if (expected.r < unlit.r * 1.5f)
      throw std::runtime_error("The back-lit fixture should be dominated by transmitted light");
    expect(static_cast<const glm::vec4*>(result->map())[pixel], expected,
           "Spotlight behind transmission", halfTolerance(expected));
    frame = referenceFrame;
  }
  bindLayered(-1);
  std::cout << "PASS: coat, sheen, specular color and transmission (front and back lit) "
               "against the CPU BSDF\n";
  {
    // The table against a dense double-precision integration. The grid
    // resolves GGX lobes from roughness 0.16; smoother ones reflect nearly
    // everything, so A + B is about 1 (0.99 at grazing views, from masking).
    for (int j : {8, 20, 40, 80, 127})
      for (int i : {4, 32, 70, 127}) {
        // There the lobe lies on the horizon, beyond the grid's resolution.
        if (j == 20 && i == 4) continue;
        const double nv = (i + .5) / table.size, roughness = (j + .5) / table.size;
        glm::vec3 reference(IntegrateBsdfTable(nv, roughness));
        glm::vec3 texel(table.texels[size_t(j) * table.size + i]);
        if (j == 8) {
          texel = {texel.x + texel.y, 0, texel.z};
          reference = {1, 0, reference.z};
        }
        // The table's importance samples converge slowest at grazing views.
        expect(glm::vec4(texel, 1), glm::vec4(reference, 1), "BRDF lookup table",
               j == 8 ? 1.5e-2f : 5e-3f);
      }
    // White furnace: white lobes reflect (and transmit) all the energy of a
    // uniform environment, directly integrated over the sphere and through
    // the ambient path.
    whzcore::ShaderCompiler compiler({shaders});
    const auto spirv = compiler.compile("furnace_test", R"(
#include "bsdf.slang"
[[vk::binding(0, 0)]] Sampler2D brdfLut;
[[vk::binding(1, 0)]] RWStructuredBuffer<float2> energy;
// x: roughness, y: NdotV, z: white metal, dielectric, dielectric under
// sheen, under coat, under both, fully transmissive, and half transmissive
// under coat.
[shader("compute")]
[numthreads(4, 4, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  const float roughness = 0.25 + 0.25 * float(id.x);
  const float NdotV = 0.2 + 0.25 * float(id.y);
  GBufferSurface s = defaultGBufferSurface(float3(0.0, 0.0, 1.0));
  s.baseColor = float3(1.0);
  s.roughness = roughness;
  if (id.z == 0) s.metallic = 1.0;
  if (id.z == 2 || id.z == 4) {
    s.sheenColor = float3(1.0);
    s.sheenRoughness = roughness;
  }
  if (id.z == 3 || id.z == 4 || id.z == 6) {
    s.coatWeight = 1.0;
    s.coatRoughness = roughness;
  }
  if (id.z == 5) s.transmission = 1.0;
  if (id.z == 6) s.transmission = 0.5;
  const float3 V = float3(sqrt(1.0 - NdotV * NdotV), 0.0, NdotV);
  const BsdfSetup b = setupBsdf(s, V, brdfLut);
  // The whole sphere: transmission passes light from behind.
  const uint thetaSteps = 512, phiSteps = 512;
  const float dTheta = bsdfPi / float(thetaSteps), dPhi = 2.0 * bsdfPi / float(phiSteps);
  float sum = 0.0;
  for (uint i = 0; i < thetaSteps; ++i) {
    const float theta = (float(i) + 0.5) * dTheta;
    float row = 0.0;
    for (uint j = 0; j < phiSteps; ++j) {
      const float phi = (float(j) + 0.5) * dPhi;
      row += evaluateBsdf(b, float3(sin(theta) * cos(phi), sin(theta) * sin(phi), cos(theta))).r;
    }
    sum += row * sin(theta);
  }
  energy[(id.z * 4 + id.y) * 4 + id.x] = float2(
      sum * dTheta * dPhi, evaluateAmbient(b, float3(1.0), float3(1.0), float3(1.0),
                                           float3(1.0), 1.0).r);
}
)", "main");
    constexpr auto computeStage = VK_SHADER_STAGE_COMPUTE_BIT;
    auto furnace = ctx->createComputePipeline({
        .sets = {{0,
                  {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, computeStage},
                   {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, computeStage}}}},
        .computeShader = ctx->createShaderModule(spirv, computeStage, "main"),
        .descriptorSetMode = Pipeline::DescriptorSetMode::Recyclable,
    });
    constexpr int cases = 4 * 4 * 7;
    auto energy = ctx->createReadbackBuffer(cases * sizeof(glm::vec2),
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    auto set = furnace->allocateDescriptorSet(0);
    furnace->updateImageDescriptor(set, 0, sampled, *brdfLut.texture(), brdfLut.sampler());
    furnace->updateBufferDescriptor(set, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, *energy);
    submit([&](VkCommandBuffer cmd) {
      furnace->bind(cmd);
      furnace->bindDescriptorSets(cmd, std::span(&set, 1));
      ctx->vk().vkCmdDispatch(cmd, 1, 1, 7);
      VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      ctx->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                     VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr,
                                     0, nullptr);
    });
    energy->invalidate();
    const auto* energies = static_cast<const glm::vec2*>(energy->map());
    float worst = 0;
    for (int k = 0; k < cases; ++k) {
      expect(glm::vec4(energies[k], 0, 0), glm::vec4(1, 1, 0, 0), "White furnace", .03f);
      expect(glm::vec4(0, energies[k].y, 0, 0), glm::vec4(0, 1, 0, 0),
             "White furnace (ambient)", 1e-4f);
      worst = std::max(worst, std::abs(energies[k].x - 1));
    }
    furnace->freeDescriptorSet(set);
    std::cout << "PASS: BRDF lookup table and white furnace (largest direct deviation "
              << worst << ")\n";
  }
  // The receiver passes through the reference pixel with a light-space slope
  // in both UV axes. Its own depth texels should leave it fully lit.
  frame = referenceFrame;
  const auto receiverNormal = glm::normalize(glm::vec3(-.25f, .125f, 1.f));
  const glm::vec4 packedNormal = normalsTexel(normal, receiverNormal);
  const glm::vec4 packedSurface = materialTexel(.24f, .35f);
  auto slopedNormals = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &packedNormal, 16);
  auto slopedSurface = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &packedSurface, 16);
  lighting->updateImageDescriptor(lightSet, 0, sampled, *slopedNormals, nearest->vkSampler());
  lighting->updateImageDescriptor(lightSet, 1, sampled, *slopedSurface, nearest->vkSampler());
  // The blocking step is half a texel deep: shallower steps, about a tenth
  // of a texel, are within the bend cone (lighting.slang), which takes them
  // as the curved receiver's own surface.
  for (bool blocked : {false, true}) {
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x) {
        const float worldX = -.75f + x * .5f;
        const float worldY = .75f - y * .5f;
        shadowDepth[y * 4 + x] = .5f + .25f * (worldX - position.x) -
                                  .125f * (worldY - position.y) +
                                  (blocked && x < 2 ? .25f : 0.f);
      }
    }
    auto slopedShadow = image(VK_FORMAT_D32_SFLOAT, 4, 4, shadowDepth.data(), sizeof(shadowDepth), true);
    lighting->updateImageDescriptor(lightSet, 6, sampled, *slopedShadow, comparison->vkSampler(),
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    lighting->updateImageDescriptor(lightSet, 13, sampled, *slopedShadow, nearest->vkSampler(),
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    bindShadowPyramid(slopedShadow);
    light.shadow = glm::vec4(0);
    auto result = drawLighting();
    expect(static_cast<const glm::vec4*>(result->map())[pixel], cpuLight(blocked ? .75f : 1.f),
           "Sloped shadow receiver", halfTolerance(cpuLight(blocked ? .75f : 1.f)));
    // PCSS with the fixture's orthographic shadow depth (distance = 1 - depth):
    // the sloped receiver must not shadow itself, and the raised half-plane
    // must leave it partially lit.
    light.shadow = {.5f, 0, 1, whzengine::detail::FrameData::ShadowPCSSOrthographic};
    result = drawLighting();
    const auto soft = static_cast<const glm::vec4*>(result->map())[pixel];
    if (!blocked) {
      expect(soft, cpuLight(1.f), "PCSS sloped receiver", halfTolerance(cpuLight(1.f)));
    } else {
      const float lit = cpuLight(1.f).r, dark = cpuLight(0.f).r;
      if (!(soft.r < lit - .02f * (lit - dark) && soft.r > dark + .02f * (lit - dark))) {
        std::cerr << "PCSS penumbra " << soft.r << " outside (" << dark << ", " << lit << ")\n";
        throw std::runtime_error("PCSS did not produce a partial shadow");
      }
    }
    light.shadow = glm::vec4(0);
  }
  // PCSS on a large map, with an opaque plane `height` above the receiver
  // wherever worldX < edge. The receiver has the bound geometric normal, and
  // its depth rises by `slope` per unit of world X and Y. The blocker search
  // taps land many texels away, so a blocker with a small penumbra has no
  // texel within its reach.
  auto planeShadowVisibility = [&](float edge, float height, glm::vec2 slope) {
    constexpr int size = 1024;
    std::vector<float> planeDepth(size_t(size) * size);
    for (int y = 0; y < size; ++y) {
      for (int x = 0; x < size; ++x) {
        const float worldX = -1.f + (x + .5f) * 2.f / size;
        const float worldY = 1.f - (y + .5f) * 2.f / size;
        planeDepth[size_t(y) * size + x] = .5f + slope.x * (worldX - position.x) +
                                           slope.y * (worldY - position.y) +
                                           (worldX < edge ? height : 0.f);
      }
    }
    auto planeShadow = image(VK_FORMAT_D32_SFLOAT, size, size, planeDepth.data(),
                             planeDepth.size() * sizeof(float), true);
    lighting->updateImageDescriptor(lightSet, 6, sampled, *planeShadow, comparison->vkSampler(),
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    lighting->updateImageDescriptor(lightSet, 13, sampled, *planeShadow, nearest->vkSampler(),
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    bindShadowPyramid(planeShadow);
    light.shadow = {.5f, 0, 1, whzengine::detail::FrameData::ShadowPCSSOrthographic};
    auto result = drawLighting();
    light.shadow = glm::vec4(0);
    return static_cast<const glm::vec4*>(result->map())[pixel];
  };
  // Contact shadow: a plane 0.002 above covers the whole map and reaches only
  // minRadius (1.5 texels). The receiver must be fully shadowed, not lit.
  expect(planeShadowVisibility(2.f, .002f, {.25f, -.125f}), cpuLight(0.f), "PCSS contact shadow",
         halfTolerance(cpuLight(0.f)));
  // Outer penumbra: a plane 0.01 above ends 0.003 UV beside the receiver. Its
  // penumbra radius is 0.5 * 0.01 = 0.005 UV, so a disc light sees about 14%
  // of it covered (a circular segment at 0.6 of the radius). The receiver
  // must be partially shadowed, not lit because the taps missed the edge.
  {
    const float edge = 2.f * (position.x * .5f + .5f - .003f) - 1.f;
    // A receiver facing the light: its depth is the same across the map.
    const glm::vec4 facingNormal = normalsTexel(normal, faceNormal),
                    facingSurface = materialTexel(.24f, .35f);
    auto facingNormals = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &facingNormal, 16);
    auto facingSurfaces = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &facingSurface, 16);
    lighting->updateImageDescriptor(lightSet, 0, sampled, *facingNormals, nearest->vkSampler());
    lighting->updateImageDescriptor(lightSet, 1, sampled, *facingSurfaces, nearest->vkSampler());
    const auto soft = planeShadowVisibility(edge, .01f, glm::vec2(0));
    lighting->updateImageDescriptor(lightSet, 0, sampled, *slopedNormals, nearest->vkSampler());
    lighting->updateImageDescriptor(lightSet, 1, sampled, *slopedSurface, nearest->vkSampler());
    const float lit = cpuLight(1.f).r, dark = cpuLight(0.f).r;
    const float visibility = (soft.r - dark) / (lit - dark);
    if (!(visibility > .7f && visibility < .97f)) {
      std::cerr << "PCSS outer penumbra visibility " << visibility << ", expected about 0.86\n";
      throw std::runtime_error("PCSS penumbra strength is wrong");
    }
  }
  // Shadow acne: a light-facing receiver on a crease where the surface bends
  // 3 degrees toward the light, as between the triangles of a tessellated
  // curved surface. Its own neighbors within the filter must not shadow it.
  {
    const glm::vec4 facingNormal = normalsTexel(normal, faceNormal),
                    facingSurface = materialTexel(.24f, .35f);
    auto facingNormals = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &facingNormal, 16);
    auto facingSurfaces = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &facingSurface, 16);
    lighting->updateImageDescriptor(lightSet, 0, sampled, *facingNormals, nearest->vkSampler());
    lighting->updateImageDescriptor(lightSet, 1, sampled, *facingSurfaces, nearest->vkSampler());
    constexpr int size = 1024;
    std::vector<float> creaseDepth(size_t(size) * size);
    for (int y = 0; y < size; ++y)
      for (int x = 0; x < size; ++x) {
        const float worldX = -1.f + (x + .5f) * 2.f / size;
        creaseDepth[size_t(y) * size + x] =
            .5f + std::tan(glm::radians(3.f)) * std::max(worldX - position.x, 0.f);
      }
    auto crease = image(VK_FORMAT_D32_SFLOAT, size, size, creaseDepth.data(),
                        creaseDepth.size() * sizeof(float), true);
    lighting->updateImageDescriptor(lightSet, 6, sampled, *crease, comparison->vkSampler(),
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    lighting->updateImageDescriptor(lightSet, 13, sampled, *crease, nearest->vkSampler(),
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    bindShadowPyramid(crease);
    for (const float mode : {float(whzengine::detail::FrameData::ShadowPCF),
                             float(whzengine::detail::FrameData::ShadowPCSSOrthographic)}) {
      light.shadow = {.5f, 0, 1, mode};
      auto result = drawLighting();
      expect(static_cast<const glm::vec4*>(result->map())[pixel], cpuLight(1.f),
             mode == 0 ? "PCF crease acne" : "PCSS crease acne", halfTolerance(cpuLight(1.f)));
    }
    light.shadow = glm::vec4(0);
    lighting->updateImageDescriptor(lightSet, 0, sampled, *slopedNormals, nearest->vkSampler());
    lighting->updateImageDescriptor(lightSet, 1, sampled, *slopedSurface, nearest->vkSampler());
  }
  std::cout << "PASS: PCF and PCSS sloped receivers, PCSS contact shadow and outer penumbra, "
               "crease acne\n";
  // SSAO. An unobstructed plane and zero-position background must have
  // full visibility, the surface normal as bent normal and no indirect light.
  // Camera depth of world positions (w = 0: background, the clear depth 0).
  auto depthOf = [&](const std::vector<glm::vec4>& positions, uint32_t size,
                     const glm::mat4& projection, const glm::mat4& view) {
    std::vector<float> depths;
    for (const auto& p : positions) {
      const glm::dvec4 clip = glm::dmat4(projection) * glm::dmat4(view) * glm::dvec4(p);
      depths.push_back(p.w == 0 ? 0.f : float(clip.z / clip.w));
    }
    return image(VK_FORMAT_D32_SFLOAT, size, size, depths.data(), depths.size() * sizeof(float));
  };
  constexpr auto depthReadOnly = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
  const glm::mat4 flatView =
      glm::lookAtRH(glm::vec3(0, 0, 2), glm::vec3(0, 0, .5f), glm::vec3(0, 1, 0));
  const glm::mat4 flatProjection = whzengine::OrthographicProjection(-1, 1, -1, 1, .1, 10);
  useCamera(flatProjection, flatView);
  uniform->copyDataToBuffer(&frame, sizeof(frame));
  uniform->upload();
  // The G-buffer quad: the plane z = 0.5 through every pixel center.
  std::vector<glm::vec4> quadPositions;
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x)
      quadPositions.push_back({(x + .5f) / 2 - 1, 1 - (y + .5f) / 2, .5f, 1});
  auto quadDepth = depthOf(quadPositions, 4, flatProjection, flatView);
  auto emptyScanDepth = depthOf(std::vector<glm::vec4>(16), 4, flatProjection, flatView);
  glm::vec4 flatNormal = normalsTexel(faceNormal, faceNormal), background(0);
  auto normals = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &flatNormal, 16);
  auto dark = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &background, 16);
  auto scanTarget = [&](uint32_t size) {
    return ctx->createTexture(VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, 0,
                              VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                              {size, size, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  };
  whzengine::SSAOPass ssaoPass;
  ssaoPass.initPipeline(*ctx, shaders);
  auto scan = ssaoPass.pipeline();
  auto scanSet = scan->allocateDescriptorSet();
  scan->updateImageDescriptor(scanSet, 1, sampled, *normals, nearest->vkSampler());
  scan->updateBufferDescriptor(scanSet, 4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, *uniform);
  scan->updateImageDescriptor(scanSet, 5, sampled, *dark, nearest->vkSampler());
  struct SSAOConstants {
    glm::mat4 projection = whzengine::OrthographicProjection(-1, 1, -1, 1, .1, 10);
    glm::uvec2 resolution{4, 4};
    uint32_t frame = 0;
    float radius = .5f;
  };
  static_assert(sizeof(SSAOConstants) == whzengine::SSAOPass::constantsSize);
  // Dispatch, then read back {bent normal, visibility} and indirect light.
  auto runScan = [&](const SSAOConstants& constants) {
    const uint32_t size = constants.resolution.x;
    std::array targets{scanTarget(size), scanTarget(size)};
    scan->updateImageDescriptor(scanSet, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, *targets[0],
                                VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
    scan->updateImageDescriptor(scanSet, 6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, *targets[1],
                                VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);
    std::array<std::shared_ptr<whzcore::Buffer>, 2> readback;
    for (auto& buffer : readback)
      buffer = ctx->createReadbackBuffer(size * size * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    submit([&](VkCommandBuffer cmd) {
      for (auto& target : targets) transition(cmd, *target, VK_IMAGE_LAYOUT_GENERAL);
      scan->bind(cmd);
      scan->bindDescriptorSets(cmd, std::span(&scanSet, 1));
      scan->updatePushConstants(cmd, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(constants), &constants);
      ctx->vk().vkCmdDispatch(cmd, (size + 15) / 16, (size + 15) / 16, 1);
      for (int i = 0; i < 2; ++i) {
        transition(cmd, *targets[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {size, size, 1};
        ctx->vk().vkCmdCopyImageToBuffer(cmd, targets[i]->vkImage(),
                                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                         readback[i]->vkBuffer(), 1, &copy);
      }
    });
    std::array<std::vector<glm::vec4>, 2> values;
    for (int i = 0; i < 2; ++i) {
      readback[i]->invalidate();
      const auto* halves = static_cast<const glm::uint64*>(readback[i]->map());
      for (uint32_t p = 0; p < size * size; ++p) values[i].push_back(glm::unpackHalf4x16(halves[p]));
    }
    return values;
  };
  for (uint32_t scenario = 0; scenario < 6; ++scenario) {
    scan->updateImageDescriptor(scanSet, 0, sampled,
                                scenario < 3 ? *quadDepth : *emptyScanDepth,
                                nearest->vkSampler(), depthReadOnly);
    SSAOConstants constants;
    constants.frame = scenario;
    const auto [horizon, indirect] = runScan(constants);
    const glm::vec4 expected = scenario < 3 ? glm::vec4(0, 0, 1, 1) : glm::vec4(0, 0, 0, 1);
    expect(horizon[pixel], expected, "SSAO flat plane/background", 2e-3f);
    expect(indirect[pixel], glm::vec4(0), "SSAO flat plane/background indirect");
  }
  std::cout << "PASS: SSAO flat-plane and neutral background fixtures\n";
  // A raised half-plane must occlude the adjacent receiver, bend its normal
  // away and survive a common world translation/rotation of geometry and
  // camera. This exercises view transforms, normal transforms, projection
  // order/Y and the horizon angles instead of merely accepting a neutral image.
  std::vector<glm::vec4> baseline;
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
    const glm::vec3 transformedNormal(world * glm::vec4(planeNormal, 0));
    const glm::vec4 packedNormals = normalsTexel(transformedNormal, transformedNormal);
    auto normalsMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, &packedNormals, 16);
    SSAOConstants constants;
    constants.resolution = {32, 32};
    if (perspective)
      constants.projection = whzengine::PerspectiveProjection(glm::radians(60.0), 1, .1, 4000);
    const glm::mat4 view =
        glm::translate(glm::mat4(1), glm::vec3(0, 0, -2)) * glm::inverse(world);
    useCamera(constants.projection, view);
    uniform->copyDataToBuffer(&frame, sizeof(frame));
    uniform->upload();
    auto positionsDepth = depthOf(positions, 32, constants.projection, view);
    scan->updateImageDescriptor(scanSet, 0, sampled, *positionsDepth, nearest->vkSampler(),
                                depthReadOnly);
    scan->updateImageDescriptor(scanSet, 1, sampled, *normalsMap, nearest->vkSampler());
    const auto [horizon, indirect] = runScan(constants);
    auto at = [](const std::vector<glm::vec4>& values, int x, int y) {
      return values[y * 32 + x];
    };
    if (slopedPlane) {
      for (const auto& h : horizon)
        if (h.w < .999f) throw std::runtime_error("SSAO darkened an isolated sloped plane");
    } else if (scenario == 0) {
      baseline = horizon;
      int occluded = 0;
      for (int y = 16; y < 21; ++y)
        for (int x = 8; x < 24; ++x) occluded += at(horizon, x, y).w < .98f;
      if (occluded < 5 || at(horizon, 16, 30).w < .999f)
        throw std::runtime_error(
            "SSAO missed contact occlusion or darkened the distant plane");
      // The raised half lies toward +Y, so the receiver's bent normal leans to -Y.
      if (at(horizon, 16, 17).y > -.05f || at(horizon, 16, 30).y < -.01f)
        throw std::runtime_error("SSAO bent normal ignores the occluder");
      for (const auto& value : indirect)
        if (glm::length(value) > 0) throw std::runtime_error("Dark occluders produced indirect light");
      if (!perspective) {
        // The raised half emits (1, 0.5, 0.25) toward the receiver; its light
        // reaches the contact region only.
        std::vector<glm::vec4> emitted(32 * 32), facing(32 * 32);
        for (int i = 0; i < 32 * 32; ++i) {
          const bool raised = i / 32 < 16;
          emitted[i] = raised ? glm::vec4(1, .5f, .25f, 1) : glm::vec4(0);
          facing[i] = normalsTexel(raised ? glm::vec3(0, -1, 0) : faceNormal, faceNormal);
        }
        auto emittedMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 32, 32, emitted.data(),
                                emitted.size() * sizeof(glm::vec4));
        auto facingMap = image(VK_FORMAT_R32G32B32A32_SFLOAT, 32, 32, facing.data(),
                               facing.size() * sizeof(glm::vec4));
        scan->updateImageDescriptor(scanSet, 1, sampled, *facingMap, nearest->vkSampler());
        scan->updateImageDescriptor(scanSet, 5, sampled, *emittedMap, nearest->vkSampler());
        const auto [_, lit] = runScan(constants);
        const glm::vec4 contact = at(lit, 16, 17);
        if (contact.r < .01f || std::abs(contact.g / contact.r - .5f) > .01f ||
            std::abs(contact.b / contact.r - .25f) > .01f ||
            contact.r > 1 - at(horizon, 16, 17).w + 1e-3f)
          throw std::runtime_error("SSAO indirect light is missing or unbounded");
        if (glm::length(at(lit, 16, 30)) > 0 || glm::length(at(lit, 16, 5)) > 0)
          throw std::runtime_error("SSAO indirect light reached unoccluded pixels");
        scan->updateImageDescriptor(scanSet, 5, sampled, *dark, nearest->vkSampler());
      }
    } else {
      for (size_t i = 0; i < baseline.size(); ++i)
        if (std::abs(horizon[i].w - baseline[i].w) > .01f)
          throw std::runtime_error("SSAO changed under a common scene/camera transform");
    }
  }
  std::cout << "PASS: perspective/orthographic SSAO contact occlusion, bent normals, "
               "indirect light and scene/camera transform invariance\n";
  scan->freeDescriptorSet(scanSet);

  // Draws select their material; -1 is the untextured fallback.
  auto fallbackDraw = draw;
  fallbackDraw.materialIndex = -1;
  drawBuffer->copyDataToBuffer(&fallbackDraw, sizeof(fallbackDraw));
  drawBuffer->upload();
  drawGeometry();
  std::array<glm::vec4, 4> fallback{
      {{.5f, .5f, .5f, 1}, normalsTexel(faceNormal, faceNormal), {0, 0, 0, 0},
       materialTexel(1, 1)}};
  for (int i = 0; i < 4; ++i) {
    auto result = read(*outputs[i], 16 * 16);
    expect(static_cast<const glm::vec4*>(result->map())[pixel], fallback[i],
           "Reference material fallback");
  }

  // Depth reconstruction (frame.slang) returns where each pixel's jittered
  // ray meets the rasterized quad (z = 0.5, |x|, |y| <= 1), through a
  // perspective camera with a TAA jitter of a fraction of a pixel; background
  // pixels keep the clear depth.
  {
    const glm::mat4 projection = whzengine::PerspectiveProjection(glm::radians(50.0), 1, .2, 50);
    const glm::mat4 view = glm::lookAtRH(glm::vec3(.6f, .5f, 2.2f), glm::vec3(1, 1, .5f),
                                         glm::vec3(0, 1, 0));
    glm::mat4 jitter(1);
    jitter[3][0] = .3f * 2 / 4;   // 0.3 pixel in X on the 4x4 target
    jitter[3][1] = -.2f * 2 / 4;  // and -0.2 in Y
    const UniformTransforms jittered{glm::mat4(1), view, jitter * projection, view, jitter};
    viewTransforms->copyDataToBuffer(&jittered, sizeof(jittered));
    viewTransforms->upload();
    drawBuffer->copyDataToBuffer(&draw, sizeof(draw));
    drawBuffer->upload();
    drawGeometry();
    viewTransforms->copyDataToBuffer(&transforms, sizeof(transforms));
    viewTransforms->upload();

    frame = referenceFrame;
    useCamera(projection, view);
    frame.noise.y = jitter[3][0];
    frame.noise.z = jitter[3][1];
    uniform->copyDataToBuffer(&frame, sizeof(frame));
    uniform->upload();
    whzcore::ShaderCompiler compiler({shaders});
    const auto spirv = compiler.compile("reconstruct_test", R"(
#define FRAME_BINDING 1
#include "frame.slang"
[[vk::binding(0, 0)]] Sampler2D<float> cameraDepth;
[[vk::binding(2, 0)]] RWStructuredBuffer<float4> positions;
[shader("compute")]
[numthreads(4, 4, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  const float depth = cameraDepth.Load(int3(id.xy, 0));
  positions[id.y * 4 + id.x] = isBackgroundDepth(depth)
      ? float4(0.0)
      : float4(worldPositionFromDepth((float2(id.xy) + 0.5) / 4.0, depth), 1.0);
}
)", "main");
    constexpr auto computeStage = VK_SHADER_STAGE_COMPUTE_BIT;
    auto reconstruct = ctx->createComputePipeline({
        .sets = {{0,
                  {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, computeStage},
                   {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, computeStage},
                   {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, computeStage}}}},
        .computeShader = ctx->createShaderModule(spirv, computeStage, "main"),
        .descriptorSetMode = Pipeline::DescriptorSetMode::Recyclable,
    });
    auto reconstructed = ctx->createReadbackBuffer(16 * sizeof(glm::vec4),
                                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    auto set = reconstruct->allocateDescriptorSet(0);
    submit([&](VkCommandBuffer cmd) {
      transition(cmd, *depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    });
    reconstruct->updateImageDescriptor(set, 0, sampled, *depth, nearest->vkSampler(),
                                       VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    reconstruct->updateBufferDescriptor(set, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, *uniform);
    reconstruct->updateBufferDescriptor(set, 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                        *reconstructed);
    submit([&](VkCommandBuffer cmd) {
      reconstruct->bind(cmd);
      reconstruct->bindDescriptorSets(cmd, std::span(&set, 1));
      ctx->vk().vkCmdDispatch(cmd, 1, 1, 1);
      VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      ctx->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                     VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr,
                                     0, nullptr);
    });
    reconstructed->invalidate();
    const glm::dmat4 inverseJittered =
        glm::inverse(glm::dmat4(jitter * projection) * glm::dmat4(view));
    auto unproject = [&](glm::dvec2 ndc, double depth) {
      const glm::dvec4 p = inverseJittered * glm::dvec4(ndc, depth, 1);
      return glm::dvec3(p) / p.w;
    };
    const auto* actualPositions = static_cast<const glm::vec4*>(reconstructed->map());
    int covered = 0;
    for (int i = 0; i < 16; ++i) {
      const glm::dvec2 ndc((i % 4 + .5) / 2 - 1, 1 - (i / 4 + .5) / 2);
      const glm::dvec3 nearPoint = unproject(ndc, 1), farPoint = unproject(ndc, .5);
      const glm::dvec3 hit =
          nearPoint + (farPoint - nearPoint) * ((.5 - nearPoint.z) / (farPoint.z - nearPoint.z));
      const double edge = std::max(std::abs(hit.x), std::abs(hit.y));
      if (std::abs(edge - 1) < .02) continue;  // Too close to the quad's border to tell
      const glm::vec4 expectedPosition = edge < 1 ? glm::vec4(glm::vec3(hit), 1) : glm::vec4(0);
      covered += edge < 1;
      // Rasterization snaps vertices to 1/256 pixel, and a pixel of this 4x4
      // target spans about 0.4 units on the quad, so the rasterized surface
      // departs from the camera's exact plane by about 1e-3. A missing or
      // inverted jitter would be off by about 0.1.
      expect(actualPositions[i], expectedPosition, "Reconstructed position", 2e-3f);
    }
    if (covered < 4 || covered == 16)
      throw std::runtime_error("Reconstruction fixture must mix surface and background");
    reconstruct->freeDescriptorSet(set);
    std::cout << "PASS: jittered perspective depth reconstruction\n";
  }
  lighting->freeDescriptorSet(lightSet);
  for (auto set : geometrySets) geometry->freeDescriptorSet(set);
}
