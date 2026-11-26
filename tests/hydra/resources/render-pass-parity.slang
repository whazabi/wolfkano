struct Draw {
    float offset;
    float depth;
    int id;
};

[[vk::push_constant]] ConstantBuffer<Draw> draw;

[shader("vertex")]
float4 vertexMain(uint index : SV_VertexID) : SV_Position {
    const float2 vertices[3] = {float2(-0.7, -0.6), float2(0.7, -0.6), float2(0, 0.75)};
    return float4(vertices[index] + float2(draw.offset, 0), draw.depth, 1.0);
}

struct FragmentOutput {
    float4 color : SV_Target0;
    int id : SV_Target1;
};

[shader("fragment")]
FragmentOutput fragmentMain() {
    FragmentOutput result;
    result.color = draw.id == 7 ? float4(1, 0, 0, 1) : float4(0, 1, 0, 1);
    result.id = draw.id;
    return result;
}
