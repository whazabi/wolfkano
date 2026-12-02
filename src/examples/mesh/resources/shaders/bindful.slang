#define MESH_TYPES_ONLY
#include "common.slang"

[[vk::binding(0, 0)]] ConstantBuffer<TransformsData> MVP;
[[vk::binding(0, 1)]] Texture2D baseColorMap;
[[vk::binding(1, 1)]] SamplerState baseColorSampler;
[[vk::constant_id(0)]] const uint noTextures = 0;

struct VertexInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float3 tangent : TANGENT;
    [[vk::location(3)]] float2 uv : TEXCOORD0;
    [[vk::location(4)]] float2 uv1 : TEXCOORD1;
    [[vk::location(5)]] int material : BLENDINDICES0;
};

struct VertexOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float2 normal : TEXCOORD1;
    [[vk::location(2)]] float2 tangent : TEXCOORD2;
};

[shader("vertex")]
VertexOutput vertexMain(VertexInput input) {
    VertexOutput output;
    output.position = mul(MVP.projection, mul(MVP.view, mul(MVP.model, float4(input.position, 1.0))));
    output.uv = input.uv;
    output.normal = input.normal.xy;
    output.tangent = input.tangent.xy;
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0 {
    if (noTextures == 1) {
        return float4(0.5, 0.5, 0.5, 1.0);
    }
    return baseColorMap.Sample(baseColorSampler, input.uv);
}
