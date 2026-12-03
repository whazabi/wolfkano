// Shadow map passes. vertexMain with the empty fragmentMain draws opaque
// depth from positions alone; vertexMasked feeds a material module's
// fragmentShadow (gbuffer_material.slang), which discards where the
// material is transparent.
#include "common.slang"

// vp: the light's view-projection. first: the first command slot of the
// draw's range, since each indirect draw's index restarts at zero.
struct ShadowDraw {
    column_major float4x4 vp;
    uint first;
};
[[vk::push_constant]] ConstantBuffer<ShadowDraw> shadowDraw;

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vertexMain(uint vertexId: SV_VertexID, uint baseVertex: SV_StartVertexLocation,
                    uint drawId: SV_DrawIndex)
{
    // Shadows read only the position stream.
    float3 position = LoadPosition(vertexId + baseVertex);
    DrawTransform xf = LoadDrawTransform(LoadIndirectData(shadowDraw.first + drawId).meshId);
    float4 worldPos = mul(xf.model, float4(position, 1.0));

    VSOutput output;
    output.position = mul(shadowDraw.vp, worldPos);
    return output;
}

// Matches FragmentInput (gbuffer_material.slang) by location.
struct MaskedOutput {
  [[vk::location(0)]] float2 texCoord;
  [[vk::location(1)]] nointerpolation uint meshId;
  [[vk::location(2)]] nointerpolation int materialId;
  [[vk::location(3)]] float3 normal;
  [[vk::location(4)]] float4 tangent;
  [[vk::location(5)]] float3 worldPos;
  [[vk::location(6)]] float4 clipPos;
  [[vk::location(7)]] float4 prevClipPos;
  float4 position : SV_Position;
};

[shader("vertex")]
MaskedOutput vertexMasked(uint vertexId: SV_VertexID, uint baseVertex: SV_StartVertexLocation,
                          uint drawId: SV_DrawIndex)
{
    IndirectDrawDataAndMeshData draw = LoadIndirectData(shadowDraw.first + drawId);
    Vertex vertex = LoadVertexFromBuffer(vertexId + baseVertex);
    DrawTransform xf = LoadDrawTransform(draw.meshId);
    const float3 worldPos = mul(xf.model, float4(vertex.position, 1.0)).xyz;

    MaskedOutput output;
    output.position = mul(shadowDraw.vp, float4(worldPos, 1.0));
    output.texCoord = vertex.uv;
    output.meshId = draw.meshId;
    output.materialId = draw.materialIndex;
    output.normal = mul((float3x3)xf.normal, vertex.normal);
    output.tangent = float4(mul((float3x3)xf.model, vertex.tangent.xyz),
                            vertex.tangent.w * xf.handedness.x);
    output.worldPos = worldPos;
    output.clipPos = output.position;
    output.prevClipPos = output.position;
    return output;
}

// Empty for shadowpass
[shader("fragment")]
void fragmentMain() {}
