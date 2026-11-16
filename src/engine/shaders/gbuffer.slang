// Algorithms from the unmodified mesh example; fixed vertex/resource ABI.
#include "common.slang"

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

[shader("vertex")]
VSOutput vertexMain(VertexInput vertex) {
  float4 pos = worldPosition(vertex.position);
  float4 clipPos = mul(frame.projection, mul(frame.view, pos));
  float4 prevClipPos = mul(frame.projection, mul(frame.prevView, pos));
  VSOutput output;
  output.sv_position = clipPos;
  output.outTexCoord = vertex.uv;
  output.outflatMeshId = uint(draw.objectId);
  output.outflatMaterialId = surface.data[2].z != 0 ? 0 : -1;
  output.outNormal = worldNormal(vertex.normal);
  float3 t = surface.data[51].xyz*vertex.tangent.x +
             surface.data[52].xyz*vertex.tangent.y + surface.data[53].xyz*vertex.tangent.z;
  float det = dot(cross(surface.data[51].xyz,surface.data[52].xyz),surface.data[53].xyz);
  output.outTangent = float4(t, vertex.tangent.w * (det < 0 ? -1 : 1));
  output.outModelSpacePos = pos.xyz;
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
};

struct FragmentOutput {
  [[vk::location(0)]]
  float4 baseColor : SV_Target0;
  [[vk::location(1)]]
  float4 worldNormal : SV_Target1;
  [[vk::location(2)]]
  float4 emissive : SV_Target2;
  [[vk::location(3)]]
  float4 specular : SV_Target3;
  [[vk::location(4)]]
  float4 position : SV_Target4;
  [[vk::location(5)]]
  float2 velocity : SV_Target5;
  [[vk::location(6)]] int primId : SV_Target6;
  [[vk::location(7)]] int instanceId : SV_Target7;
};

[shader("fragment")]
FragmentOutput fragmentMain(FragmentInput input) {
  int basecolorIndex = -1;
  int normalIndex = -1;
  int metallicRoughnessIndex = -1;
  int emissiveIndex = -1;



  float metallicFactor = 1.0;
  float roughnessFactor = 1.0;

  if (input.materialId != -1) {
    basecolorIndex = surface.data[15].y != 0 ? 0 : -1;
    normalIndex = surface.data[18].y != 0 ? 0 : -1;
    metallicRoughnessIndex = surface.data[2].w != 0 ? 0 : -1;
    emissiveIndex = surface.data[19].y != 0 ? 0 : -1;
    metallicFactor = surface.data[2].x;
    roughnessFactor = surface.data[1].w;
  }

  FragmentOutput output;

  // Base Color
  if (basecolorIndex != -1) {
    output.baseColor = baseMap.Sample(input.texCoord);
  } else {
    output.baseColor = float4(0.5, 0.5, 0.5, 1.0);
  }

  // Normal Mapping
  float3 n = normalize(input.normal);
  float3 t = normalize(input.tangent.xyz);
  float3 b = normalize(cross(n, t) * input.tangent.w);

  if (normalIndex != -1) {
    float4 normalTexSampled = normalMap.Sample(input.texCoord);

    float3 normalTan = normalTexSampled.xyz;
    normalTan.y = 1.0f - normalTan.y;
    normalTan.xy = normalTan.xy * 2.0f - float2(1.0f);
    normalTan.z = sqrt(max(0.0f, 1.0f - dot(normalTan.xy, normalTan.xy)));

    // Transform Tangent Space -> World Space (Manual matrix multiply)
    output.worldNormal.rgb =
        normalize(t * normalTan.x + b * normalTan.y + n * normalTan.z);
  } else {
    output.worldNormal.rgb = n;
  }
  output.worldNormal.a = 1.0;

  // Metallic / Roughness
  if (metallicRoughnessIndex != -1) {
    float4 mrSample = roughMetalMap.Sample(input.texCoord);

    float specular = mrSample.b;
    float roughness = mrSample.g;

    output.specular.r = specular * metallicFactor;
    output.specular.g = roughness * roughnessFactor;
  } else {
    output.specular.r = metallicFactor;
    output.specular.g = roughnessFactor;
  }
  output.specular.b = 0.0;
  output.specular.a = 1.0;

  // Emissive
  if (emissiveIndex != -1) {
    float4 emissiveSample = emissiveMap.Sample(input.texCoord);
    output.emissive = float4(emissiveSample.rgb, 1.0);
  } else {
    output.emissive = float4(0.0, 0.0, 0.0, 1.0);
  }

  // Position
  output.position = float4(input.modelPos, 1.0);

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

  output.primId = int(input.meshId);
  output.instanceId = draw.instanceId;
  return output;
}
