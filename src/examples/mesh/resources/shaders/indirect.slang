#include "common.slang"

struct VertexOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] nointerpolation uint meshId : TEXCOORD1;
    [[vk::location(2)]] nointerpolation int materialId : TEXCOORD2;
};

[shader("vertex")]
VertexOutput vertexMain(uint vertexId : SV_VertexID, uint drawId : SV_DrawIndex,
                        uint baseVertex : SV_StartVertexLocation) {
    // Vulkan's VertexIndex includes the indexed draw's vertex offset.
    Vertex vertex = LoadVertexFromBuffer(vertexId + baseVertex);
    VertexOutput output;
    float4 position = float4(vertex.posX, vertex.posY, vertex.posZ, 1.0);
    output.position = mul(MVP.projection, mul(MVP.view, mul(MVP.model, position)));
    output.uv = float2(vertex.uvX, vertex.uvY);
    output.meshId = LoadIndirectData(drawId).meshId;
    output.materialId = vertex.material;
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0 {
    if (input.materialId >= 0) {
        MaterialData material = LoadMaterialData(input.materialId);
        if (material.basecolorIndex >= 0 && material.basecolorSamplerIndex >= 0) {
            return BindlessImage2D[NonUniformResourceIndex(material.basecolorIndex)].Sample(
                BindlessSampler[NonUniformResourceIndex(material.basecolorSamplerIndex)], input.uv);
        }
    }
    return float4(0.5, 0.5, 0.5, 1.0);
}
