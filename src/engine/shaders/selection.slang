[[vk::binding(0,0)]] Texture2D<int> primIds;
[[vk::binding(1,0)]] Texture2D<int> instanceIds;
[[vk::binding(2,0)]] StructuredBuffer<int2> selected;
struct Count { uint count; };
[[vk::push_constant]] ConstantBuffer<Count> selection;
[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target {
    int2 pixel=int2(position.xy);
    int2 id=int2(primIds.Load(int3(pixel,0)),instanceIds.Load(int3(pixel,0)));
    for(uint i=0;i<selection.count;++i)
        if(all(id==selected[i])) return float4(1,.55,.08,1);
    discard;
    return 0;
}
