#include "common.slang"

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput main(uint vertexId : SV_VertexID)
{
    Vertex vertex = vertexAlias[VERTEX_INDEX][vertexId];

    float3 position = float3(vertex.posX, vertex.posY, vertex.posZ);
    float4 worldPos = float4(position, 1.0);

    // GLSL: P * V * M * v
    // Slang: mul(Matrix, Vector) acts as Matrix * Vector (Column-Vector logic)
    
    // Option 1: Chain the multiplications (reads logic right-to-left)
    float4 modelPos = mul(MVP.model, worldPos);
    float4 viewPos  = mul(MVP.view, modelPos);
    float4 clipPos  = mul(MVP.projection, viewPos);

    /* 
    // Option 2: Combine matrices first (if you prefer cleaner code)
    // Note: mul(A, B) performs standard matrix multiplication A * B
    float4x4 viewProj = mul(MVP.projection, MVP.view);
    float4x4 mvp      = mul(viewProj, MVP.model);
    float4 clipPos    = mul(mvp, worldPos);
    */

    VSOutput output;
    output.position = clipPos;
    
    return output;
}
