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

// --- Closures: BSDF, EDF and VDF nodes, gathered by surface ---
//
// A closure graph (layer, mix, add and multiply over BSDF and EDF nodes,
// ending in ND_surface) collapses onto WolfiSurface's lobes. WolfiClosure
// sums each kind of lobe it holds, every field multiplied by the lobe's
// weight, so mix, add and multiply are exact on it; ND_surface divides the
// weights out again. Lobes the G-buffer lacks map to the nearest one:
// subsurface and translucency to diffuse, a dielectric over another
// reflection to the coat. Volumes (VDF) and the fresnel shape of a lobe's
// edges (color82, color90, thin film) are dropped.
struct WolfiClosure {
  float diffuseWeight;
  float3 diffuseColor;
  float specularWeight;  // Dielectric reflection
  float3 specularTint;
  float specularF0;
  float specularRoughness;
  float transmissionWeight;  // Dielectric transmission
  float3 transmissionTint;
  float metalWeight;
  float3 metalF0;
  float metalRoughness;
  float coatWeight;
  float coatF0;
  float coatRoughness;
  float3 coatNormal;
  float sheenWeight;
  float3 sheenColor;
  float sheenRoughness;
  float3 normal;  // The lobes' normals, weighted
  float3 emission;
};

WolfiClosure wolfiEmptyClosure() {
  WolfiClosure c;
  c.diffuseWeight = 0.0;
  c.diffuseColor = float3(0.0);
  c.specularWeight = 0.0;
  c.specularTint = float3(0.0);
  c.specularF0 = 0.0;
  c.specularRoughness = 0.0;
  c.transmissionWeight = 0.0;
  c.transmissionTint = float3(0.0);
  c.metalWeight = 0.0;
  c.metalF0 = float3(0.0);
  c.metalRoughness = 0.0;
  c.coatWeight = 0.0;
  c.coatF0 = 0.0;
  c.coatRoughness = 0.0;
  c.coatNormal = float3(0.0);
  c.sheenWeight = 0.0;
  c.sheenColor = float3(0.0);
  c.sheenRoughness = 0.0;
  c.normal = float3(0.0);
  c.emission = float3(0.0);
  return c;
}

// a * ka + b * kb, field by field.
WolfiClosure wolfiCombineClosures(WolfiClosure a, float ka, WolfiClosure b, float kb) {
  WolfiClosure c;
  c.diffuseWeight = a.diffuseWeight * ka + b.diffuseWeight * kb;
  c.diffuseColor = a.diffuseColor * ka + b.diffuseColor * kb;
  c.specularWeight = a.specularWeight * ka + b.specularWeight * kb;
  c.specularTint = a.specularTint * ka + b.specularTint * kb;
  c.specularF0 = a.specularF0 * ka + b.specularF0 * kb;
  c.specularRoughness = a.specularRoughness * ka + b.specularRoughness * kb;
  c.transmissionWeight = a.transmissionWeight * ka + b.transmissionWeight * kb;
  c.transmissionTint = a.transmissionTint * ka + b.transmissionTint * kb;
  c.metalWeight = a.metalWeight * ka + b.metalWeight * kb;
  c.metalF0 = a.metalF0 * ka + b.metalF0 * kb;
  c.metalRoughness = a.metalRoughness * ka + b.metalRoughness * kb;
  c.coatWeight = a.coatWeight * ka + b.coatWeight * kb;
  c.coatF0 = a.coatF0 * ka + b.coatF0 * kb;
  c.coatRoughness = a.coatRoughness * ka + b.coatRoughness * kb;
  c.coatNormal = a.coatNormal * ka + b.coatNormal * kb;
  c.sheenWeight = a.sheenWeight * ka + b.sheenWeight * kb;
  c.sheenColor = a.sheenColor * ka + b.sheenColor * kb;
  c.sheenRoughness = a.sheenRoughness * ka + b.sheenRoughness * kb;
  c.normal = a.normal * ka + b.normal * kb;
  c.emission = a.emission * ka + b.emission * kb;
  return c;
}

// MaterialX BSDF roughness is GGX alpha per direction (roughness_anisotropy
// squares the artist's value); the G-buffer's is the artist's value.
float wolfiClosureRoughness(float2 alpha) {
  return sqrt(saturate(0.5 * (alpha.x + alpha.y)));
}

// A diffuse lobe: oren_nayar, burley, translucent, subsurface.
WolfiClosure wolfiDiffuseClosure(float weight, float3 color, float3 normal) {
  WolfiClosure c = wolfiEmptyClosure();
  c.diffuseWeight = weight;
  c.diffuseColor = weight * color;
  c.normal = weight * wolfiNormalize(normal, wolfiGeometry.normal);
  return c;
}

// Reflection (scatter mode R, 0, or RT, 2) and transmission (T, 1, or RT)
// of a dielectric lobe with reflectance f0 at normal incidence.
WolfiClosure wolfiDielectricClosure(float weight, float3 tint, float f0, float2 alpha,
                                    float3 normal, int scatterMode) {
  WolfiClosure c = wolfiEmptyClosure();
  const float r = scatterMode != 1 ? weight : 0.0;
  const float t = scatterMode != 0 ? weight : 0.0;
  c.specularWeight = r;
  c.specularTint = r * tint;
  c.specularF0 = r * f0;
  c.specularRoughness = r * wolfiClosureRoughness(alpha);
  c.transmissionWeight = t;
  c.transmissionTint = t * tint;
  c.normal = weight * wolfiNormalize(normal, wolfiGeometry.normal);
  return c;
}

struct wolfi_oren_nayar_diffuse_bsdf_inputs {
  float weight;
  float3 color;
  float roughness;
  float3 normal;
  bool energy_compensation;
};
WolfiClosure wolfi_oren_nayar_diffuse_bsdf(wolfi_oren_nayar_diffuse_bsdf_inputs i) {
  return wolfiDiffuseClosure(i.weight, i.color, i.normal);
}

struct wolfi_burley_diffuse_bsdf_inputs {
  float weight;
  float3 color;
  float roughness;
  float3 normal;
};
WolfiClosure wolfi_burley_diffuse_bsdf(wolfi_burley_diffuse_bsdf_inputs i) {
  return wolfiDiffuseClosure(i.weight, i.color, i.normal);
}

struct wolfi_translucent_bsdf_inputs {
  float weight;
  float3 color;
  float3 normal;
};
WolfiClosure wolfi_translucent_bsdf(wolfi_translucent_bsdf_inputs i) {
  return wolfiDiffuseClosure(i.weight, i.color, i.normal);
}

struct wolfi_subsurface_bsdf_inputs {
  float weight;
  float3 color;
  float3 radius;
  float anisotropy;
  float3 normal;
};
WolfiClosure wolfi_subsurface_bsdf(wolfi_subsurface_bsdf_inputs i) {
  return wolfiDiffuseClosure(i.weight, i.color, i.normal);
}

struct wolfi_dielectric_bsdf_inputs {
  float weight;
  float3 tint;
  float ior;
  float2 roughness;
  bool retroreflective;
  float thinfilm_thickness;
  float thinfilm_ior;
  float3 normal;
  float3 tangent;
  int distribution;
  int scatter_mode;
};
WolfiClosure wolfi_dielectric_bsdf(wolfi_dielectric_bsdf_inputs i) {
  return wolfiDielectricClosure(i.weight, i.tint, iorToF0(i.ior), i.roughness, i.normal,
                                i.scatter_mode);
}

struct wolfi_generalized_schlick_bsdf_inputs {
  float weight;
  float3 color0;
  float3 color82;
  float3 color90;
  float exponent;
  float2 roughness;
  bool retroreflective;
  float thinfilm_thickness;
  float thinfilm_ior;
  float3 normal;
  float3 tangent;
  int distribution;
  int scatter_mode;
};
// color0 is the reflectance at normal incidence.
WolfiClosure wolfi_generalized_schlick_bsdf(wolfi_generalized_schlick_bsdf_inputs i) {
  return wolfiDielectricClosure(i.weight, i.color0, 1.0, i.roughness, i.normal, i.scatter_mode);
}

struct wolfi_conductor_bsdf_inputs {
  float weight;
  float3 ior;
  float3 extinction;
  float2 roughness;
  bool retroreflective;
  float thinfilm_thickness;
  float thinfilm_ior;
  float3 normal;
  float3 tangent;
  int distribution;
};
// The reflectance at normal incidence of the complex IOR n + ik.
WolfiClosure wolfi_conductor_bsdf(wolfi_conductor_bsdf_inputs i) {
  const float3 n = i.ior, k2 = i.extinction * i.extinction;
  const float3 f0 = ((n - 1.0) * (n - 1.0) + k2) / max((n + 1.0) * (n + 1.0) + k2, float3(1e-4));
  WolfiClosure c = wolfiEmptyClosure();
  c.metalWeight = i.weight;
  c.metalF0 = i.weight * saturate(f0);
  c.metalRoughness = i.weight * wolfiClosureRoughness(i.roughness);
  c.normal = i.weight * wolfiNormalize(i.normal, wolfiGeometry.normal);
  return c;
}

struct wolfi_sheen_bsdf_inputs {
  float weight;
  float3 color;
  float roughness;
  float3 normal;
  int mode;
};
WolfiClosure wolfi_sheen_bsdf(wolfi_sheen_bsdf_inputs i) {
  WolfiClosure c = wolfiEmptyClosure();
  c.sheenWeight = i.weight;
  c.sheenColor = i.weight * i.color;
  c.sheenRoughness = i.weight * i.roughness;
  return c;
}

struct wolfi_chiang_hair_bsdf_inputs {
  float3 tint_R;
  float3 tint_TT;
  float3 tint_TRT;
  float ior;
  float2 roughness_R;
  float2 roughness_TT;
  float2 roughness_TRT;
  float cuticle_angle;
  float3 absorption_coefficient;
  float3 normal;
  float3 curve_direction;
};
// The fiber's color (light through the absorbing interior) as diffuse, its
// surface reflection as a dielectric lobe.
WolfiClosure wolfi_chiang_hair_bsdf(wolfi_chiang_hair_bsdf_inputs i) {
  const float3 interior = i.tint_TRT * exp(-2.0 * i.absorption_coefficient);
  const WolfiClosure diffuse = wolfiDiffuseClosure(1.0, interior, i.normal);
  const WolfiClosure surface =
      wolfiDielectricClosure(1.0, i.tint_R, iorToF0(i.ior), i.roughness_R, i.normal, 0);
  return wolfiCombineClosures(diffuse, 1.0, surface, 1.0);
}

struct wolfi_uniform_edf_inputs {
  float3 color;
};
WolfiClosure wolfi_uniform_edf(wolfi_uniform_edf_inputs i) {
  WolfiClosure c = wolfiEmptyClosure();
  c.emission = i.color;
  return c;
}

struct wolfi_conical_edf_inputs {
  float3 color;
  float3 normal;
  float inner_angle;
  float outer_angle;
};
WolfiClosure wolfi_conical_edf(wolfi_conical_edf_inputs i) {
  WolfiClosure c = wolfiEmptyClosure();
  c.emission = i.color;
  return c;
}

struct wolfi_generalized_schlick_edf_inputs {
  float3 color0;
  float3 color90;
  float exponent;
  WolfiClosure base;
};
WolfiClosure wolfi_generalized_schlick_edf(wolfi_generalized_schlick_edf_inputs i) {
  WolfiClosure c = i.base;
  c.emission *= i.color0;
  return c;
}

struct wolfi_absorption_vdf_inputs {
  float3 absorption;
};
WolfiClosure wolfi_absorption_vdf(wolfi_absorption_vdf_inputs i) {
  return wolfiEmptyClosure();
}

struct wolfi_anisotropic_vdf_inputs {
  float3 absorption;
  float3 scattering;
  float anisotropy;
};
WolfiClosure wolfi_anisotropic_vdf(wolfi_anisotropic_vdf_inputs i) {
  return wolfiEmptyClosure();
}

// --- layer (ND_layer_bsdf, ND_layer_vdf): top over base ---
struct wolfi_layer_closure_inputs {
  WolfiClosure top;
  WolfiClosure base;
};
// The top's opaque lobes (diffuse, metal) hide as much of the base as they
// weigh; the rest of it shows through. A dielectric reflection over a base
// that reflects already becomes the coat.
WolfiClosure wolfi_layer_closure(wolfi_layer_closure_inputs i) {
  WolfiClosure top = i.top;
  const float cover = saturate(top.diffuseWeight + top.metalWeight);
  WolfiClosure c = wolfiCombineClosures(i.base, 1.0 - cover, wolfiEmptyClosure(), 0.0);
  if (top.specularWeight > 0.0 && c.specularWeight + c.metalWeight > 0.0) {
    c.coatWeight += top.specularWeight;
    c.coatF0 += top.specularF0;
    c.coatRoughness += top.specularRoughness;
    c.coatNormal += top.normal;
    top.specularWeight = 0.0;
    top.specularTint = float3(0.0);
    top.specularF0 = 0.0;
    top.specularRoughness = 0.0;
    top.normal *= cover;  // What remains of the top shades with the base
  }
  return wolfiCombineClosures(c, 1.0, top, 1.0);
}

// --- mix, add, multiply (BSDF, EDF, VDF) ---
struct wolfi_mix_closure_inputs {
  WolfiClosure fg;
  WolfiClosure bg;
  float mix;
};
WolfiClosure wolfi_mix_closure(wolfi_mix_closure_inputs i) {
  const float t = saturate(i.mix);
  return wolfiCombineClosures(i.fg, t, i.bg, 1.0 - t);
}

struct wolfi_add_closure_inputs {
  WolfiClosure in1;
  WolfiClosure in2;
};
WolfiClosure wolfi_add_closure(wolfi_add_closure_inputs i) {
  return wolfiCombineClosures(i.in1, 1.0, i.in2, 1.0);
}

struct wolfi_multiply_closure_float_inputs {
  WolfiClosure in1;
  float in2;
};
WolfiClosure wolfi_multiply_closure_float(wolfi_multiply_closure_float_inputs i) {
  return wolfiCombineClosures(i.in1, i.in2, wolfiEmptyClosure(), 0.0);
}

struct wolfi_multiply_closure_color_inputs {
  WolfiClosure in1;
  float3 in2;
};
// Tints the lobes' colors; their weights stay.
WolfiClosure wolfi_multiply_closure_color(wolfi_multiply_closure_color_inputs i) {
  WolfiClosure c = i.in1;
  c.diffuseColor *= i.in2;
  c.specularTint *= i.in2;
  c.transmissionTint *= i.in2;
  c.metalF0 *= i.in2;
  c.sheenColor *= i.in2;
  c.emission *= i.in2;
  return c;
}

// --- surface (ND_surface): a closure graph's surface shader ---
struct wolfi_surface_inputs {
  WolfiClosure bsdf;
  WolfiClosure edf;
  float opacity;
  bool thin_walled;
};

WolfiSurface wolfi_surface(wolfi_surface_inputs i) {
  const WolfiClosure c = i.bsdf;
  const float e = 1e-5;
  const float3 n = wolfiNormalize(c.normal, wolfiGeometry.normal);
  WolfiSurface s = defaultGBufferSurface(n);
  // Reflection: the G-buffer scales dielectric and metal reflectance by
  // specularWeight, so it carries the larger of the two.
  const float metallic = saturate(c.metalWeight);
  const float reflect = saturate(max(c.specularWeight, metallic));
  s.metallic = metallic;
  s.specularWeight = reflect;
  s.specularF0 = c.specularWeight > e ? c.specularF0 / c.specularWeight : 0.04;
  s.specularColor = reflect > e ? c.specularTint / reflect : float3(1.0);
  const float glossy = c.specularWeight + c.metalWeight;
  s.roughness = glossy > e ? (c.specularRoughness + c.metalRoughness) / glossy : 0.5;
  // Below the reflection: diffuse and transmission share the base color.
  const float under = c.diffuseWeight + c.transmissionWeight;
  const float3 base = c.diffuseColor + c.transmissionTint;
  s.transmission = under > e ? c.transmissionWeight / under : 0.0;
  const float3 metal =
      metallic > e ? c.metalF0 / (c.metalWeight * max(reflect, e)) : float3(0.0);
  // One base color serves both: lerp(base / (1 - metallic), metal,
  // metallic), which is this without the division. base already carries the
  // non-metal lobes' weights.
  s.baseColor = base + metallic * saturate(metal);
  s.coatWeight = saturate(c.coatWeight);
  s.coatF0 = c.coatWeight > e ? c.coatF0 / c.coatWeight : 0.04;
  s.coatRoughness = c.coatWeight > e ? c.coatRoughness / c.coatWeight : 0.0;
  s.coatNormal = wolfiNormalize(c.coatNormal, n);
  s.sheenColor = c.sheenColor;
  s.sheenRoughness = c.sheenWeight > e ? c.sheenRoughness / c.sheenWeight : 0.3;
  s.emission = i.edf.emission;
  s.opacity = i.opacity;
  s.flags = i.thin_walled ? GBUFFER_FLAG_THIN_WALLED : 0u;
  return s;
}

#endif  // MATERIAL_SURFACES_SLANG
