// Temporal anti-aliasing resolve. Each frame renders the G-buffer with a
// different sub-pixel jitter; this pass reprojects the previous resolved image
// along the motion of each pixel and blends it with the new linear HDR scene
// color, so edges and sub-pixel detail converge to their supersampled mean.
//
// History is rejected by clipping it to the variance of the current 3x3
// neighborhood in YCoCg (Salvi 2016, Karis 2014), sampled with a 5-tap
// Catmull-Rom filter to avoid blurring, and blended with luminance weights so
// isolated bright samples do not flicker.
//
// A still frame (nothing but the jitter changed) skips all of that: it adds
// the new sample to a plain running average of the exact history texel, so
// the image converges to the mean over the jitter sequence and stops changing.
// A fixed blend weight with clipping would keep each edge pixel moving between
// its jittered samples, which shows as flicker.
[[vk::binding(0, 0)]] Sampler2D<float4> sceneColor;  // nearest
[[vk::binding(1, 0)]] Sampler2D<float2> velocity;    // nearest; current minus previous UV
[[vk::binding(2, 0)]] Sampler2D<float> depth;        // nearest; reversed depth
[[vk::binding(3, 0)]] Sampler2D<float4> history;     // linear, clamped

struct TAAConstants {
  // Unjittered previous clip space from current clip space, camera-relative.
  // Reprojects pixels without G-buffer motion (the background).
  column_major float4x4 reprojection;
  float2 invResolution;
  // 0 discards history (first frame, resize, camera change); 1 keeps it.
  float historyWeight;
  // The camera depth clear value: pixels with this depth have no geometry.
  float clearDepth;
  // Nonzero for a still frame: the current sample's running-average weight.
  float stillWeight;
};
[[vk::push_constant]] ConstantBuffer<TAAConstants> taa;

// Fraction of the current frame blended into a fully valid history.
static const float kCurrentWeight = 0.1;
// Neighborhood clip width in standard deviations.
static const float kClipGamma = 1.0;

float3 rgbToYCoCg(float3 c) {
  return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0.0, -0.5)),
                dot(c, float3(-0.25, 0.5, -0.25)));
}
float3 yCoCgToRgb(float3 c) {
  return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}
float luminance(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

// Catmull-Rom history filter in five bilinear taps (Jimenez, "Filmic SMAA").
float4 sampleHistory(float2 uv) {
  const float2 size = 1.0 / taa.invResolution;
  const float2 position = uv * size;
  const float2 center = floor(position - 0.5) + 0.5;
  const float2 f = position - center;
  const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
  const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
  const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
  const float2 w3 = f * f * (-0.5 + 0.5 * f);
  const float2 w12 = w1 + w2;
  const float2 tc0 = (center - 1.0) * taa.invResolution;
  const float2 tc3 = (center + 2.0) * taa.invResolution;
  const float2 tc12 = (center + w2 / w12) * taa.invResolution;
  float4 result = history.SampleLevel(float2(tc12.x, tc0.y), 0) * (w12.x * w0.y) +
                  history.SampleLevel(float2(tc0.x, tc12.y), 0) * (w0.x * w12.y) +
                  history.SampleLevel(tc12, 0) * (w12.x * w12.y) +
                  history.SampleLevel(float2(tc3.x, tc12.y), 0) * (w3.x * w12.y) +
                  history.SampleLevel(float2(tc12.x, tc3.y), 0) * (w12.x * w3.y);
  const float weight =
      w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
  return max(result / weight, 0.0);
}

// Clip the history color toward the neighborhood mean until it lies inside the
// box mean +- extent (Playdead's INSIDE TAA).
float3 clipToBox(float3 historyColor, float3 mean, float3 extent) {
  const float3 offset = historyColor - mean;
  const float3 units = abs(offset / max(extent, 1e-5));
  const float scale = max(units.x, max(units.y, units.z));
  return scale > 1.0 ? mean + offset / scale : historyColor;
}

[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target {
  const int2 pixel = int2(position.xy);
  const float2 uv = position.xy * taa.invResolution;
  const float4 current = sceneColor.Load(int3(pixel, 0));
  if (taa.stillWeight > 0.0) {
    const float4 accumulated = history.Load(int3(pixel, 0));
    return float4(lerp(accumulated.rgb, current.rgb, taa.stillWeight), current.a);
  }

  // Neighborhood statistics and the nearest (largest reversed depth) sample,
  // whose motion carries foreground edges over the background.
  float3 m1 = 0.0, m2 = 0.0;
  float3 minColor = 1e30, maxColor = -1e30;
  float nearestDepth = -1.0;
  int2 nearestPixel = pixel;
  const int2 last = int2(1.0 / taa.invResolution + 0.5) - 1;
  [unroll]
  for (int y = -1; y <= 1; ++y) {
    [unroll]
    for (int x = -1; x <= 1; ++x) {
      const int2 p = clamp(pixel + int2(x, y), int2(0), last);
      const float3 c = rgbToYCoCg(sceneColor.Load(int3(p, 0)).rgb);
      m1 += c;
      m2 += c * c;
      minColor = min(minColor, c);
      maxColor = max(maxColor, c);
      const float d = depth.Load(int3(p, 0));
      if (d > nearestDepth) {
        nearestDepth = d;
        nearestPixel = p;
      }
    }
  }
  const float3 mean = m1 / 9.0;
  const float3 sigma = sqrt(max(m2 / 9.0 - mean * mean, 0.0));

  // Geometry carries G-buffer motion; the background follows the camera.
  float2 motion;
  if (nearestDepth == taa.clearDepth) {
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float4 previous = mul(taa.reprojection, float4(ndc, nearestDepth, 1.0));
    const float2 previousNdc = previous.xy / previous.w;
    motion = uv - float2(previousNdc.x * 0.5 + 0.5, 0.5 - previousNdc.y * 0.5);
  } else {
    motion = velocity.Load(int3(nearestPixel, 0));
  }
  const float2 previousUv = uv - motion;

  float historyWeight = taa.historyWeight;
  if (any(previousUv < 0.0) || any(previousUv > 1.0) || any(isnan(previousUv)))
    historyWeight = 0.0;
  if (historyWeight == 0.0) return current;

  // Variance box, bounded by the neighborhood's min/max.
  const float3 boxMin = max(minColor, mean - kClipGamma * sigma);
  const float3 boxMax = min(maxColor, mean + kClipGamma * sigma);
  const float4 previous = sampleHistory(previousUv);
  const float3 clipped = yCoCgToRgb(clipToBox(rgbToYCoCg(previous.rgb),
                                              0.5 * (boxMin + boxMax),
                                              0.5 * (boxMax - boxMin)));

  // Faster motion leaves less reliable history; trust the current frame more.
  const float speed = length(motion / taa.invResolution);
  float alpha = lerp(kCurrentWeight, 0.5, saturate(speed / 32.0));
  alpha = lerp(1.0, alpha, historyWeight);

  // Luminance-weighted blend (Karis) keeps fireflies from dominating.
  const float currentW = alpha / (1.0 + luminance(current.rgb));
  const float historyW = (1.0 - alpha) / (1.0 + luminance(clipped));
  const float3 color =
      (current.rgb * currentW + clipped * historyW) / max(currentW + historyW, 1e-6);
  return float4(color, current.a);
}
