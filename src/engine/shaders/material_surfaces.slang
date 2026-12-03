#ifndef MATERIAL_SURFACES_SLANG
#define MATERIAL_SURFACES_SLANG

// genwolfi's implementations of the MaterialX surface shader nodes
// (src/engine/material/mtlx/wolfi_defs.mtlx). Each maps its node's inputs onto
// WolfiSurface, the G-buffer's surface model (gbuffer_pack.slang, lit by
// bsdf.slang); lobes the model lacks are approximated or dropped.
//
// WolfiSurfaceNode (WolfiShaderGenerator.cpp) calls <function>(inputs), where
// inputs is a <function>_inputs struct whose fields are named and typed like
// the node definition's inputs: keep them in step with the node definitions.
// Included by material_prelude.slang.

WolfiSurface wolfiEmptySurface() {
  WolfiSurface s = defaultGBufferSurface(float3(0.0, 0.0, 1.0));
  s.baseColor = float3(0.0);
  s.specularWeight = 0.0;
  return s;
}

float wolfiAverage(float3 c) {
  return (c.r + c.g + c.b) / 3.0;
}

float3 wolfiNormalize(float3 n, float3 fallback) {
  const float length2 = dot(n, n);
  return length2 > 0.0 ? n * rsqrt(length2) : fallback;
}

// --- standard_surface (ND_standard_surface_surfaceshader[_100]) ---
struct wolfi_standard_surface_inputs {
  float base;
  float3 base_color;
  float diffuse_roughness;
  float metalness;
  float specular;
  float3 specular_color;
  float specular_roughness;
  float specular_IOR;
  float specular_anisotropy;
  float specular_rotation;
  float transmission;
  float3 transmission_color;
  float transmission_depth;
  float3 transmission_scatter;
  float transmission_scatter_anisotropy;
  float transmission_dispersion;
  float transmission_extra_roughness;
  float subsurface;
  float3 subsurface_color;
  float3 subsurface_radius;
  float subsurface_scale;
  float subsurface_anisotropy;
  float sheen;
  float3 sheen_color;
  float sheen_roughness;
  float coat;
  float3 coat_color;
  float coat_roughness;
  float coat_anisotropy;
  float coat_rotation;
  float coat_IOR;
  float3 coat_normal;
  float coat_affect_color;
  float coat_affect_roughness;
  float thin_film_thickness;
  float thin_film_IOR;
  float emission;
  float3 emission_color;
  float3 opacity;
  bool thin_walled;
  float3 normal;
  float3 tangent;
};

WolfiSurface wolfi_standard_surface(wolfi_standard_surface_inputs i) {
  const float3 n = wolfiNormalize(i.normal, float3(0.0, 0.0, 1.0));
  WolfiSurface s = defaultGBufferSurface(n);
  // Subsurface and transmission tint the base they replace.
  float3 base = i.base * i.base_color;
  base = lerp(base, i.subsurface_color, saturate(i.subsurface));
  base = lerp(base, i.transmission_color, saturate(i.transmission));
  // The coat tints everything below it.
  const float3 coatTint = lerp(float3(1.0), i.coat_color, saturate(i.coat));
  s.baseColor = base * coatTint;
  s.metallic = i.metalness;
  s.specularWeight = i.specular;
  s.specularColor = i.specular_color * coatTint;
  s.specularF0 = iorToF0(i.specular_IOR);
  s.roughness = i.specular_roughness;
  s.transmission = i.transmission;
  s.sheenColor = i.sheen * i.sheen_color;
  s.sheenRoughness = i.sheen_roughness;
  s.coatWeight = i.coat;
  s.coatRoughness = i.coat_roughness;
  s.coatF0 = iorToF0(i.coat_IOR);
  s.coatNormal = wolfiNormalize(i.coat_normal, n);
  s.emission = i.emission * i.emission_color;
  s.opacity = wolfiAverage(i.opacity);
  s.flags = i.thin_walled ? GBUFFER_FLAG_THIN_WALLED : 0u;
  return s;
}

// --- open_pbr_surface (ND_open_pbr_surface_surfaceshader) ---
struct wolfi_open_pbr_surface_inputs {
  float base_weight;
  float3 base_color;
  float base_diffuse_roughness;
  float base_metalness;
  float specular_weight;
  float3 specular_color;
  float specular_roughness;
  float specular_ior;
  float specular_roughness_anisotropy;
  float transmission_weight;
  float3 transmission_color;
  float transmission_depth;
  float3 transmission_scatter;
  float transmission_scatter_anisotropy;
  float transmission_dispersion_scale;
  float transmission_dispersion_abbe_number;
  float subsurface_weight;
  float3 subsurface_color;
  float subsurface_radius;
  float3 subsurface_radius_scale;
  float subsurface_scatter_anisotropy;
  float fuzz_weight;
  float3 fuzz_color;
  float fuzz_roughness;
  float coat_weight;
  float3 coat_color;
  float coat_roughness;
  float coat_roughness_anisotropy;
  float coat_ior;
  float coat_darkening;
  float thin_film_weight;
  float thin_film_thickness;
  float thin_film_ior;
  float emission_luminance;
  float3 emission_color;
  float geometry_opacity;
  bool geometry_thin_walled;
  float3 geometry_normal;
  float3 geometry_coat_normal;
  float3 geometry_tangent;
  float3 geometry_coat_tangent;
};

WolfiSurface wolfi_open_pbr_surface(wolfi_open_pbr_surface_inputs i) {
  const float3 n = wolfiNormalize(i.geometry_normal, float3(0.0, 0.0, 1.0));
  WolfiSurface s = defaultGBufferSurface(n);
  float3 base = i.base_weight * i.base_color;
  base = lerp(base, i.subsurface_color, saturate(i.subsurface_weight));
  base = lerp(base, i.transmission_color, saturate(i.transmission_weight));
  const float3 coatTint = lerp(float3(1.0), i.coat_color, saturate(i.coat_weight));
  s.baseColor = base * coatTint;
  s.metallic = i.base_metalness;
  s.specularWeight = i.specular_weight;
  s.specularColor = i.specular_color * coatTint;
  s.specularF0 = iorToF0(i.specular_ior);
  s.roughness = i.specular_roughness;
  s.transmission = i.transmission_weight;
  s.sheenColor = i.fuzz_weight * i.fuzz_color;
  s.sheenRoughness = i.fuzz_roughness;
  s.coatWeight = i.coat_weight;
  s.coatRoughness = i.coat_roughness;
  s.coatF0 = iorToF0(i.coat_ior);
  s.coatNormal = wolfiNormalize(i.geometry_coat_normal, n);
  s.emission = i.emission_luminance * i.emission_color;
  s.opacity = i.geometry_opacity;
  s.flags = i.geometry_thin_walled ? GBUFFER_FLAG_THIN_WALLED : 0u;
  return s;
}

// --- gltf_pbr (ND_gltf_pbr_surfaceshader) ---
struct wolfi_gltf_pbr_inputs {
  float3 base_color;
  float metallic;
  float roughness;
  float3 normal;
  float3 tangent;
  float occlusion;
  float transmission;
  float specular;
  float3 specular_color;
  float ior;
  float alpha;
  int alpha_mode;  // 0 opaque, 1 mask, 2 blend
  float alpha_cutoff;
  float iridescence;
  float iridescence_ior;
  float iridescence_thickness;
  float3 sheen_color;
  float sheen_roughness;
  float clearcoat;
  float clearcoat_roughness;
  float3 clearcoat_normal;
  float3 emissive;
  float emissive_strength;
  float thickness;
  float attenuation_distance;
  float3 attenuation_color;
  float anisotropy_strength;
  float anisotropy_rotation;
  float dispersion;
};

WolfiSurface wolfi_gltf_pbr(wolfi_gltf_pbr_inputs i) {
  const float3 n = wolfiNormalize(i.normal, float3(0.0, 0.0, 1.0));
  WolfiSurface s = defaultGBufferSurface(n);
  s.baseColor = i.base_color;
  s.metallic = i.metallic;
  s.roughness = i.roughness;
  s.specularWeight = i.specular;
  s.specularColor = i.specular_color;
  s.specularF0 = iorToF0(i.ior);
  s.transmission = i.transmission;
  s.sheenColor = i.sheen_color;
  s.sheenRoughness = i.sheen_roughness;
  s.coatWeight = i.clearcoat;
  s.coatRoughness = i.clearcoat_roughness;
  s.coatF0 = 0.04;  // KHR_materials_clearcoat: IOR 1.5
  s.coatNormal = wolfiNormalize(i.clearcoat_normal, n);
  s.emission = i.emissive * i.emissive_strength;
  s.opacity = i.alpha_mode == 0   ? 1.0
              : i.alpha_mode == 1 ? (i.alpha >= i.alpha_cutoff ? 1.0 : 0.0)
                                  : i.alpha;
  // glTF transmission without volume is thin-walled.
  if (i.thickness <= 0.0) s.flags = GBUFFER_FLAG_THIN_WALLED;
  return s;
}

// --- UsdPreviewSurface (ND_UsdPreviewSurface_surfaceshader) ---
struct wolfi_usd_preview_surface_inputs {
  float3 diffuseColor;
  float3 emissiveColor;
  int useSpecularWorkflow;
  float3 specularColor;
  float metallic;
  float roughness;
  float clearcoat;
  float clearcoatRoughness;
  float opacity;
  int opacityMode;  // 0 transparent, 1 presence
  float opacityThreshold;
  float ior;
  float3 normal;
  float displacement;
  float occlusion;
};

WolfiSurface wolfi_usd_preview_surface(wolfi_usd_preview_surface_inputs i) {
  // normal is in tangent space, (0, 0, 1) the geometry's normal: the node
  // definition's nodegraph decodes it with normalmap.
  const float3 n = wolfiNormalize(i.normal.x * wolfiGeometry.tangent +
                                      i.normal.y * wolfiGeometry.bitangent +
                                      i.normal.z * wolfiGeometry.normal,
                                  wolfiGeometry.normal);
  WolfiSurface s = defaultGBufferSurface(n);
  s.baseColor = i.diffuseColor;
  s.roughness = i.roughness;
  if (i.useSpecularWorkflow != 0) {
    // specularColor is the reflectance at normal incidence.
    s.metallic = 0.0;
    s.specularF0 = 1.0;
    s.specularColor = i.specularColor;
  } else {
    s.metallic = i.metallic;
    s.specularF0 = iorToF0(i.ior);
  }
  s.coatWeight = i.clearcoat;
  s.coatRoughness = i.clearcoatRoughness;
  s.coatF0 = 0.04;  // UsdPreviewSurface clearcoat: IOR 1.5
  s.emission = i.emissiveColor;
  // A positive threshold cuts out instead of blending (presence).
  s.opacity = i.opacityThreshold > 0.0 || i.opacityMode == 1
                  ? (i.opacity >= i.opacityThreshold ? 1.0 : 0.0)
                  : i.opacity;
  return s;
}

// --- surface_unlit (ND_surface_unlit) ---
struct wolfi_surface_unlit_inputs {
  float emission;
  float3 emission_color;
  float transmission;
  float3 transmission_color;
  float opacity;
};

// Emission only: nothing reflects, so lights and the ambient fill add nothing.
WolfiSurface wolfi_surface_unlit(wolfi_surface_unlit_inputs i) {
  WolfiSurface s = wolfiEmptySurface();
  s.emission = i.emission * i.emission_color;
  s.opacity = i.opacity;
  return s;
}

// --- mix (ND_mix_surfaceshader): fg * mix + bg * (1 - mix) ---
struct wolfi_mix_surface_inputs {
  WolfiSurface fg;
  WolfiSurface bg;
  float mix;
};

WolfiSurface wolfi_mix_surface(wolfi_mix_surface_inputs i) {
  const WolfiSurface a = i.bg, b = i.fg;
  const float t = saturate(i.mix);
  WolfiSurface s;
  s.baseColor = lerp(a.baseColor, b.baseColor, t);
  s.specularWeight = lerp(a.specularWeight, b.specularWeight, t);
  s.specularColor = lerp(a.specularColor, b.specularColor, t);
  s.specularF0 = lerp(a.specularF0, b.specularF0, t);
  s.metallic = lerp(a.metallic, b.metallic, t);
  s.roughness = lerp(a.roughness, b.roughness, t);
  s.shadingNormal = wolfiNormalize(lerp(a.shadingNormal, b.shadingNormal, t), b.shadingNormal);
  s.geometricNormal = b.geometricNormal;
  s.emission = lerp(a.emission, b.emission, t);
  s.coatWeight = lerp(a.coatWeight, b.coatWeight, t);
  s.coatRoughness = lerp(a.coatRoughness, b.coatRoughness, t);
  s.coatF0 = lerp(a.coatF0, b.coatF0, t);
  s.coatNormal = wolfiNormalize(lerp(a.coatNormal, b.coatNormal, t), b.coatNormal);
  s.sheenColor = lerp(a.sheenColor, b.sheenColor, t);
  s.sheenRoughness = lerp(a.sheenRoughness, b.sheenRoughness, t);
  s.transmission = lerp(a.transmission, b.transmission, t);
  s.opacity = lerp(a.opacity, b.opacity, t);
  s.flags = t >= 0.5 ? b.flags : a.flags;
  return s;
}

#endif  // MATERIAL_SURFACES_SLANG
