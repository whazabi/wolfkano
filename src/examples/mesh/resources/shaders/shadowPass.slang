#include "common.slang"

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput main(uint vertexId : SV_VertexID)
{
    Vertex vertex = LoadVertexFromBuffer(VERTEX_INDEX, vertexId);

    float3 position = float3(vertex.posX, vertex.posY, vertex.posZ);
    float4 worldPos = float4(position, 1.0);

    // Matrix Multiplication
    float4 clipPos = mul(MVP.projection, mul(MVP.view, mul(worldPos, MVP.model)));

    VSOutput output;
    output.position = clipPos;
    
    return output;
}
