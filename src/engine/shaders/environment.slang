// Dome world probe: the residual latlong image (suns removed) becomes a
// mipmapped cube, then a cube prefiltered for GGX roughness per mip.
#include "dome.slang"

struct EnvironmentConstants {
  uint size;         // Output face width
  float roughness;   // Prefilter roughness
  float sourceSize;  // Environment cube face width at mip 0
  uint pad;
};
[[vk::push_constant]] ConstantBuffer<EnvironmentConstants> constants;

[[vk::binding(0, 0)]] Sampler2D source;
[[vk::binding(1, 0)]] SamplerCube environment;
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture2DArray<float4> outputCube;

static const uint supersample = 4;

[shader("compute")]
[numthreads(8, 8, 1)]
void equirectToCube(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= constants.size)) return;
  // Average several source taps so high-resolution images do not alias.
  float3 sum = float3(0.0);
  for (uint y = 0; y < supersample; ++y)
    for (uint x = 0; x < supersample; ++x) {
      float2 uv = (float2(id.xy) + (float2(x, y) + 0.5) / supersample) / constants.size;
      sum += source.SampleLevel(latLongUv(cubeDirection(id.z, uv)), 0.0).rgb;
    }
  outputCube[id] = float4(sum / (supersample * supersample), 1.0);
}

float2 hammersley(uint i, uint count) {
  return float2(float(i) / float(count), float(reversebits(i)) * 2.3283064365386963e-10);
}

// GGX half vector around N. alpha is the squared perceptual roughness.
float3 importanceSampleGGX(float2 xi, float3 N, float alpha) {
  float phi = 2.0 * domePi * xi.x;
  float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (alpha * alpha - 1.0) * xi.y));
  float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
  float3 h = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
  float3 up = abs(N.z) < 0.999 ? float3(0, 0, 1) : float3(1, 0, 0);
  float3 tangent = normalize(cross(up, N));
  float3 bitangent = cross(N, tangent);
  return normalize(tangent * h.x + bitangent * h.y + N * h.z);
}

static const uint prefilterSamples = 256;

[shader("compute")]
[numthreads(8, 8, 1)]
void prefilterGGX(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= constants.size)) return;
  float3 N = normalize(cubeDirection(id.z, (float2(id.xy) + 0.5) / constants.size));
  float baseLod = max(log2(constants.sourceSize / constants.size), 0.0);
  if (constants.roughness <= 0.0) {
    outputCube[id] = float4(environment.SampleLevel(N, baseLod).rgb, 1.0);
    return;
  }
  float alpha = constants.roughness * constants.roughness;
  float a2 = alpha * alpha;
  // Solid angle of one source texel at mip 0.
  float texelSolidAngle = 4.0 * domePi / (6.0 * constants.sourceSize * constants.sourceSize);
  float3 sum = float3(0.0);
  float weight = 0.0;
  for (uint i = 0; i < prefilterSamples; ++i) {
    float3 H = importanceSampleGGX(hammersley(i, prefilterSamples), N, alpha);
    float3 L = 2.0 * dot(N, H) * H - N;
    float NdotL = dot(N, L);
    if (NdotL <= 0.0) continue;
    // With N = V the sample density is D / 4. Filtered lookups keep bright
    // texels from aliasing into fireflies.
    float NdotH = saturate(dot(N, H));
    float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
    float pdf = a2 / (domePi * denom * denom) * 0.25 + 1e-4;
    float sampleSolidAngle = 1.0 / (prefilterSamples * pdf);
    float lod = max(0.5 * log2(sampleSolidAngle / texelSolidAngle) + 1.0, baseLod);
    sum += environment.SampleLevel(L, lod).rgb * NdotL;
    weight += NdotL;
  }
  outputCube[id] = float4(sum / max(weight, 1e-4), 1.0);
}
