// Final display transform. Everything before this pass works in linear HDR;
// this pass copies the scene color to the host output and applies the
// requested display encoding once, at the end.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColor;

struct Display {
  uint encodeSRGB;
};
[[vk::push_constant]] ConstantBuffer<Display> display;

float3 linearToSrgb(float3 color) {
  float3 c = max(color, 0.0);
  return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target {
  float4 color = sceneColor.Load(int3(int2(position.xy), 0));
  if (display.encodeSRGB != 0) color.rgb = linearToSrgb(color.rgb);
  return color;
}
