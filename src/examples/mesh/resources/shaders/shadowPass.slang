#include "common.slang"

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput main(uint vertexId : SV_VertexID)
{
    // 1. Load Vertex from the ByteAddressBuffer using our helper
    //    (This solves the "vertexAlias" overlap warning)
    Vertex vertex = LoadVertexFromBuffer(VERTEX_INDEX, vertexId);

    // 2. Prepare positions
    float4 position = float4(vertex.posX, vertex.posY, vertex.posZ, 1.0);

    // 3. Matrix Multiplication
    //    Use mul(Matrix, Vector) to replicate GLSL's (M * v) column-vector logic.
    float4 modelPos = mul(position, MVP.model);
    float4 viewPos  = mul(MVP.view, modelPos);
    float4 clipPos  = mul(MVP.projection, viewPos);

    VSOutput output;
    output.position = clipPos;
    
    return output;
}
