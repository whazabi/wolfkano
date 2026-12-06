// The G-buffer fragment entry points of a material module. Include it after
// the material's code (material_prelude.slang lists the three functions it
// defines). gbuffer.slang supplies the vertex stage; its outputs match
// FragmentInput by location.
#include "material_prelude.slang"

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
  float3 modelPos : POSITION1;  // World space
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

// The camera position: the inverse of the rigid view transform.
float3 wolfiCameraPosition() {
  const float3x3 rotation = (float3x3)MVP.view;
  const float3 translation = float3(MVP.view[0][3], MVP.view[1][3], MVP.view[2][3]);
  return -mul(transpose(rotation), translation);
}

WolfiVertexData wolfiVertexData(FragmentInput input, float3 n) {
  WolfiVertexData v;
  v.position = input.modelPos;
  v.normal = n;
  v.tangent = wolfiNormalize(input.tangent.xyz, float3(1.0, 0.0, 0.0));
  v.bitangent = wolfiNormalize(cross(n, v.tangent) * input.tangent.w, float3(0.0, 1.0, 0.0));
  // The batch vertex has one texture coordinate set and no color yet.
  v.texcoord0 = float2(input.texCoord.x, 1.0 - input.texCoord.y);
  v.texcoord1 = v.texcoord0;
  v.color0 = float4(1.0);
  v.viewPosition = wolfiCameraPosition();
  v.fragCoord = input.fragCoord;
  return v;
}

// Partial opacity is a screen-space dither that TAA resolves (in shadow maps,
// PCF filtering): fragments with opacity at or below the noise are dropped.
bool wolfiDitherDiscards(float opacity, float2 fragCoord) {
  if (opacity >= 1.0) return false;
  const float noise = frac(52.9829189 * frac(dot(fragCoord, float2(0.06711056, 0.00583715))));
  return opacity <= noise;
}

FragmentOutput shadeGBuffer(FragmentInput input) {
  // Differentiate the interpolant while all fragment invocations agree on
  // control flow. The plane is independent of normal maps and smooth shading.
  float3 faceNormal = cross(ddx(input.modelPos), ddy(input.modelPos));
  float3 n = normalize(input.normal);
  float normalLength = length(faceNormal);
  float3 geometricNormal = normalLength > 0.0 ? faceNormal / normalLength : n;
  if (dot(geometricNormal, n) < 0.0) geometricNormal = -geometricNormal;

  // PlanSurfaceBatches gives every draw a material record; -1 keeps the
  // material's own defaults.
  if (input.materialId != -1) wolfiLoadParams(LoadMaterialHeader(input.materialId));
  wolfiGeometry = wolfiVertexData(input, n);
  wolfiSetVertexData(wolfiGeometry);
  GBufferSurface s = wolfiEvaluate();
  s.shadingNormal = wolfiNormalize(s.shadingNormal, n);
  s.coatNormal = wolfiNormalize(s.coatNormal, s.shadingNormal);
  s.geometricNormal = geometricNormal;

  if (wolfiDitherDiscards(s.opacity, input.fragCoord.xy)) discard;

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

// Shadow maps of masked materials (shadowPass.slang's vertexMasked): only the
// opacity matters, and only records flagged MATERIAL_FLAG_SHADOW_MASKED
// evaluate it; the others in the bin stay opaque.
[shader("fragment")]
void fragmentShadow(FragmentInput input) {
  if (input.materialId == -1) return;
  const MaterialHeader header = LoadMaterialHeader(input.materialId);
  if ((header.flags & MATERIAL_FLAG_SHADOW_MASKED) == 0u) return;
  wolfiLoadParams(header);
  const float3 n = wolfiNormalize(input.normal, float3(0.0, 0.0, 1.0));
  wolfiGeometry = wolfiVertexData(input, n);
  wolfiSetVertexData(wolfiGeometry);
  const GBufferSurface s = wolfiEvaluate();
  if (wolfiDitherDiscards(s.opacity, input.fragCoord.xy)) discard;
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
// outputs, and the selection mark pass reads them to stencil selected pixels.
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
