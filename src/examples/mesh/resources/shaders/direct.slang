#define MESH_TYPES_ONLY
#include "common.slang"

[[vk::binding(0, 0)]] ConstantBuffer<TransformsData> MVP;
[[vk::binding(0, 1)]] Texture2D BindlessImage2D[];
[[vk::binding(1, 1)]] SamplerState BindlessSampler[];
[[vk::binding(0, 2)]] StructuredBuffer<Vertex> vertexBuffer;
[[vk::binding(1, 2)]] StructuredBuffer<uint> indexBuffer;
[[vk::binding(0, 3)]] StructuredBuffer<MaterialData> materials;

struct VertexOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 objectPosition : TEXCOORD1;
    [[vk::location(2)]] nointerpolation int materialId : TEXCOORD2;
};

[shader("vertex")]
VertexOutput vertexMain(uint vertexId : SV_VertexID,
                        uint baseVertex : SV_StartVertexLocation) {
    Vertex vertex = vertexBuffer[vertexId + baseVertex];
    VertexOutput output;
    output.objectPosition = float4(vertex.posX, vertex.posY, vertex.posZ, 1.0);
    output.position = mul(MVP.projection, mul(MVP.view, mul(MVP.model, output.objectPosition)));
    output.uv = float2(vertex.uvX, vertex.uvY);
    output.materialId = vertex.material;
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0 {
    if (input.materialId >= 0) {
        MaterialData material = materials[input.materialId];
        if (material.basecolorIndex >= 0 && material.basecolorSamplerIndex >= 0) {
            return BindlessImage2D[NonUniformResourceIndex(material.basecolorIndex)].Sample(
                BindlessSampler[NonUniformResourceIndex(material.basecolorSamplerIndex)], input.uv);
        }
    }
    return float4(0.5, 0.5, 0.5, 1.0);
}
