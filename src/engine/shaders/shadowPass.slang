#include "common.slang"
#include "drawTransform.slang"

struct ShadowDraw {
    column_major float4x4 vp;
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
    Vertex vertex = LoadVertexFromBuffer(vertexId+baseVertex);
    DrawTransform xf = drawTransforms[LoadIndirectData(drawId).meshId];
    float4 worldPos = mul(xf.model, float4(vertex.posX, vertex.posY, vertex.posZ, 1.0));

    VSOutput output;
    output.position = mul(shadowDraw.vp, worldPos);
    return output;
}

// Empty for shadowpass
[shader("fragment")]
void fragmentMain() {}
