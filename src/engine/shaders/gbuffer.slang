// The G-buffer vertex stage, shared by every material, and the default
// material's fragment stage.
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

// Fragment stage: the default material. Generated MaterialX materials pair
// this vertex stage with their own module (material_prelude.slang).
#include "material_default.slang"
#include "gbuffer_material.slang"
