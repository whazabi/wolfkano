#ifndef BSDF_SLANG
#define BSDF_SLANG

// The surface model shared by direct and image-based lighting: a GGX coat
// over Charlie sheen over a metal/dielectric base (GGX specular, Lambert
// diffuse, thin-walled transmission). Layers combine by albedo scaling: each
// layer passes on what its directional albedo at the view direction leaves.
// Specular lobes use height-correlated Smith visibility and multiple-scattering
// energy compensation (Fdez-Agüera 2019, "A Multiple-Scattering Microfacet
// Model for Real-Time Image-based Lighting"; as in Filament).
//
// Directional albedos come from the BRDF lookup table (brdf_lut.slang),
// indexed by (NdotV, perceptual roughness):
//   r, g: A, B with E_spec = F0 * A + F90 * B (split-sum DFG terms)
//   b:    Charlie sheen albedo E_sheen

#include "gbuffer_pack.slang"

static const float bsdfPi = 3.14159265359;
// Lower bound of perceptual roughness for GGX (alpha = roughness^2).
static const float bsdfMinRoughness = 0.04;
// Charlie degenerates as its alpha approaches zero.
static const float bsdfMinSheenRoughness = 0.07;

float D_GGX(float NdotH, float alpha) {
  const float a2 = alpha * alpha;
  const float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
  return a2 / (bsdfPi * d * d);
}

// G / (4 NdotL NdotV), height-correlated (Heitz 2014).
float V_SmithGGXCorrelated(float NdotV, float NdotL, float alpha) {
  const float a2 = alpha * alpha;
  const float lambdaV = NdotL * sqrt(NdotV * NdotV * (1.0 - a2) + a2);
  const float lambdaL = NdotV * sqrt(NdotL * NdotL * (1.0 - a2) + a2);
  return 0.5 / max(lambdaV + lambdaL, 1e-7);
}

float3 F_Schlick(float3 f0, float f90, float VdotH) {
  return f0 + (f90 - f0) * pow(1.0 - VdotH, 5.0);
}

// Estevez and Kulla 2017, "Production Friendly Microfacet Sheen BRDF".
float D_Charlie(float NdotH, float sheenRoughness) {
  const float invAlpha = 1.0 / (sheenRoughness * sheenRoughness);
  const float sin2h = max(1.0 - NdotH * NdotH, 0.0078125);
  return (2.0 + invAlpha) * pow(sin2h, invAlpha * 0.5) / (2.0 * bsdfPi);
}

// Neubelt and Pettineo 2013, "Crafting a Next-Gen Material Pipeline for The Order: 1886".
float V_Neubelt(float NdotV, float NdotL) {
  return 1.0 / (4.0 * max(NdotL + NdotV - NdotL * NdotV, 1e-7));
}

float maxComponent(float3 v) {
  return max(v.x, max(v.y, v.z));
}

// Directional albedo of a GGX lobe with Schlick Fresnel, including the
// multiple-scattering compensation (white lobes reflect all energy).
float3 specularAlbedo(float3 f0, float f90, float2 ab) {
  const float3 single = f0 * ab.x + f90 * ab.y;
  return single * (1.0 + f0 * (1.0 / max(ab.x + ab.y, 1e-4) - 1.0));
}

// Per-pixel terms that depend on the view only, shared by every light.
struct BsdfSetup {
  float3 V;
  float3 N;
  float NdotV;
  float alpha;
  float3 f0;
  float f90;
  float3 energyCompensation;
  float3 diffuseAlbedo;      // Lambert, after specular, metal and transmission
  float3 transmissionAlbedo;  // Thin-walled transmission straight through
  // 1 / (A + B): scales the transmission lobe so it passes transmissionAlbedo
  // of uniform light from behind (the lobe's own Fresnel is 1).
  float transmissionCompensation;
  float3 specularAlbedo;      // Base specular, compensated
  float3 sheenColor;
  float sheenRoughness;
  float3 sheenAlbedo;
  float sheenScaling;  // What the sheen passes to the base
  float coatWeight;
  float coatF0;
  float coatAlpha;
  float3 coatN;
  float coatNdotV;
  float coatEnergyCompensation;
  float coatAlbedo;
  float coatScaling;  // What the coat passes to the layers below
};

// lutBase, lutSheen and lutCoat are the lookup table at (NdotV, roughness),
// (NdotV, sheen roughness) and (coat NdotV, coat roughness).
BsdfSetup setupBsdf(GBufferSurface s, float3 V, float3 lutBase, float3 lutSheen,
                    float3 lutCoat) {
  BsdfSetup b;
  b.V = V;
  b.N = s.shadingNormal;
  b.NdotV = max(dot(b.N, V), 1e-4);
  const float roughness = max(s.roughness, bsdfMinRoughness);
  b.alpha = roughness * roughness;

  const float3 dielectricF0 = s.specularWeight * s.specularF0 * s.specularColor;
  const float3 metalF0 = s.specularWeight * s.baseColor;
  b.f0 = lerp(dielectricF0, metalF0, s.metallic);
  b.f90 = s.specularWeight;
  const float2 ab = lutBase.rg;
  b.energyCompensation = 1.0 + b.f0 * (1.0 / max(ab.x + ab.y, 1e-4) - 1.0);
  b.specularAlbedo = specularAlbedo(b.f0, b.f90, ab);
  const float3 dielectricAlbedo = specularAlbedo(dielectricF0, b.f90, ab);
  const float3 underDielectric =
      (1.0 - s.metallic) * s.baseColor * (1.0 - dielectricAlbedo);
  b.diffuseAlbedo = underDielectric * (1.0 - s.transmission);
  b.transmissionAlbedo = underDielectric * s.transmission;
  b.transmissionCompensation = 1.0 / max(ab.x + ab.y, 1e-4);

  b.sheenColor = s.sheenColor;
  b.sheenRoughness = max(s.sheenRoughness, bsdfMinSheenRoughness);
  b.sheenAlbedo = s.sheenColor * lutSheen.b;
  b.sheenScaling = 1.0 - maxComponent(s.sheenColor) * lutSheen.b;

  b.coatWeight = s.coatWeight;
  b.coatF0 = s.coatF0;
  const float coatRoughness = max(s.coatRoughness, bsdfMinRoughness);
  b.coatAlpha = coatRoughness * coatRoughness;
  b.coatN = s.coatNormal;
  b.coatNdotV = max(dot(b.coatN, V), 1e-4);
  b.coatEnergyCompensation =
      1.0 + s.coatF0 * (1.0 / max(lutCoat.r + lutCoat.g, 1e-4) - 1.0);
  b.coatAlbedo = s.coatWeight * specularAlbedo(float3(s.coatF0), 1.0, lutCoat.rg).x;
  b.coatScaling = 1.0 - b.coatAlbedo;
  return b;
}

// The lookup table at uv = (NdotV, perceptual roughness), clamped like
// setupBsdf clamps them; lut samples linearly and clamps to the edge.
float3 bsdfLookup(Sampler2D lut, float NdotV, float roughness) {
  return lut.SampleLevel(float2(NdotV, roughness), 0.0).rgb;
}

BsdfSetup setupBsdf(GBufferSurface s, float3 V, Sampler2D lut) {
  const float NdotV = max(dot(s.shadingNormal, V), 1e-4);
  const float coatNdotV = max(dot(s.coatNormal, V), 1e-4);
  return setupBsdf(s, V, bsdfLookup(lut, NdotV, max(s.roughness, bsdfMinRoughness)),
                   bsdfLookup(lut, NdotV, max(s.sheenRoughness, bsdfMinSheenRoughness)),
                   bsdfLookup(lut, coatNdotV, max(s.coatRoughness, bsdfMinRoughness)));
}

// Reflected and transmitted radiance per unit incident radiance from
// direction L, including the cosine. Light from behind the surface passes
// through thin-walled transmission: a GGX lobe of the base roughness around
// the view ray's continuation, evaluated with L mirrored to the front
// (as glTF's thin-walled KHR_materials_transmission), under the sheen and coat.
float3 evaluateBsdf(BsdfSetup b, float3 L) {
  const float3 H = normalize(b.V + L);
  const float VdotH = saturate(dot(b.V, H));
  float3 result = float3(0.0);
  const float NdotL = saturate(dot(b.N, L));
  const float backNdotL = -dot(b.N, L);
  if (backNdotL > 0.0 && any(b.transmissionAlbedo > 0.0)) {
    const float3 mirrored = L + 2.0 * backNdotL * b.N;
    const float NdotH = saturate(dot(b.N, normalize(b.V + mirrored)));
    const float lobe = D_GGX(NdotH, b.alpha) * V_SmithGGXCorrelated(b.NdotV, backNdotL, b.alpha) *
                       b.transmissionCompensation;
    result = b.transmissionAlbedo * (lobe * backNdotL * b.sheenScaling);
  }
  if (NdotL > 0.0) {
    const float NdotH = saturate(dot(b.N, H));
    const float3 specular = D_GGX(NdotH, b.alpha) *
                            V_SmithGGXCorrelated(b.NdotV, NdotL, b.alpha) *
                            F_Schlick(b.f0, b.f90, VdotH) * b.energyCompensation;
    const float3 base = specular + b.diffuseAlbedo / bsdfPi;
    const float3 sheen = b.sheenColor * D_Charlie(NdotH, b.sheenRoughness) *
                         V_Neubelt(b.NdotV, NdotL);
    result += (base * b.sheenScaling + sheen) * NdotL;
  }
  result *= b.coatScaling;
  if (b.coatWeight > 0.0) {
    const float coatNdotL = saturate(dot(b.coatN, L));
    if (coatNdotL > 0.0) {
      const float coatNdotH = saturate(dot(b.coatN, H));
      const float coat = D_GGX(coatNdotH, b.coatAlpha) *
                         V_SmithGGXCorrelated(b.coatNdotV, coatNdotL, b.coatAlpha) *
                         F_Schlick(float3(b.coatF0), 1.0, VdotH).x *
                         b.coatEnergyCompensation;
      result += b.coatWeight * coat * coatNdotL;
    }
  }
  return result;
}

// Image-based lighting from the layers' directional albedos. The caller
// supplies prefiltered radiance along the base and coat reflections, the
// radiance seen through the surface, and diffuse (cosine-convolved, / pi)
// radiance with its occlusion already applied.
float3 evaluateAmbient(BsdfSetup b, float3 specularRadiance, float3 coatRadiance,
                       float3 transmittedRadiance, float3 diffuseRadiance,
                       float specularOcclusion) {
  const float3 base = b.specularAlbedo * specularRadiance * specularOcclusion +
                      b.diffuseAlbedo * diffuseRadiance +
                      b.transmissionAlbedo * transmittedRadiance;
  // Sheen is broad: lit like diffuse.
  const float3 sheen = b.sheenAlbedo * diffuseRadiance;
  return (base * b.sheenScaling + sheen) * b.coatScaling +
         b.coatAlbedo * coatRadiance * specularOcclusion;
}

#endif  // BSDF_SLANG
