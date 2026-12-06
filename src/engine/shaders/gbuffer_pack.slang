#ifndef GBUFFER_PACK_SLANG
#define GBUFFER_PACK_SLANG

// G-buffer layout (DeferredShading.cpp). World positions are reconstructed
// from camera depth (frame.slang), so no target stores them.
//   RT0 RGBA16F       base color, specular weight
//   RT1 RGBA16F       shading normal, geometric normal (octahedral, xy each)
//   RT2 RGBA16F       emission, coat roughness
//   RT3 RGBA16F       metallic, roughness, dielectric F0, coat weight
//   RT4 RGBA32_UINT   x: specular color (unorm8 rgb) | model flags << 24
//                     y: sheen color (unorm8 rgb) | sheen roughness << 24
//                     z: coat normal (octahedral, two snorm16)
//                     w: transmission (unorm8) | opacity << 8 | coat F0 (unorm16) << 16
// (No 16-bit float or integer types: they need device features we do not enable.)
//   RT5 RG32F         velocity
//   RT6, RT7 R32I     primitive and instance IDs

// Model flags.
static const uint GBUFFER_FLAG_THIN_WALLED = 1u;

// What a material hands to the lighting passes. Normals are world space and
// unit length.
struct GBufferSurface {
  float3 baseColor;
  float specularWeight;
  float3 specularColor;
  float specularF0;  // Dielectric reflectance at normal incidence, from the IOR
  float metallic;
  float roughness;
  float3 shadingNormal;
  float3 geometricNormal;
  float3 emission;
  float coatWeight;
  float coatRoughness;
  float coatF0;
  float3 coatNormal;
  float3 sheenColor;
  float sheenRoughness;
  float transmission;
  float opacity;
  uint flags;
};

// A white dielectric (IOR 1.5) without coat, sheen or transmission: the
// lobes UsdPreviewSurface and glTF metal-rough materials use.
GBufferSurface defaultGBufferSurface(float3 normal) {
  GBufferSurface s;
  s.baseColor = float3(0.8);
  s.specularWeight = 1.0;
  s.specularColor = float3(1.0);
  s.specularF0 = 0.04;
  s.metallic = 0.0;
  s.roughness = 0.5;
  s.shadingNormal = normal;
  s.geometricNormal = normal;
  s.emission = float3(0.0);
  s.coatWeight = 0.0;
  s.coatRoughness = 0.0;
  s.coatF0 = 0.04;
  s.coatNormal = normal;
  s.sheenColor = float3(0.0);
  s.sheenRoughness = 0.3;
  s.transmission = 0.0;
  s.opacity = 1.0;
  s.flags = 0u;
  return s;
}

// Reflectance at normal incidence between media of IOR 1 and ior.
float iorToF0(float ior) {
  const float r = (ior - 1.0) / (ior + 1.0);
  return r * r;
}

float2 gbufferOctEncode(float3 v) {
  const float sum = abs(v.x) + abs(v.y) + abs(v.z);
  if (!(sum > 0.0)) return float2(0.0, 0.0);
  v /= sum;
  float2 p = v.xy;
  if (v.z < 0.0)
    p = (1.0 - abs(p.yx)) * float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
  return p;
}

float3 gbufferOctDecode(float2 e) {
  float3 v = float3(e, 1.0 - abs(e.x) - abs(e.y));
  const float t = max(-v.z, 0.0);
  v.x += v.x >= 0.0 ? -t : t;
  v.y += v.y >= 0.0 ? -t : t;
  return normalize(v);
}

uint packUnorm8(float3 rgb, float a) {
  const uint4 v = uint4(round(saturate(float4(rgb, a)) * 255.0));
  return v.x | (v.y << 8) | (v.z << 16) | (v.w << 24);
}

float4 unpackUnorm8(uint v) {
  return float4(v & 0xffu, (v >> 8) & 0xffu, (v >> 16) & 0xffu, v >> 24) / 255.0;
}

uint packSnorm16x2(float2 v) {
  const int2 bits = int2(round(clamp(v, -1.0, 1.0) * 32767.0));
  return (uint(bits.x) & 0xffffu) | (uint(bits.y) << 16);
}

float2 unpackSnorm16x2(uint v) {
  const int2 bits = int2(int(v << 16) >> 16, int(v) >> 16);
  return max(float2(bits) / 32767.0, -1.0);
}

struct GBufferTargets {
  float4 rt0, rt1, rt2, rt3;
  uint4 rt4;
};

GBufferTargets packGBuffer(GBufferSurface s) {
  GBufferTargets t;
  t.rt0 = float4(s.baseColor, s.specularWeight);
  t.rt1 = float4(gbufferOctEncode(s.shadingNormal), gbufferOctEncode(s.geometricNormal));
  t.rt2 = float4(s.emission, s.coatRoughness);
  t.rt3 = float4(s.metallic, s.roughness, s.specularF0, s.coatWeight);
  t.rt4.x = packUnorm8(s.specularColor, 0.0) | (s.flags << 24);
  t.rt4.y = packUnorm8(s.sheenColor, s.sheenRoughness);
  t.rt4.z = packSnorm16x2(gbufferOctEncode(s.coatNormal));
  t.rt4.w = uint(round(saturate(s.transmission) * 255.0)) |
            (uint(round(saturate(s.opacity) * 255.0)) << 8) |
            (uint(round(saturate(s.coatF0) * 65535.0)) << 16);
  return t;
}

GBufferSurface unpackGBuffer(float4 rt0, float4 rt1, float4 rt2, float4 rt3, uint4 rt4) {
  GBufferSurface s;
  s.baseColor = rt0.rgb;
  s.specularWeight = rt0.a;
  s.shadingNormal = gbufferOctDecode(rt1.xy);
  s.geometricNormal = gbufferOctDecode(rt1.zw);
  s.emission = rt2.rgb;
  s.coatRoughness = rt2.a;
  s.metallic = rt3.r;
  s.roughness = rt3.g;
  s.specularF0 = rt3.b;
  s.coatWeight = rt3.a;
  s.specularColor = unpackUnorm8(rt4.x).rgb;
  s.flags = rt4.x >> 24;
  const float4 sheen = unpackUnorm8(rt4.y);
  s.sheenColor = sheen.rgb;
  s.sheenRoughness = sheen.a;
  s.coatNormal = gbufferOctDecode(unpackSnorm16x2(rt4.z));
  s.transmission = float(rt4.w & 0xffu) / 255.0;
  s.opacity = float((rt4.w >> 8) & 0xffu) / 255.0;
  s.coatF0 = float(rt4.w >> 16) / 65535.0;
  return s;
}

#endif  // GBUFFER_PACK_SLANG
