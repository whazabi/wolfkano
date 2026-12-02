struct Draw {
    column_major float4x4 vp;
    float4 camera;
    float selected;
    int objectId, instanceId;
    float padding;
};
[[vk::push_constant]] ConstantBuffer<Draw> draw;
struct Input {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 color : COLOR;
};
struct Output { float4 position : SV_Position; float3 color : COLOR; };
[shader("vertex")]
Output vertexMain(Input v) {
    Output o; o.position = mul(draw.vp, float4(v.position,1)); o.color=v.color; return o;
}
[shader("fragment")]
float4 fragmentMain(Output v) : SV_Target { return float4(v.color,1); }
