// Directional albedo lookup table for bsdf.slang, computed once at startup.
// Texel (i, j) holds NdotV = (i + 0.5) / size and perceptual roughness
// (j + 0.5) / size, so a bilinear lookup at uv = (NdotV, roughness) matches.
//   r, g: A, B of the split-sum DFG term (GGX, height-correlated Smith,
//         Schlick Fresnel): E_spec = F0 * A + F90 * B
//   b:    Charlie/Neubelt sheen albedo, at most 1: Neubelt's visibility
//         reflects more than arrives at grazing views of smooth sheen.
#include "bsdf.slang"

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> lut;

static const uint sampleCount = 4096;

float2 hammersley(uint i) {
  return float2((float(i) + 0.5) / float(sampleCount),
                float(reversebits(i)) * 2.3283064e-10);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  uint width, height;
  lut.GetDimensions(width, height);
  if (any(id.xy >= uint2(width, height))) return;
  const float NdotV = (float(id.x) + 0.5) / float(width);
  const float roughness = (float(id.y) + 0.5) / float(height);
  const float3 V = float3(sqrt(1.0 - NdotV * NdotV), 0.0, NdotV);

  // GGX importance sampling of the half vector (alpha = roughness^2).
  const float alpha = roughness * roughness;
  float A = 0.0, B = 0.0;
  for (uint i = 0; i < sampleCount; ++i) {
    const float2 u = hammersley(i);
    const float phi = 2.0 * bsdfPi * u.x;
    const float cosTheta = sqrt((1.0 - u.y) / (1.0 + (alpha * alpha - 1.0) * u.y));
    const float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
    const float3 H = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
    const float3 L = 2.0 * dot(V, H) * H - V;
    const float NdotL = saturate(L.z);
    const float NdotH = saturate(H.z);
    const float VdotH = saturate(dot(V, H));
    if (NdotL <= 0.0) continue;
    // pdf(L) = D NdotH / (4 VdotH): the weight is V * 4 NdotL VdotH / NdotH.
    const float weight = V_SmithGGXCorrelated(NdotV, NdotL, alpha) * 4.0 * NdotL * VdotH /
                         max(NdotH, 1e-7);
    const float Fc = pow(1.0 - VdotH, 5.0);
    A += (1.0 - Fc) * weight;
    B += Fc * weight;
  }

  // Sheen: uniform hemisphere sampling (pdf 1 / 2pi).
  const float sheenRoughness = max(roughness, bsdfMinSheenRoughness);
  float E = 0.0;
  for (uint i = 0; i < sampleCount; ++i) {
    const float2 u = hammersley(i);
    const float phi = 2.0 * bsdfPi * u.x;
    const float cosTheta = u.y;
    const float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
    const float3 L = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
    const float3 H = normalize(V + L);
    E += D_Charlie(saturate(H.z), sheenRoughness) * V_Neubelt(NdotV, cosTheta) * cosTheta;
  }
  E *= 2.0 * bsdfPi / float(sampleCount);

  lut[id.xy] = float4(A / float(sampleCount), B / float(sampleCount), min(E, 1.0), 1.0);
}
