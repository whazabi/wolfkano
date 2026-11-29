#include "common.slang"

struct ShadowDraw {
    column_major float4x4 vp;
};
[[vk::push_constant]] ConstantBuffer<ShadowDraw> shadowDraw;

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vertexMain(uint vertexId: SV_VertexID, uint baseVertex: SV_StartVertexLocation)
{
    Vertex vertex = LoadVertexFromBuffer(vertexId+baseVertex);

    float3 position = float3(vertex.posX, vertex.posY, vertex.posZ);
    float4 worldPos = float4(position, 1.0);

    // Matrix Multiplication
    float4 clipPos = mul(shadowDraw.vp, worldPos);

    VSOutput output;
    output.position = clipPos;
    
    return output;
}

// Empty for shadowpass
[shader("fragment")]
void fragmentMain() {}
