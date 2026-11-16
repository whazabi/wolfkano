// Equivalent to the example min/max inverted-depth reduction, with valid edge taps.
struct Mip { uint2 currMipDimensions, prevMipDimensions; int mipLevelIndex; };
[[vk::push_constant]] ConstantBuffer<Mip> mip;
[[vk::binding(0,0)]] [[vk::image_format("rg32f")]] RWTexture2D<float2> outputMip;
[[vk::binding(1,0)]] Sampler2D<float> depthTexture;
[[vk::binding(2,0)]] Sampler2D<float2> previousMip;
[shader("compute")]
[numthreads(16,16,1)]
void main(uint3 id : SV_DispatchThreadID) {
    if(any(id.xy>=mip.currMipDimensions)) return;
    float2 result=float2(1,0);
    if(mip.mipLevelIndex==0) {
        float d=1-depthTexture.Load(int3(id.xy,0)); result=float2(d,d);
    } else {
        uint2 taps=2+(mip.prevMipDimensions&1);
        for(uint y=0;y<taps.y;++y) for(uint x=0;x<taps.x;++x) {
            uint2 p=min(id.xy*2+uint2(x,y),mip.prevMipDimensions-1);
            float2 d=previousMip.Load(int3(p,mip.mipLevelIndex-1));
            result=float2(min(result.x,d.x),max(result.y,d.y));
        }
    }
    outputMip[id.xy]=result;
}
