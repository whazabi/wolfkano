#include "common.slang"
#include "gbuffer_pack.slang"

struct VSOutput {
  [[vk::location(0)]]
  float2 outTexCoord;
  [[vk::location(1)]]
  nointerpolation uint outflatMeshId;
  [[vk::location(2)]]
  nointerpolation int outflatMaterialId;
  [[vk::location(3)]]
  float3 outNormal;
  [[vk::location(4)]]
  float4 outTangent;
  [[vk::location(5)]]
  float3 outModelSpacePos;
  [[vk::location(6)]]
  float4 outClipSpacePos;
  [[vk::location(7)]]
  float4 outPrevClipSpacePos;

  float4 sv_position : SV_Position;
};

// Each bin of a batch is its own indirect draw, whose draw index restarts at
// zero; first is the bin's first command slot.
struct GBufferDraw {
  uint first;
};
[[vk::push_constant]] ConstantBuffer<GBufferDraw> gbufferDraw;

[shader("vertex")]
VSOutput vertexMain(uint vertexId: SV_VertexID, uint instanceId: SV_InstanceID,
                    uint drawId: SV_DrawIndex, uint baseVertex: SV_StartVertexLocation) {
  // Load indirect draw data to get mesh information
  IndirectDrawDataAndMeshData meshData = LoadIndirectData(gbufferDraw.first + drawId);

  Vertex vertex = LoadVertexFromBuffer(vertexId + baseVertex);
  DrawTransform xf = LoadDrawTransform(meshData.meshId);

  float3 pos = mul(xf.model, float4(vertex.position, 1.0)).xyz;
  float3 normal = mul((float3x3)xf.normal, vertex.normal);
  float3 tangent = mul((float3x3)xf.model, vertex.tangent.xyz);
  float2 uv = vertex.uv;

  // Matrix multiplication - match GLSL order: MVP.projection * MVP.view * MVP.model * pos
  float4 clipPos = mul(MVP.projection, mul(MVP.view, mul(MVP.model, float4(pos, 1.0))));
  float4 prevClipPos = mul(MVP.projection, mul(MVP.prevView, mul(MVP.model, float4(pos, 1.0))));

  VSOutput output;
  output.sv_position = clipPos;

  output.outTexCoord = uv;
  output.outflatMeshId = meshData.meshId;
  output.outflatMaterialId = meshData.materialIndex;
  output.outNormal = normal;
  output.outTangent = float4(tangent, vertex.tangent.w * xf.handedness.x);
  output.outModelSpacePos = pos;
  output.outClipSpacePos = clipPos;
  output.outPrevClipSpacePos = prevClipPos;

  return output;
}

// Fragment Shader
struct FragmentInput {
  [[vk::location(0)]]
  float2 texCoord : TEXCOORD0;
  [[vk::location(1)]]
  nointerpolation uint meshId : MESH_ID;
  [[vk::location(2)]]
  nointerpolation int materialId : MATERIAL_ID;
  [[vk::location(3)]]
  float3 normal : NORMAL;
  [[vk::location(4)]]
  float4 tangent : TANGENT;
  [[vk::location(5)]]
  float3 modelPos : POSITION1;
  [[vk::location(6)]]
  float4 clipPos : POSITION2;
  [[vk::location(7)]]
  float4 prevClipPos : POSITION3;
  float4 fragCoord : SV_Position;
};

struct FragmentOutput {
  [[vk::location(0)]]
  float4 rt0 : SV_Target0;
  [[vk::location(1)]]
  float4 rt1 : SV_Target1;
  [[vk::location(2)]]
  float4 rt2 : SV_Target2;
  [[vk::location(3)]]
  float4 rt3 : SV_Target3;
  [[vk::location(4)]]
  uint4 rt4 : SV_Target4;
  [[vk::location(5)]]
  float2 velocity : SV_Target5;
};

// The default material: UsdPreviewSurface/glTF metal-rough constants from the
// record header with optional base color, metallic-roughness, normal and
// emissive textures (DefaultMaterialParams).
GBufferSurface evaluateDefaultMaterial(FragmentInput input, float3 n,
                                       float3 geometricNormal) {
  int basecolorIndex = -1;
  int normalIndex = -1;
  int metallicRoughnessIndex = -1;
  int emissiveIndex = -1;

  // Sampler-table indices per texture (SamplerTable.h).
  uint4 samplers = uint4(samplerIndex(SAMPLER_ADDRESS_REPEAT, SAMPLER_ADDRESS_REPEAT,
                                      SAMPLER_FILTER_LINEAR));

  // PlanSurfaceBatches gives every draw a material record, so this fallback
  // only applies to callers that pass materialId -1 directly (the shader
  // reference fixture pins these values).
  float metallicFactor = 1.0;
  float roughnessFactor = 1.0;
  float4 baseColorFactor = float4(0.5, 0.5, 0.5, 1.0);
  float3 emissiveFactor = float3(0.0);

  if (input.materialId != -1) {
    MaterialHeader header = LoadMaterialHeader(input.materialId);
    DefaultMaterialParams params = LoadDefaultMaterialParams(header.paramOffset);

    basecolorIndex = params.textures.x;
    metallicRoughnessIndex = params.textures.y;
    normalIndex = params.textures.z;
    emissiveIndex = params.textures.w;
    samplers = params.samplers;
    metallicFactor = header.emission.a;
    roughnessFactor = header.roughness;
    baseColorFactor = header.baseColor;
    emissiveFactor = header.emission.rgb;
  }

  GBufferSurface s = defaultGBufferSurface(n);
  s.geometricNormal = geometricNormal;
  s.opacity = baseColorFactor.a;

  if (basecolorIndex != -1) {
    Texture2D tex = BindlessImage2D[NonUniformResourceIndex(basecolorIndex)];
    SamplerState textureSampler = BindlessSampler[NonUniformResourceIndex(samplers.x)];
    s.baseColor = tex.Sample(textureSampler, input.texCoord).rgb * baseColorFactor.rgb;
  } else {
    s.baseColor = baseColorFactor.rgb;
  }

  if (normalIndex != -1) {
    float3 t = normalize(input.tangent.xyz);
    float3 b = normalize(cross(n, t) * input.tangent.w);
    Texture2D tex = BindlessImage2D[NonUniformResourceIndex(normalIndex)];
    SamplerState textureSampler = BindlessSampler[NonUniformResourceIndex(samplers.z)];
    float3 normalTan = tex.Sample(textureSampler, input.texCoord).xyz;
    normalTan.y = 1.0f - normalTan.y;
    normalTan.xy = normalTan.xy * 2.0f - float2(1.0f);
    normalTan.z = sqrt(max(0.0f, 1.0f - dot(normalTan.xy, normalTan.xy)));
    s.shadingNormal = normalize(t * normalTan.x + b * normalTan.y + n * normalTan.z);
    s.coatNormal = s.shadingNormal;
  }

  // Metallic in blue, roughness in green (glTF).
  s.metallic = metallicFactor;
  s.roughness = roughnessFactor;
  if (metallicRoughnessIndex != -1) {
    Texture2D tex = BindlessImage2D[NonUniformResourceIndex(metallicRoughnessIndex)];
    SamplerState textureSampler = BindlessSampler[NonUniformResourceIndex(samplers.y)];
    float4 mrSample = tex.Sample(textureSampler, input.texCoord);
    s.metallic *= mrSample.b;
    s.roughness *= mrSample.g;
  }

  if (emissiveIndex != -1) {
    Texture2D tex = BindlessImage2D[NonUniformResourceIndex(emissiveIndex)];
    SamplerState textureSampler = BindlessSampler[NonUniformResourceIndex(samplers.w)];
    s.emission = tex.Sample(textureSampler, input.texCoord).rgb;
  } else {
    s.emission = emissiveFactor;
  }
  return s;
}

FragmentOutput shadeGBuffer(FragmentInput input) {
  // Differentiate the interpolant while all fragment invocations agree on
  // control flow. The plane is independent of normal maps and smooth shading.
  float3 faceNormal = cross(ddx(input.modelPos), ddy(input.modelPos));
  float3 n = normalize(input.normal);
  float normalLength = length(faceNormal);
  float3 geometricNormal = normalLength > 0.0 ? faceNormal / normalLength : n;
  if (dot(geometricNormal, n) < 0.0) geometricNormal = -geometricNormal;

  GBufferSurface s = evaluateDefaultMaterial(input, n, geometricNormal);

  // Partial opacity: a screen-space dither that TAA resolves.
  if (s.opacity < 1.0) {
    const float noise =
        frac(52.9829189 * frac(dot(input.fragCoord.xy, float2(0.06711056, 0.00583715))));
    if (s.opacity <= noise) discard;
  }

  const GBufferTargets packed = packGBuffer(s);
  FragmentOutput output;
  output.rt0 = packed.rt0;
  output.rt1 = packed.rt1;
  output.rt2 = packed.rt2;
  output.rt3 = packed.rt3;
  output.rt4 = packed.rt4;

  // Velocity
  {
    float2 a = (input.clipPos.xy / input.clipPos.w);
    a = (a + 1.0f) / 2.0f;
    a.y = 1.0 - a.y;

    float2 b = (input.prevClipPos.xy / input.prevClipPos.w);
    b = (b + 1.0f) / 2.0f;
    b.y = 1.0 - b.y;
    output.velocity = (a - b);
  }

  return output;
}

[shader("fragment")]
FragmentOutput fragmentMain(FragmentInput input) {
  return shadeGBuffer(input);
}

[[vk::binding(1, 3)]] StructuredBuffer<int2> pickingIds;

struct PickingOutput {
  float4 rt0 : SV_Target0;
  float4 rt1 : SV_Target1;
  float4 rt2 : SV_Target2;
  float4 rt3 : SV_Target3;
  uint4 rt4 : SV_Target4;
  float2 velocity : SV_Target5;
  int primId : SV_Target6;
  int instanceId : SV_Target7;
};

// The deferred geometry pass writes the six standard G-buffer values plus the
// visible primitive and instance IDs. Hydra exposes the ID images as render
// outputs, and the selection pass reads them to highlight selected pixels.
[shader("fragment")]
PickingOutput fragmentWithPicking(FragmentInput input) {
  FragmentOutput surface = shadeGBuffer(input);
  // The mesh ID stays with the draw record when culling compacts the draw list.
  int2 ids = pickingIds[input.meshId];
  PickingOutput output;
  output.rt0 = surface.rt0;
  output.rt1 = surface.rt1;
  output.rt2 = surface.rt2;
  output.rt3 = surface.rt3;
  output.rt4 = surface.rt4;
  output.velocity = surface.velocity;
  output.primId = ids.x;
  output.instanceId = ids.y;
  return output;
}
