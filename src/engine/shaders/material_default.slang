// The default material: UsdPreviewSurface/glTF metal-rough constants from the
// record header with optional base color, metallic-roughness, normal and
// emissive textures (DefaultMaterialParams). It serves materials without a
// generated shader, and draws the header constants of every generated
// material until its shader is compiled (MATERIAL_FLAG_GENERATED_PARAMS).
#include "material_prelude.slang"

// Used when a draw passes materialId -1. PlanSurfaceBatches gives every draw
// a record, so only direct callers see these (the shader reference fixture
// pins them).
static int4 defaultTextures = int4(-1);
// Sampler-table indices per texture (SamplerTable.h).
static uint4 defaultSamplers = uint4(
    samplerIndex(SAMPLER_ADDRESS_REPEAT, SAMPLER_ADDRESS_REPEAT, SAMPLER_FILTER_LINEAR));
static float defaultMetallic = 1.0;
static float defaultRoughness = 1.0;
static float4 defaultBaseColor = float4(0.5, 0.5, 0.5, 1.0);
static float3 defaultEmission = float3(0.0);
static WolfiVertexData defaultVertex;

void wolfiLoadParams(MaterialHeader header) {
  // A generated material's block has its own layout: draw the header only
  // while its shader compiles.
  if ((header.flags & MATERIAL_FLAG_GENERATED_PARAMS) != 0) {
    defaultTextures = int4(-1);
  } else {
    const DefaultMaterialParams params = LoadDefaultMaterialParams(header.paramOffset);
    defaultTextures = params.textures;
    defaultSamplers = params.samplers;
  }
  defaultMetallic = header.emission.a;
  defaultRoughness = header.roughness;
  defaultBaseColor = header.baseColor;
  defaultEmission = header.emission.rgb;
}

void wolfiSetVertexData(WolfiVertexData v) {
  defaultVertex = v;
}

float4 defaultSample(int texture, uint textureSampler, float2 uv) {
  return BindlessImage2D[NonUniformResourceIndex(texture)].Sample(
      BindlessSampler[NonUniformResourceIndex(textureSampler)], uv);
}

WolfiSurface wolfiEvaluate() {
  const WolfiVertexData v = defaultVertex;
  // The engine's texture coordinates: origin at the top left.
  const float2 uv = float2(v.texcoord0.x, 1.0 - v.texcoord0.y);
  WolfiSurface s = defaultGBufferSurface(v.normal);
  s.opacity = defaultBaseColor.a;

  s.baseColor = defaultBaseColor.rgb;
  if (defaultTextures.x != -1)
    s.baseColor *= defaultSample(defaultTextures.x, defaultSamplers.x, uv).rgb;

  if (defaultTextures.z != -1) {
    float3 normalTan = defaultSample(defaultTextures.z, defaultSamplers.z, uv).xyz;
    normalTan.y = 1.0f - normalTan.y;
    normalTan.xy = normalTan.xy * 2.0f - float2(1.0f);
    normalTan.z = sqrt(max(0.0f, 1.0f - dot(normalTan.xy, normalTan.xy)));
    s.shadingNormal =
        normalize(v.tangent * normalTan.x + v.bitangent * normalTan.y + v.normal * normalTan.z);
    s.coatNormal = s.shadingNormal;
  }

  // Metallic in blue, roughness in green (glTF).
  s.metallic = defaultMetallic;
  s.roughness = defaultRoughness;
  if (defaultTextures.y != -1) {
    const float4 mrSample = defaultSample(defaultTextures.y, defaultSamplers.y, uv);
    s.metallic *= mrSample.b;
    s.roughness *= mrSample.g;
  }

  s.emission = defaultTextures.w != -1
                   ? defaultSample(defaultTextures.w, defaultSamplers.w, uv).rgb
                   : defaultEmission;
  return s;
}
