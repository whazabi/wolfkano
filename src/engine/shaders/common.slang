#include "frame.slang"
// Fixed descriptors avoid requiring descriptor indexing from Hydra hosts.
[[vk::binding(0, 0)]] Sampler2D baseMap;
[[vk::binding(1, 0)]] Sampler2D roughMetalMap;
[[vk::binding(2, 0)]] Sampler2D unusedMap;
[[vk::binding(3, 0)]] Sampler2D normalMap;
[[vk::binding(4, 0)]] Sampler2D emissiveMap;
[[vk::binding(5, 0)]] Sampler2D opacityMap;
struct Surface { float4 data[58]; };
[[vk::binding(6, 0)]] ConstantBuffer<Surface> surface;
struct Draw {
    column_major float4x4 vp;
    float4 camera;
    float selected;
    int objectId, instanceId;
    float padding;
};
[[vk::push_constant]] ConstantBuffer<Draw> draw;
struct VertexInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv : TEXCOORD0;
    [[vk::location(8)]] float4 tangent : TANGENT;
};
float4 worldPosition(float3 p) {
    return surface.data[51]*p.x + surface.data[52]*p.y +
           surface.data[53]*p.z + surface.data[54];
}
float3 worldNormal(float3 n) {
    return surface.data[55].xyz*n.x + surface.data[56].xyz*n.y + surface.data[57].xyz*n.z;
}
