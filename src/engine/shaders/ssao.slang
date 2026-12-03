// Each pixel searches a few screen-space slices for the highest occluding
// horizon on both sides. From the horizons it derives:
// - visibility: the cosine-weighted unoccluded fraction of the hemisphere,
// - a bent normal: the mean unoccluded direction,
// - one bounce of indirect diffuse light: each occluder that raises a horizon
//   contributes its direct radiance over the arc it hides.
// Slices rotate in a 4x4 pattern that the lighting composite averages away.
#define FRAME_BINDING 4
#include "frame.slang"

struct PushConstant {
  column_major float4x4 projection;
  uint2 resolution;
  uint frameIdx;
  float radius;  // Search distance in scene units
};
[[vk::push_constant]] ConstantBuffer<PushConstant> pushConstant;

// Camera depth (reversed); world positions are reconstructed from it.
[[vk::binding(0, 0)]] Sampler2D<float> gBufferDepth;
[[vk::binding(1, 0)]] Sampler2D<float4> gBufferNormal;
// World-space bent normal and visibility. A zero normal means "use the surface normal".
[[vk::binding(2, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> outputHorizon;
[[vk::binding(3, 0)]] Sampler2D<float4> gBufferSpecular;
[[vk::binding(5, 0)]] Sampler2D<float4> directRadiance;
// Indirect diffuse radiance, cosine-weighted over the hemisphere like visibility.
[[vk::binding(6, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> outputIndirect;

static const float pi = 3.14159265359;

// World position of the pixel containing uv; w is 0 for background pixels.
float4 surfacePosition(float2 uv) {
  const int2 size = int2(pushConstant.resolution);
  const int2 pixel = clamp(int2(floor(uv * float2(size))), int2(0), size - 1);
  const float depth = gBufferDepth.Load(int3(pixel, 0));
  if (isBackgroundDepth(depth)) return float4(0.0);
  return float4(worldPositionFromDepth((float2(pixel) + 0.5) / float2(size), depth), 1.0);
}
static const uint sliceCount = 4;
static const uint stepCount = 8;
// Sine of the minimum elevation above the tangent plane for an occluder.
static const float tangentBias = 0.03;
static const float bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

// Cosine-weighted visible arc between the view vector and horizon angle h in a
// slice whose projected normal makes angle n with the view vector.
float arcIntegral(float h, float n) {
  return 0.25 * (-cos(2.0 * h - n) + cos(n) + 2.0 * h * sin(n));
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (any(id.xy >= pushConstant.resolution)) return;
  const int2 pixel = int2(id.xy);
  const float2 size = float2(pushConstant.resolution);
  const float2 uv = (float2(pixel) + 0.5) / size;
  outputHorizon[pixel] = float4(0, 0, 0, 1);
  outputIndirect[pixel] = float4(0);

  const float4 worldPos = surfacePosition(uv);
  // Background pixels keep the clear depth.
  if (worldPos.w == 0) return;
  // The geometric normal keeps normal maps from occluding their own surface.
  const float3 worldNormal = normalize(float3(gBufferSpecular.SampleLevel(uv, 0).ba,
                                              gBufferNormal.SampleLevel(uv, 0).a));
  const float3x3 view3 = (float3x3)frame.view;
  const float3 P = mul(frame.view, worldPos).xyz;
  const float3 N = normalize(mul(view3, worldNormal));
  // RH view space looks down -Z. Orthographic projections have w = 1.
  const bool orthographic = pushConstant.projection[3][3] != 0.0;
  const float3 V = orthographic ? float3(0, 0, 1) : normalize(-P);
  const float depth = orthographic ? 1.0 : max(-P.z, 1e-6);
  const float pixelsPerUnit = abs(pushConstant.projection[1][1]) * 0.5 * size.y / depth;
  const float screenRadius = min(pushConstant.radius * pixelsPerUnit, 0.25 * size.y);
  if (screenRadius < 1.0) return;

  const float rotation = (bayer[(pixel.y & 3) * 4 + (pixel.x & 3)] + 0.5) / 16.0;
  const float jitter = frac(52.9829189 * frac(0.06711056 * pixel.x + 0.00583715 * pixel.y));
  float visible = 0.0, unoccluded = 0.0;
  float3 bent = float3(0.0), indirect = float3(0.0);
  for (uint slice = 0; slice < sliceCount; ++slice) {
    const float phi = (float(slice) + rotation) / sliceCount * pi;
    // Screen UV grows downward, view-space Y upward.
    const float2 direction = float2(cos(phi), sin(phi));
    const float3 direction3 = float3(direction.x, -direction.y, 0.0);
    const float3 orthoDirection = normalize(direction3 - dot(direction3, V) * V);
    const float3 axis = cross(orthoDirection, V);
    const float3 projectedNormal = N - axis * dot(N, axis);
    const float projectedLength = length(projectedNormal);
    if (projectedLength < 1e-4) continue;
    const float cosN = clamp(dot(projectedNormal, V) / projectedLength, -1.0, 1.0);
    const float n = (dot(projectedNormal, orthoDirection) < 0.0 ? -1.0 : 1.0) * acos(cosN);

    // Signed horizon angles from V; positive toward +direction.
    float horizons[2];
    float3 gathered = float3(0.0);
    for (int side = 0; side < 2; ++side) {
      const float sign = side == 0 ? -1.0 : 1.0;
      const float limit = n + sign * 0.5 * pi;
      float current = limit;
      for (uint step = 0; step < stepCount; ++step) {
        float t = (float(step) + jitter) / stepCount;
        const float offset = max(t * t * screenRadius, float(step) + 1.0);
        const float2 sampleUv = uv + sign * direction * offset / size;
        if (any(sampleUv < 0.0) || any(sampleUv > 1.0)) break;
        const float4 sampleWorld = surfacePosition(sampleUv);
        if (sampleWorld.w == 0) continue;
        const float3 delta = mul(frame.view, sampleWorld).xyz - P;
        const float distance = length(delta);
        // Samples snap to pixel centers slightly off the slice. Only geometry
        // clearly above the tangent plane occludes, so surfaces keep full visibility.
        if (distance <= 1e-6 || dot(N, delta) <= tangentBias * distance) continue;
        // Fade distant samples back to the unoccluded horizon.
        const float falloff = saturate(2.5 * (1.0 - distance / pushConstant.radius));
        const float angle =
            lerp(limit, sign * acos(clamp(dot(delta / distance, V), -1.0, 1.0)), falloff);
        if (sign * angle >= sign * current) continue;
        // The occluder lights the arc it hides if it faces the receiver.
        const float3 sampleNormal = gBufferNormal.SampleLevel(sampleUv, 0).xyz;
        if (dot(sampleNormal, worldPos.xyz - sampleWorld.xyz) > 0.0)
          gathered += directRadiance.SampleLevel(sampleUv, 0).rgb *
                      (arcIntegral(current, n) - arcIntegral(angle, n));
        current = angle;
      }
      horizons[side] = current;
    }
    const float sliceVisible = arcIntegral(horizons[0], n) + arcIntegral(horizons[1], n);
    const float sliceTotal =
        arcIntegral(n - 0.5 * pi, n) + arcIntegral(n + 0.5 * pi, n);
    visible += projectedLength * sliceVisible;
    unoccluded += projectedLength * sliceTotal;
    indirect += projectedLength * gathered;
    const float middle = 0.5 * (horizons[0] + horizons[1]);
    bent += projectedLength * sliceVisible * (cos(middle) * V + sin(middle) * orthoDirection);
  }
  if (unoccluded <= 0.0) return;
  const float visibility = saturate(visible / unoccluded);
  // Rows of view3 are the camera axes, so v * view3 returns to world space.
  const float3 bentWorld = length(bent) > 1e-6 ? normalize(mul(bent, view3)) : worldNormal;
  outputHorizon[pixel] = float4(bentWorld, visibility);
  outputIndirect[pixel] = float4(indirect / unoccluded, 0.0);
}
