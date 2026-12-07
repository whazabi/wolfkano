// Deferred lighting in three passes sharing one descriptor layout:
// - fragmentDirect writes the direct radiance of scene lights and dome suns,
//   plus emission, which SSAO reads for indirect light.
// - fragmentMain composites direct light with world (dome probe and ambient
//   fill) and indirect light, occluded by SSAO.
// - fragmentTransmission shades transmissive surfaces, which a second
//   G-buffer pass draws over the opaque ones after fragmentMain, refracting
//   a copy of the lit opaque scene.
// G-buffer targets (gbuffer_pack.slang): RT1, RT3, RT0, camera depth, RT4.
layout(set = 0, binding = 0) Sampler2D gBufferNormals;
layout(set = 0, binding = 1) Sampler2D gBufferMaterial;
layout(set = 0, binding = 2) Sampler2D gBufferBaseColor;
// Camera depth (reversed); world positions are reconstructed from it.
layout(set = 0, binding = 3) Sampler2D<float> gBufferDepth;
layout(set = 0, binding = 4) Sampler2D<uint4> gBufferLayers;
// SSAO: world-space bent normal (zero for the surface normal) and visibility.
layout(set = 0, binding = 5) Sampler2D ambientOcclusion;

layout(set = 0, binding = 6) Sampler2DArrayShadow shadowMap;
layout(set = 0, binding = 7) Sampler2D gBufferEmission;  // RT2

#define FRAME_BINDING 8
#include "frame.slang"
#include "dome.slang"
#include "bsdf.slang"

// Dome light image as a mipmapped cube in dome space, shown behind geometry.
layout(set = 0, binding = 9) SamplerCube domeBackground;
// SSAO indirect diffuse radiance.
layout(set = 0, binding = 10) Sampler2D indirectDiffuse;
// fragmentDirect's output.
layout(set = 0, binding = 11) Sampler2D directRadiance;
// Dome world probe: the residual image prefiltered for GGX roughness per mip.
layout(set = 0, binding = 12) SamplerCube worldProbe;
// The shadow maps without depth comparison, for the PCSS blocker search.
layout(set = 0, binding = 13) Sampler2DArray<float> shadowDepth;
// Directional albedos of the BSDF lobes (brdf_lut.slang), linear and clamped.
layout(set = 0, binding = 14) Sampler2D brdfLut;
// Nearest-occluder pyramid of the shadow maps (shadow_nearest.slang): level 0
// is half their width, each texel the largest reversed depth it covers.
layout(set = 0, binding = 15) Sampler2DArray<float> shadowNearest;
// Transmission (fragmentTransmission): fragmentMain's output with a mip chain
// (linear, clamped), the camera depth of the opaque surfaces alone, and the
// farthest transmissive surface of each pixel (reversed depth, 1 where none).
layout(set = 0, binding = 16) Sampler2D opaqueColor;
layout(set = 0, binding = 17) Sampler2D<float> opaqueDepth;
layout(set = 0, binding = 18) Sampler2D<float> transmissiveBackDepth;

struct FragmentInput {
  float2 texCoord : TEXCOORD0;
};

struct FragmentOutput {
  float4 color : SV_Target;
  float depth : SV_Depth;
};

// Pixel-center UV of a camera pixel. The G-buffer is read with nearest
// samplers at this UV, like the other full-resolution inputs.
float2 pixelUv(int2 pixel) {
  float2 size;
  gBufferDepth.GetDimensions(size.x, size.y);
  return (float2(pixel) + 0.5) / size;
}

GBufferSurface loadSurface(int2 pixel) {
  const float2 uv = pixelUv(pixel);
  return unpackGBuffer(gBufferBaseColor.SampleLevel(uv, 0.0),
                       gBufferNormals.SampleLevel(uv, 0.0),
                       gBufferEmission.SampleLevel(uv, 0.0),
                       gBufferMaterial.SampleLevel(uv, 0.0),
                       gBufferLayers.SampleLevel(uv, 0.0));
}

// World position of a pixel's surface; w is 0 for background pixels.
float4 surfacePosition(int2 pixel) {
  float2 size;
  gBufferDepth.GetDimensions(size.x, size.y);
  pixel = clamp(pixel, int2(0), int2(size) - 1);
  const float depth = gBufferDepth.Load(int3(pixel, 0));
  if (isBackgroundDepth(depth)) return float4(0.0);
  return float4(worldPositionFromDepth((float2(pixel) + 0.5) / size, depth), 1.0);
}

// Curved surfaces are tessellated into triangles whose neighbors bend out of
// the receiver's triangle plane. Within a filter footprint the bend reaches
// above the plane, and the surface shadows itself in lines along its
// triangle edges. The receiver plane is therefore raised along its normal by
// a cone: shadowBendTolerance times the distance along the surface from the
// receiver, starting shadowBendTexels texels wide. A blocker shading a
// receiver at distance r stands about r times (light distance / light radius)
// above it, far steeper than the cone, so it hides only the surface itself.
static const float shadowBendTolerance = 0.1;
static const float shadowBendTexels = 0.5;

// The receiver's triangle plane as seen in a shadow map layer.
struct ReceiverPlane {
  float2 gradient;  // Depth per unit of shadow UV
  float tolerance;  // Depth of the bend cone per unit of shadow UV
};

ReceiverPlane receiverPlane(float4x4 shadowVp, float4 clip, float3 geometricNormal) {
  ReceiverPlane plane = {float2(0.0), 0.0};
  float3 ndc = clip.xyz / clip.w;
  float3 axis = abs(geometricNormal.z) < 0.9 ? float3(0, 0, 1) : float3(0, 1, 0);
  float3 tangent = normalize(cross(axis, geometricNormal));
  float3 bitangent = cross(geometricNormal, tangent);
  // Derivatives of the NDC position per world unit along each direction.
  float4 t = mul(shadowVp, float4(tangent, 0.0));
  float4 b = mul(shadowVp, float4(bitangent, 0.0));
  float4 n = mul(shadowVp, float4(geometricNormal, 0.0));
  float3 dt = (t.xyz - ndc * t.w) / clip.w;
  float3 db = (b.xyz - ndc * b.w) / clip.w;
  float3 dn = (n.xyz - ndc * n.w) / clip.w;
  float determinant = dt.x * db.y - dt.y * db.x;
  float scale = length(dt.xy) * length(db.xy);
  if (abs(determinant) > 1e-5 * scale)
    plane.gradient = float2(2.0, -2.0) *
                     float2(dt.z * db.y - dt.y * db.z, dt.x * db.z - dt.z * db.x) / determinant;
  // World distance along the surface per unit of shadow UV, in its most
  // stretched direction (UV is half of NDC), capped near edge-on receivers.
  float surfacePerUv = 2.0 * sqrt(dot(dt.xy, dt.xy) + dot(db.xy, db.xy)) /
                       max(abs(determinant), 0.1 * scale);
  plane.tolerance = shadowBendTolerance * abs(dn.z) * surfacePerUv;
  return plane;
}

float4 pcfWeights(float coordinate, float firstTexel) {
  float4 delta = firstTexel + float4(0, 1, 2, 3) - coordinate;
  // Combine the bilinear weights of the four original sample offsets.
  return 0.25 * (saturate(1.0 - abs(delta + 0.75)) + saturate(1.0 - abs(delta + 0.25)) +
                 saturate(1.0 - abs(delta - 0.25)) + saturate(1.0 - abs(delta - 0.75)));
}

// A receiver's position in one shadow map layer.
struct ShadowLookup {
  float2 uv;
  float depth;      // Reversed depth, 1 at the near plane
  float2 gradient;  // Receiver plane depth per unit of shadow UV
  float tolerance;  // Bend cone depth per unit of shadow UV (receiverPlane)
  float2 texSize;
  int layer;
};

bool shadowLookup(float4x4 shadowVp, int layer, float4 worldPos, float3 geometricNormal,
                  out ShadowLookup s) {
  s = {};
  float4 clip = mul(shadowVp, worldPos);
  if (clip.w <= 0.0) return false;
  float3 ndc = clip.xyz / clip.w;
  if (any(abs(ndc.xy) > 1.0) || ndc.z < 0.0 || ndc.z > 1.0) return false;
  s.uv = ndc.xy * float2(0.5, -0.5) + 0.5;
  s.depth = ndc.z;
  float layers;
  shadowMap.GetDimensions(s.texSize.x, s.texSize.y, layers);
  const ReceiverPlane plane = receiverPlane(shadowVp, clip, geometricNormal);
  s.gradient = plane.gradient;
  s.tolerance = plane.tolerance;
  s.layer = layer;
  return true;
}

// Evaluate the receiver plane at the exact depth texel being compared,
// raised by the bend cone. The remaining bias covers depth rounding.
float receiverDepthAt(ShadowLookup s, float2 uv) {
  float cone = s.tolerance * (length(uv - s.uv) + shadowBendTexels / s.texSize.x);
  return saturate(s.depth + dot(s.gradient, uv - s.uv) + cone) + 2.4e-7;
}

// Fixed-size percentage-closer filter: a 4x4 tent over about 1.5 texels.
float PCF(ShadowLookup s) {
  float2 texel = s.uv * s.texSize - 0.5;
  float2 first = floor(texel - 0.75);
  float4 weightsX = pcfWeights(texel.x, first.x);
  float4 weightsY = pcfWeights(texel.y, first.y);

  float result = 0.0;
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      float2 tap = (clamp(first + float2(x, y), 0.0, s.texSize - 1.0) + 0.5) / s.texSize;
      result += weightsX[x] * weightsY[y] *
                shadowMap.SampleCmpLevelZero(float3(tap, s.layer), receiverDepthAt(s, tap));
    }
  }
  return result;
}

// Light::shadow.w values, shared with FrameData.h.
static const int shadowPCF = 0;
static const int shadowPCSSPerspective = 1;
static const int shadowPCSSOrthographic = 2;
static const int pcssBlockerTaps = 16;
static const int pcssFilterTaps = 16;
// Largest search and filter radius, in shadow UV. Narrow spot lights spread a
// penumbra over more UV than wide ones, so a tight cap hardens their shadows.
static const float pcssMaxRadius = 0.1;

// Distance from the light along its axis for a reversed shadow depth.
// shadow.yz are the projection's near and far distances.
float shadowDistance(float4 shadow, float depth) {
  if (int(shadow.w) == shadowPCSSOrthographic) return shadow.z + depth * (shadow.y - shadow.z);
  return shadow.y * shadow.z / (depth * (shadow.z - shadow.y) + shadow.y);
}

// Penumbra radius in shadow UV that a blocker at blockerDistance casts on a
// receiver at receiverDistance: similar triangles through the light's disc.
float penumbraRadius(float4 shadow, float receiverDistance, float blockerDistance) {
  float spread = max(receiverDistance - blockerDistance, 0.0);
  if (int(shadow.w) == shadowPCSSOrthographic) return shadow.x * spread;
  return shadow.x * spread / (receiverDistance * max(blockerDistance, 1e-6));
}

// The 2x2 texels a bilinear lookup at uv reads: the lower-left texel and its
// bilinear weights along X and Y.
void bilinearTexels(float2 uv, float2 texSize, out int2 first, out float2 weight) {
  float2 texel = uv * texSize - 0.5;
  first = int2(floor(texel));
  weight = texel - floor(texel);
}

// Golden-angle spiral: evenly covers the unit disc for any tap count.
float2 spiralTap(int index, int count, float2 rotation) {
  float radius = sqrt((float(index) + 0.5) / float(count));
  float angle = float(index) * 2.39996323;
  float2 direction = float2(cos(angle), sin(angle));
  return radius * float2(direction.x * rotation.x - direction.y * rotation.y,
                         direction.x * rotation.y + direction.y * rotation.x);
}

// Blocker search taps: the first at the receiver itself, the rest on a golden
// angle spiral whose radius grows quadratically. Where narrowSearch cannot
// shrink the search disc, it can be hundreds of texels wide, and uniform taps
// over it step tens of texels apart and miss thin occluders such as posts and
// bollards, even directly over the receiver. A blocker's reach shrinks with
// its distance from the light, so the near ones that need distant taps are
// seen over a wide area; dense taps near the receiver find the thin, close ones.
float2 searchTap(int index, int count, float2 rotation) {
  float t = float(index) / float(count - 1);
  float angle = float(index) * 2.39996323;
  float2 direction = float2(cos(angle), sin(angle));
  return t * t * float2(direction.x * rotation.x - direction.y * rotation.y,
                        direction.x * rotation.y + direction.y * rotation.x);
}

// Shrink the blocker search radius with the nearest-occluder pyramid. At the
// level whose texels span the search diameter, the 2x2 texels around the
// receiver cover the whole search disc, so nothing in it is nearer the light
// than their maximum. An occluder farther from the light shades a smaller
// area around itself, so none beyond the penumbra radius of that nearest one
// can shade the receiver, and every step is conservative. The smaller disc
// selects a finer level for the next step, down to the receiver's own surface.
float narrowSearch(ShadowLookup s, float4 shadow, float receiver, float radius,
                   float minRadius) {
  uint width, height, layers, levels;
  shadowNearest.GetDimensions(0, width, height, layers, levels);
  for (int step = 0; step < 3 && radius > minRadius; ++step) {
    // Level texels span 2^(level + 1) shadow map texels.
    int level = int(clamp(ceil(log2(radius * s.texSize.x)), 0.0, float(levels - 1)));
    shadowNearest.GetDimensions(uint(level), width, height, layers, levels);
    int2 last = int2(uint2(width, height)) - 1;
    int2 corner = int2(round(s.uv * float2(uint2(width, height))));
    float nearest = 0.0;
    for (int k = 0; k < 4; ++k) {
      int2 texel = clamp(corner - 1 + int2(k & 1, k >> 1), 0, last);
      nearest = max(nearest, shadowNearest.Load(int4(texel, s.layer, level)));
    }
    float bound = clamp(penumbraRadius(shadow, receiver, shadowDistance(shadow, nearest)),
                        minRadius, radius);
    // A finer level rarely helps much once the disc stops shrinking quickly.
    bool settled = bound > 0.5 * radius;
    radius = bound;
    if (settled) break;
  }
  return radius;
}

// Percentage-closer soft shadows (Fernando 2005): find the average depth of
// the blockers between the receiver and the light, estimate the penumbra
// from it and the light's size, then filter over that radius.
float PCSS(ShadowLookup s, float4 shadow, float2 pixel) {
  // Interleaved gradient noise rotates the taps per pixel, offset along the
  // pattern every frame (Jimenez 2014) so TAA averages the rotations instead
  // of keeping each pixel's fixed undersampling pattern.
  float2 shifted = pixel + 5.588238 * float(int(frame.noise.x) & 63);
  float noise = frac(52.9829189 * frac(dot(shifted, float2(0.06711056, 0.00583715))));
  float2 rotation = float2(cos(6.28318531 * noise), sin(6.28318531 * noise));
  float2 texelSize = 1.0 / s.texSize;
  int2 lastTexel = int2(s.texSize) - 1;
  float minRadius = 1.5 * texelSize.x;
  float maxRadius = max(pcssMaxRadius, 2.0 * texelSize.x);
  float receiver = shadowDistance(shadow, s.depth);
  // Blockers nearest the light cast the widest penumbra; search that far.
  float searchRadius = clamp(penumbraRadius(shadow, receiver, shadow.y), minRadius, maxRadius);
  searchRadius = narrowSearch(s, shadow, receiver, searchRadius, minRadius);

  float blockerSum = 0.0, blockerCount = 0.0;
  // The occluder nearest the receiver in UV, for when no blocker is within reach.
  float nearestOffset = 2.0, nearestBlocker = 0.0;
  for (int i = 0; i < pcssBlockerTaps; ++i) {
    int2 first;
    float2 weight;
    bilinearTexels(s.uv + searchRadius * searchTap(i, pcssBlockerTaps, rotation), s.texSize,
                   first, weight);
    for (int k = 0; k < 4; ++k) {
      int2 texel = clamp(first + int2(k & 1, k >> 1), 0, lastTexel);
      float2 center = (float2(texel) + 0.5) * texelSize;
      float depth = shadowDepth.Load(int4(texel, s.layer, 0));
      float receiverHere = receiverDepthAt(s, center);
      // Reversed depth: blockers are nearer the light, so larger.
      if (depth <= receiverHere) continue;
      // Measure the gap to the receiver plane below the blocker rather than to
      // the receiver point: on sloped receivers, blockers to the side are
      // otherwise taken as farther above the receiver than they are.
      float blocker = receiver - (shadowDistance(shadow, receiverHere) -
                                  shadowDistance(shadow, depth));
      float offset = length(center - s.uv);
      if (offset < nearestOffset) {
        nearestOffset = offset;
        nearestBlocker = blocker;
      }
      // Skip blockers too far to the side to cover any part of the light.
      float reach = max(penumbraRadius(shadow, receiver, blocker), minRadius);
      if (offset > reach) continue;
      blockerSum += blocker;
      blockerCount += 1.0;
    }
  }
  if (nearestOffset > 1.0) return 1.0;

  // The sparse taps can miss every texel within reach although the receiver
  // lies in a penumbra or a contact shadow. Then estimate from the occluder
  // nearest the receiver: the edge or contact closest to it. An average of
  // all occluders would let distant ones, which on sloped receivers lie much
  // farther above the receiver, widen the penumbra.
  // At contact the penumbra keeps PCF's footprint of about 1.5 texels.
  float blocker = blockerCount > 0.0 ? blockerSum / blockerCount : nearestBlocker;
  float radius = clamp(penumbraRadius(shadow, receiver, blocker), minRadius, maxRadius);
  // Rotate the filter taps differently from the search taps.
  rotation = float2(rotation.x * 0.70710678 - rotation.y * 0.70710678,
                    rotation.x * 0.70710678 + rotation.y * 0.70710678);
  float result = 0.0;
  for (int i = 0; i < pcssFilterTaps; ++i) {
    // A bilinear 2x2 comparison per tap, each texel against its own receiver depth.
    int2 first;
    float2 weight;
    bilinearTexels(s.uv + radius * spiralTap(i, pcssFilterTaps, rotation), s.texSize, first,
                   weight);
    float4 lit;
    for (int k = 0; k < 4; ++k) {
      float2 center = (float2(clamp(first + int2(k & 1, k >> 1), 0, lastTexel)) + 0.5) *
                      texelSize;
      lit[k] = shadowMap.SampleCmpLevelZero(float3(center, s.layer), receiverDepthAt(s, center));
    }
    result += lerp(lerp(lit.x, lit.y, weight.x), lerp(lit.z, lit.w, weight.x), weight.y);
  }
  return result / float(pcssFilterTaps);
}

float shadowVisibility(Lights light, int face, int layer, float4 worldPos,
                       float3 geometricNormal, float2 pixel) {
  if (frame.settings.y == 0.0) return 1.0;
  ShadowLookup s;
  if (!shadowLookup(light.shadowVp[face], layer, worldPos, geometricNormal, s)) return 1.0;
  if (int(light.shadow.w) == shadowPCF) return PCF(s);
  return PCSS(s, light.shadow, pixel);
}

// RenderLight::Type values, shared with RenderScene.h.
static const int directionalLight = 0;
static const int spotLight = 3;

int cubeFace(float3 direction) {
  float3 magnitude = abs(direction);
  if (magnitude.x >= max(magnitude.y, magnitude.z)) return direction.x >= 0 ? 0 : 1;
  if (magnitude.y >= magnitude.z) return direction.y >= 0 ? 2 : 3;
  return direction.z >= 0 ? 4 : 5;
}

float3 toDome(float3 direction) {
  return mul(frame.dome.rotation, float4(direction, 0.0)).xyz;
}

// Like Storm's skydome: a trilinear cube lookup with the hardware-selected mip,
// so detail smaller than a pixel filters instead of aliasing. Call it in uniform
// control flow, where the implicit derivatives are defined.
float3 domeBackgroundColor(float2 texCoord) {
  // The negative-height viewport maps the top row to clip-space Y = 1.
  float2 ndc = float2(texCoord.x * 2.0 - 1.0, 1.0 - texCoord.y * 2.0);
  // Reversed depth: 1 is the near plane, smaller values are farther away. The
  // points are relative to the camera, so their difference keeps full precision
  // and also covers the parallel rays of orthographic cameras.
  float4 nearPoint = mul(frame.inverseViewRotationProjection, float4(ndc, 1.0, 1.0));
  float4 farPoint = mul(frame.inverseViewRotationProjection, float4(ndc, 0.5, 1.0));
  float3 direction = farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w;
  return domeBackground.Sample(toDome(direction)).rgb * frame.dome.scaleMips.rgb;
}

// Cosine-convolved residual dome irradiance.
float3 domeIrradianceAt(float3 direction) {
  float basis[9];
  shBasis(normalize(toDome(direction)), basis);
  float3 irradiance = float3(0.0);
  for (int k = 0; k < 9; ++k) irradiance += frame.dome.irradiance[k].rgb * basis[k];
  return max(irradiance, 0.0);
}

// Interreflections inside occluded regions brighten AO on light surfaces
// (Jimenez et al. 2016, "Practical Real-Time Strategies for Accurate Indirect Occlusion").
float3 multiBounce(float visibility, float3 albedo) {
  float3 a = 2.0404 * albedo - 0.3324;
  float3 b = -4.7951 * albedo + 0.6417;
  float3 c = 2.7552 * albedo + 0.6903;
  return saturate(max(visibility, ((visibility * a + b) * visibility + c) * visibility));
}

// Specular occlusion from diffuse visibility (Lagarde and de Rousiers 2014).
float specularOcclusion(float NdotV, float visibility, float roughness) {
  return saturate(pow(NdotV + visibility, exp2(-16.0 * roughness - 1.0)) - 1.0 + visibility);
}

struct HorizonResult {
  float3 bentNormal;  // World space, from the geometric normal
  float visibility;
  float3 indirect;
};

// SSAO rotates its horizon slices in a 4x4 pattern. Average each 4x4
// neighborhood over samples on the same surface to resolve the pattern.
HorizonResult resolveHorizon(int2 pixel, float3 position, float3 normal) {
  float2 size;
  gBufferDepth.GetDimensions(size.x, size.y);
  const float tolerance = 0.02 * length(frame.camera.xyz - position) + 1e-6;
  HorizonResult result = {float3(0.0), 0.0, float3(0.0)};
  float weightSum = 0.0;
  for (int y = -2; y < 2; ++y) {
    for (int x = -2; x < 2; ++x) {
      const int2 samplePixel = clamp(pixel + int2(x, y), int2(0), int2(size) - 1);
      float2 uv = (float2(samplePixel) + 0.5) / size;
      float4 samplePosition = surfacePosition(samplePixel);
      if (samplePosition.w == 0.0) continue;
      float3 sampleNormal = gbufferOctDecode(gBufferNormals.SampleLevel(uv, 0.0).xy);
      float plane = abs(dot(normal, samplePosition.xyz - position)) / tolerance;
      float weight = x == 0 && y == 0
          ? 1.0
          : pow(saturate(dot(normal, sampleNormal)), 8.0) * saturate(1.0 - plane);
      if (weight <= 0.0) continue;
      float4 h = ambientOcclusion.SampleLevel(uv, 0.0);
      result.bentNormal += weight * h.xyz;
      result.visibility += weight * h.w;
      result.indirect += weight * indirectDiffuse.SampleLevel(uv, 0.0).rgb;
      weightSum += weight;
    }
  }
  result.visibility /= weightSum;
  result.indirect /= weightSum;
  return result;
}

// The dome world probe along a direction, blurred for a GGX roughness (its
// mips are prefiltered for it); black without a dome.
float3 sampleProbeAlong(float3 direction, float roughness) {
  if (frame.dome.scaleMips.w <= 0.0) return float3(0.0);
  return worldProbe.SampleLevel(toDome(direction), roughness * (frame.dome.scaleMips.w - 1.0))
             .rgb * frame.dome.scaleMips.rgb;
}

struct ProbeRadiance {
  float3 specular;  // Along the base reflection
  float3 coat;      // Along the coat reflection
};

ProbeRadiance sampleProbe(GBufferSurface s, float3 V) {
  ProbeRadiance p;
  p.specular = sampleProbeAlong(reflect(-V, s.shadingNormal), max(s.roughness, bsdfMinRoughness));
  p.coat = s.coatWeight > 0.0
      ? sampleProbeAlong(reflect(-V, s.coatNormal), max(s.coatRoughness, bsdfMinRoughness))
      : float3(0.0);
  return p;
}

// Direct light of scene lights and dome suns on surface s, plus emission.
float3 shadeDirect(GBufferSurface s, float4 worldPos, float2 pixel) {
  float3 finalColor = s.emission;
  const float3 V = normalize(frame.camera.xyz - worldPos.xyz);
  const BsdfSetup bsdf = setupBsdf(s, V, brdfLut);
  // The shadow comparison's bias only covers shadow-map rounding, so shadow
  // lookups move the reconstructed position off its surface by the camera
  // depth's rounding. Without this, whole triangles shadow themselves where
  // the reconstruction lands just behind the surface the shadow map holds.
  const float positionError =
      worldPositionError(pixelUv(int2(pixel)), gBufferDepth.Load(int3(int2(pixel), 0)));

  for (int i = 0; i < int(frame.ambientCount.w); ++i) {
    Lights light = frame.lights[i];
    if (all(light.color.rgb == 0.0)) continue;
    int type = int(light.position.w);
    int layer = int(light.direction.w);
    float3 L = light.direction.xyz;
    float attenuation = 1.0;
    int face = 0;
    if (type != directionalLight) {
      float3 toLight = light.position.xyz - worldPos.xyz;
      float distance = length(toLight);
      if (distance <= 0.0) continue;
      L = toLight / distance;
      float scaledDistance = distance * frame.settings.w;
      attenuation = 1.0 / (scaledDistance * scaledDistance + 0.0001);
      if (type == spotLight) {
        float cosTheta = dot(light.direction.xyz, L);
        attenuation *= light.cone.x < light.cone.y
            ? smoothstep(light.cone.x, light.cone.y, cosTheta)
            : step(light.cone.x, cosTheta);
      }
      if (light.cone.z != 0.0) face = cubeFace(-L);
    }
    // The coat may face the light where the base does not, and transmission
    // passes light from behind.
    const bool lit = dot(s.shadingNormal, L) > 0.0 || s.transmission > 0.0 ||
                     (s.coatWeight > 0.0 && dot(s.coatNormal, L) > 0.0);
    if (!lit || attenuation <= 0.0) continue;
    // Toward the light's side: transmission also lights from behind.
    const float3 offset = (dot(s.geometricNormal, L) >= 0.0 ? positionError : -positionError) *
                          s.geometricNormal;
    float vis = shadowVisibility(light, face, layer + face, float4(worldPos.xyz + offset, 1.0),
                                 s.geometricNormal, pixel);
    if (vis <= 0.001) continue;
    finalColor += evaluateBsdf(bsdf, L) * light.color.rgb * (attenuation * vis);
  }
  return finalColor;
}

// Direct light of the pixel's G-buffer surface. Background is black.
float3 shadeDirect(float4 worldPos, float2 pixel) {
  if (worldPos.w == 0.0) return float3(0.0);
  return shadeDirect(loadSurface(int2(pixel)), worldPos, pixel);
}

float4 shade(FragmentInput input, int2 pixel, float4 worldPos, float3 background) {
  if (worldPos.w == 0.0) {
    if (frame.dome.flags.x != 0.0) return float4(background, 1.0);
    // The base color target keeps the clear color.
    return float4(gBufferBaseColor.SampleLevel(pixelUv(pixel), 0.0).rgb, 1.0);
  }
  const GBufferSurface s = loadSurface(pixel);
  float3 basecolor = s.baseColor;
  float3 finalColor = directRadiance.SampleLevel(pixelUv(pixel), 0.0).rgb;
  float3 geometricNormal = s.geometricNormal;
  float3 N = s.shadingNormal;
  float3 V = normalize(frame.camera.xyz - worldPos.xyz);
  const BsdfSetup bsdf = setupBsdf(s, V, brdfLut);
  const float roughness = max(s.roughness, bsdfMinRoughness);

  HorizonResult h = resolveHorizon(pixel, worldPos.xyz, N);
  // Bend the shading normal as the scan bent the geometric normal.
  float3 bentNormal = dot(h.bentNormal, h.bentNormal) > 0.25
      ? normalize(N + normalize(h.bentNormal) - geometricNormal)
      : N;
  float3 occlusion = multiBounce(h.visibility, basecolor);

  // Fill light: the scene's ambient color, unaffected by the surface material
  // apart from what transmission passes through instead.
  finalColor += frame.ambientCount.rgb * basecolor * (1.0 - s.transmission) * occlusion;
  // Dome world probe and screen-space indirect light.
  float3 worldRadiance = frame.dome.scaleMips.rgb * domeIrradianceAt(bentNormal) / domePi;
  const ProbeRadiance probe = sampleProbe(s, V);
  // Transmissive surfaces are shaded by fragmentTransmission; the dome
  // straight through covers any that reach this pass.
  float3 transmittedRadiance = float3(0.0);
  if (s.transmission > 0.0) transmittedRadiance = sampleProbeAlong(-V, roughness);
  finalColor += evaluateAmbient(bsdf, probe.specular, probe.coat, transmittedRadiance,
                                worldRadiance * occlusion + h.indirect,
                                specularOcclusion(bsdf.NdotV, h.visibility, roughness));
  return float4(finalColor, 1.0);
}

// IOR of a dielectric from its reflectance at normal incidence (iorToF0's
// inverse); 1 for no reflectance.
float f0ToIor(float f0) {
  const float r = sqrt(saturate(f0));
  return (1.0 + r) / max(1.0 - r, 1e-3);
}

// Radiance arriving at P through a transmissive surface, from the lit opaque
// scene (opaqueColor) where the transmitted ray lands on screen, else from the
// dome. frontDepth is the surface's camera depth.
//
// Thin-walled surfaces pass the view ray straight through. Solid ones refract
// it into the body, cross it and refract it out (Filament's solid-sphere
// approximation, the exit normal bent halfway back toward the entry normal).
// The body's thickness along the view ray is the distance to the farthest
// transmissive surface behind P, limited by the opaque scene behind.
// Roughness blurs the result through opaqueColor's mips.
float3 transmittedRadiance(GBufferSurface s, float3 P, float3 V, int2 pixel, float frontDepth) {
  float2 size;
  opaqueDepth.GetDimensions(size.x, size.y);
  const float2 uv = (float2(pixel) + 0.5) / size;
  const float3 N = s.shadingNormal;
  const float NdotV = max(dot(N, V), 1e-4);

  const float behindDepth = opaqueDepth.Load(int3(pixel, 0));
  const bool background = isBackgroundDepth(behindDepth);
  // The opaque scene's distance behind P along the view ray.
  const float behind =
      background ? 1e30 : distance(P, worldPositionFromDepth(uv, behindDepth));

  float3 direction = -V, exitPoint = P;
  float inside = 0.0;
  if ((s.flags & GBUFFER_FLAG_THIN_WALLED) == 0u) {
    const float ior = max(f0ToIor(s.specularF0), 1.0);
    const float backDepth = transmissiveBackDepth.Load(int3(pixel, 0));
    // Reversed depth: smaller is farther.
    if (backDepth < frontDepth)
      inside = min(distance(P, worldPositionFromDepth(uv, backDepth)), behind);
    const float3 r = refract(-V, N, 1.0 / ior);
    const float NdotR = dot(N, r);
    // A sphere's chords are proportional to their cosines at the entry point.
    exitPoint = P + r * (inside * min(-NdotR / NdotV, 4.0));
    const float3 exitNormal = normalize(NdotR * r - 0.5 * N);
    direction = refract(r, exitNormal, ior);
    // Total internal reflection: keep the ray inside's direction.
    direction = dot(direction, direction) > 0.0 ? normalize(direction) : r;
  }

  const float roughness = max(s.roughness, bsdfMinRoughness);
  const float alpha = roughness * roughness;
  // The lobe's footprint, roughly alpha of the half screen.
  const float lod = log2(max(alpha * 0.5 * size.y, 1.0));
  const float4 clip = background
      ? clipFromWorld(direction, 0.0)
      : clipFromWorld(exitPoint + direction * max(behind - inside, 0.0), 1.0);
  float2 hitUv = uvFromClip(clip);
  if (clip.w > 0.0 && all(hitUv >= 0.0) && all(hitUv <= 1.0)) {
    // Opaque surfaces in front of the transmissive one are not behind it:
    // fall back to the straight view.
    if (opaqueDepth.SampleLevel(hitUv, 0.0) > frontDepth) hitUv = uv;
    return opaqueColor.SampleLevel(hitUv, lod).rgb;
  }
  return sampleProbeAlong(direction, roughness);
}

// Transmissive surfaces over the opaque scene: direct light (with the
// mirrored transmission lobe for lights behind), probe reflections and the
// refracted scene. SSAO, which covers only the opaque scene, is not applied.
[shader("fragment")]
FragmentOutput fragmentTransmission(FragmentInput input, float4 position : SV_Position) {
  const int2 pixel = int2(position.xy);
  const float depth = gBufferDepth.Load(int3(pixel, 0));
  if (isBackgroundDepth(depth) || depth == opaqueDepth.Load(int3(pixel, 0))) discard;
  const float4 worldPos = float4(worldPositionFromDepth(pixelUv(pixel), depth), 1.0);
  GBufferSurface s = loadSurface(pixel);
  const float3 V = normalize(frame.camera.xyz - worldPos.xyz);
  // Glass is seen from either side (a window from inside, an open mesh's far
  // face): shade the side facing the camera.
  if (dot(s.geometricNormal, V) < 0.0) {
    s.geometricNormal = -s.geometricNormal;
    s.shadingNormal = -s.shadingNormal;
    s.coatNormal = -s.coatNormal;
  }
  const BsdfSetup bsdf = setupBsdf(s, V, brdfLut);

  float3 color = shadeDirect(s, worldPos, position.xy);
  color += frame.ambientCount.rgb * s.baseColor * (1.0 - s.transmission);
  const float3 worldRadiance =
      frame.dome.scaleMips.rgb * domeIrradianceAt(s.shadingNormal) / domePi;
  const ProbeRadiance probe = sampleProbe(s, V);
  float3 transmitted = float3(0.0);
  if (s.transmission > 0.0)
    transmitted = transmittedRadiance(s, worldPos.xyz, V, pixel, depth);
  color += evaluateAmbient(bsdf, probe.specular, probe.coat, transmitted, worldRadiance, 1.0);

  FragmentOutput output;
  output.color = float4(color, 1.0);
  output.depth = frame.settings.x != 0.0 ? 1.0 - depth : depth;
  return output;
}

[shader("fragment")]
float4 fragmentDirect(FragmentInput input, float4 position : SV_Position) : SV_Target {
  return float4(
      shadeDirect(surfacePosition(int2(position.xy)), position.xy), 1.0);
}

[shader("fragment")]
FragmentOutput fragmentMain(FragmentInput input, float4 position : SV_Position) {
  const int2 pixel = int2(position.xy);
  float4 worldPos = surfacePosition(pixel);
  FragmentOutput output;
  // Sampled before shade() branches on coverage, for valid derivatives.
  const float3 background = domeBackgroundColor(input.texCoord);
  output.color = shade(input, pixel, worldPos, background);
  output.depth = frame.settings.z;
  if (worldPos.w != 0.0) {
    float depth = gBufferDepth.Load(int3(int2(position.xy), 0));
    // Only the OpenUSD compositor requests forward depth. Native outputs
    // keep the camera depth values and their full floating-point precision.
    output.depth = frame.settings.x != 0.0 ? 1.0 - depth : depth;
  }
  return output;
}
