// Screen-space outline of the selected prims, in two full-screen passes over
// one stencil image (Renderer.cpp).

// Mark pass: stencil 1 where the visible prim and instance are selected; the
// pipeline replaces the stencil of every fragment that is not discarded.
[[vk::binding(0,0)]] Texture2D<int> primIds;
[[vk::binding(1,0)]] Texture2D<int> instanceIds;
[[vk::binding(2,0)]] StructuredBuffer<int2> selected;
struct Count { uint count; };
[[vk::push_constant]] ConstantBuffer<Count> selection;
[shader("fragment")]
void markMain(float4 position : SV_Position) {
    int2 pixel=int2(position.xy);
    int2 id=int2(primIds.Load(int3(pixel,0)),instanceIds.Load(int3(pixel,0)));
    for(uint i=0;i<selection.count;++i)
        if(all(id==selected[i])) return;
    discard;
}

// Outline pass: the stencil test keeps only unmarked pixels; those within
// outlineRadius pixels of a marked one take the outline color. Its binding
// follows the mark pass's, so the two entry points share this file.
[[vk::binding(3,0)]] Texture2D<uint> stencil;
static const int outlineRadius = 2;
[shader("fragment")]
float4 outlineMain(float4 position : SV_Position) : SV_Target {
    int2 pixel=int2(position.xy);
    uint2 size;
    stencil.GetDimensions(size.x,size.y);
    for(int y=-outlineRadius;y<=outlineRadius;++y)
        for(int x=-outlineRadius;x<=outlineRadius;++x) {
            if(x*x+y*y>outlineRadius*outlineRadius) continue;
            int2 p=clamp(pixel+int2(x,y),int2(0),int2(size)-1);
            if(stencil.Load(int3(p,0)).x!=0) return float4(1,.55,.08,1);
        }
    discard;
    return 0;
}
