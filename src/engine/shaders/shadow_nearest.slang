// Nearest-occluder pyramid of the shadow maps, for the PCSS blocker search
// (lighting.slang). Level 0 is half the shadow map's width; each texel holds
// the largest reversed depth, the one nearest the light, of the shadow map
// texels it covers. Dispatched once per level, with one Z group per layer.
struct Constants {
  uint level;
  uint size;  // Width and height of the level written
  uint2 pad;
};
[[vk::push_constant]] ConstantBuffer<Constants> constants;

[[vk::binding(0, 0)]] Sampler2DArray<float> shadowDepth;
// The whole pyramid; level - 1 is read while level is written.
[[vk::binding(1, 0)]] Sampler2DArray<float> pyramid;
[[vk::binding(2, 0)]] [[vk::image_format("r32f")]] RWTexture2DArray<float> output;

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= constants.size)) return;
  uint width, height, layers, levels;
  if (constants.level == 0)
    shadowDepth.GetDimensions(0, width, height, layers, levels);
  else
    pyramid.GetDimensions(constants.level - 1, width, height, layers, levels);
  const int2 last = int2(uint2(width, height)) - 1;
  // Reversed depth: nearer the light is larger.
  float nearest = 0.0;
  for (int k = 0; k < 4; ++k) {
    const int2 texel = min(int2(id.xy * 2) + int2(k & 1, k >> 1), last);
    nearest = max(nearest, constants.level == 0
                               ? shadowDepth.Load(int4(texel, id.z, 0))
                               : pyramid.Load(int4(texel, id.z, constants.level - 1)));
  }
  output[id] = nearest;
}
