#include "common.slang"

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput main(uint vertexId : SV_VertexID)
{
    // Load vertex using the fixed 60-byte stride
    Vertex vertex = LoadVertexFromBuffer(VERTEX_INDEX, vertexId);

    float3 position = float3(vertex.posX, vertex.posY, vertex.posZ);
    float4 worldPos = float4(position, 1.0);

    // Matrix Multiplication (Column-Vector style matching GLSL)
    float4 modelPos = mul(worldPos, MVP.model);
    float4 viewPos  = mul(MVP.view, modelPos);
    float4 clipPos  = mul(MVP.projection, viewPos);

    VSOutput output;
    output.position = clipPos;
    
    return output;
}
