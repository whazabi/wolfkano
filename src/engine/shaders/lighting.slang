// Texture bindings
layout(set = 0, binding = 0) Sampler2D gBufferWorldNormal;
layout(set = 0, binding = 1) Sampler2D gBufferSpecular;
layout(set = 0, binding = 2) Sampler2D gBufferBaseColor;
layout(set = 0, binding = 3) Sampler2D<float> gBufferDepth;
layout(set = 0, binding = 4) Sampler2D gBufferPosition;
layout(set = 0, binding = 5) Sampler2D ambientOcclusion;

layout(set = 0, binding = 6) Sampler2DArrayShadow shadowMap;
layout(set = 0, binding = 7) Sampler2D emissive;

#define FRAME_BINDING 8
#include "frame.slang"

// Dome light latlong image, shown behind geometry. Its lighting arrives as
// directional suns and ambient fill.
layout(set = 0, binding = 9) Sampler2D domeBackground;

struct FragmentInput {
  float2 texCoord : TEXCOORD0;
};

// BRDF Functions
// Calculates Fresnel-Schlick approximation.
// Determines how much light is reflected vs refracted based on the view angle.
float3 fresnelSchlick(float cosTheta, float3 F0) {
  return F0 + (1.0 - F0) * pow(1.0 - cosTheta, 5.0);
}

// GGX/Trowbridge-Reitz
// Determines the distribution of microfacets on the surface.
// It models how rough or smooth a surface appears.
float distributionGGX(float NdotH, float roughness) {
  float a = roughness * roughness;
  float a2 = a * a;
  float NdotH2 = NdotH * NdotH;

  float nom = a2;
  float denom = (NdotH2 * (a2 - 1.0) + 1.0);
  denom = 3.14159265359 * denom * denom;

  return nom / denom;
}

// Calculates geometric attenuation.
// It represents the probability that light isn't blocked by microfacets.
float geometrySchlickGGX(float NdotV, float roughness) {
  float r = (roughness + 1.0) * 0.5;
  float r2 = r * r;

  return NdotV / (NdotV * (1.0 - r2) + r2);
}

float geometrySmith(float NdotV, float NdotL, float roughness) {
  float ggx2 = geometrySchlickGGX(NdotV, roughness);
  float ggx1 = geometrySchlickGGX(NdotL, roughness);

  return ggx1 * ggx2;
}

float2 receiverDepthGradient(float4x4 shadowVp, float3 ndc, float3 geometricNormal) {
  float3 axis = abs(geometricNormal.z) < 0.9 ? float3(0, 0, 1) : float3(0, 1, 0);
  float3 tangent = normalize(cross(axis, geometricNormal));
  float3 bitangent = cross(geometricNormal, tangent);
  float4 t = mul(shadowVp, float4(tangent, 0.0));
  float4 b = mul(shadowVp, float4(bitangent, 0.0));
  // These quotient derivatives share a factor of 1/w, which cancels when
  // solving for the change in receiver depth per unit of shadow UV.
  float3 dt = t.xyz - ndc * t.w;
  float3 db = b.xyz - ndc * b.w;
  float determinant = dt.x * db.y - dt.y * db.x;
  if (abs(determinant) <= 1e-5 * length(dt.xy) * length(db.xy)) return float2(0.0);
  return float2(2.0, -2.0) *
         float2(dt.z * db.y - dt.y * db.z, dt.x * db.z - dt.z * db.x) / determinant;
}

float4 pcfWeights(float coordinate, float firstTexel) {
  float4 delta = firstTexel + float4(0, 1, 2, 3) - coordinate;
  // Combine the bilinear weights of the four original sample offsets.
  return 0.25 * (saturate(1.0 - abs(delta + 0.75)) + saturate(1.0 - abs(delta + 0.25)) +
                 saturate(1.0 - abs(delta - 0.25)) + saturate(1.0 - abs(delta - 0.75)));
}

float PCF(float4x4 shadowVp, int layer, float4 worldPos, float3 geometricNormal) {
  if (frame.settings.y == 0.0) return 1.0;
  float4 clip = mul(shadowVp, worldPos);
  if (clip.w <= 0.0) return 1.0;
  float3 ndc = clip.xyz / clip.w;
  if (any(abs(ndc.xy) > 1.0) || ndc.z < 0.0 || ndc.z > 1.0) return 1.0;

  float2 uv = ndc.xy * float2(0.5, -0.5) + 0.5;
  float2 texSize;
  float layers;
  shadowMap.GetDimensions(texSize.x, texSize.y, layers);
  float2 texel = uv * texSize - 0.5;
  float2 first = floor(texel - 0.75);
  float4 weightsX = pcfWeights(texel.x, first.x);
  float4 weightsY = pcfWeights(texel.y, first.y);
  float2 gradient = receiverDepthGradient(shadowVp, ndc, geometricNormal);

  float result = 0.0;
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      float2 tap = (clamp(first + float2(x, y), 0.0, texSize - 1.0) + 0.5) / texSize;
      // Evaluate the receiver plane at the exact depth texel being compared.
      // The remaining bias covers depth rounding rather than surface slope.
      float receiverDepth = saturate(ndc.z + dot(gradient, tap - uv)) + 2.4e-7;
      result += weightsX[x] * weightsY[y] * shadowMap.SampleCmpLevelZero(float3(tap, layer), receiverDepth);
    }
  }
  return result;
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

// UsdLux latlong mapping: +Y is the top row, the image center faces +Z.
// EnvironmentPass.cpp inverts it to place the dome's suns.
float2 latLongUv(float3 direction) {
  static const float pi = 3.14159265359;
  float3 d = normalize(direction);
  float u = (atan2(d.z, d.x) + 0.5 * pi) / (2.0 * pi);
  return float2(u - floor(u), acos(clamp(d.y, -1.0, 1.0)) / pi);
}

float3 toDome(float3 direction) {
  return mul(frame.domeRotation, float4(direction, 0.0)).xyz;
}

float3 domeBackgroundColor(float2 texCoord) {
  // The negative-height viewport maps the top row to clip-space Y = 1.
  float2 ndc = float2(texCoord.x * 2.0 - 1.0, 1.0 - texCoord.y * 2.0);
  // Reversed depth: 1 is the near plane, smaller values are farther away.
  float4 nearPoint = mul(frame.inverseViewProjection, float4(ndc, 1.0, 1.0));
  float4 farPoint = mul(frame.inverseViewProjection, float4(ndc, 0.5, 1.0));
  float3 direction = farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w;
  return domeBackground.SampleLevel(latLongUv(toDome(direction)), 0.0).rgb * frame.dome.rgb;
}

float4 shade(FragmentInput input, float4 worldPos) {
  float3 basecolor = gBufferBaseColor.Sample(input.texCoord).rgb;
  if (worldPos.w == 0.0) {
    if (frame.display.x != 0.0) return float4(domeBackgroundColor(input.texCoord), 1.0);
    return float4(basecolor, 1.0);
  }

  float ao = ambientOcclusion.Sample(input.texCoord).r;
  float3 finalColor = frame.ambientCount.rgb * basecolor + emissive.Sample(input.texCoord).rgb;
  float4 specularData = gBufferSpecular.Sample(input.texCoord);
  float4 normalData = gBufferWorldNormal.Sample(input.texCoord);
  float3 geometricNormal = float3(specularData.ba, normalData.a);
  float3 N = normalize(normalData.xyz);
  float3 V = normalize(frame.camera.xyz - worldPos.xyz);
  float NdotV = saturate(dot(N, V));
  float3 F0 = lerp(float3(0.04), basecolor, specularData.r);
  float roughness = max(specularData.g, 0.04);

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
    float NdotL = saturate(dot(N, L));
    if (NdotL <= 0.0 || attenuation <= 0.0) continue;
    float vis = PCF(light.shadowVp[face], layer + face, worldPos, geometricNormal);
    if (vis <= 0.001) continue;

    float3 H = normalize(V + L);
    float3 F = fresnelSchlick(saturate(dot(V, H)), F0);
    float D = distributionGGX(saturate(dot(N, H)), roughness);
    float G = geometrySmith(NdotV, NdotL, roughness);
    float3 specular = D * G * F / (4.0 * NdotV * NdotL + 0.0001);
    float3 diffuse = (1.0 - F) * basecolor / 3.14159265359;
    finalColor += (diffuse + specular) * light.color.rgb * (NdotL * attenuation * vis);
  }
  return float4(finalColor * ao, 1.0);
}

float3 linearToSrgb(float3 color) {
  float3 c = max(color, 0.0);
  return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

struct FragmentOutput {
  float4 color : SV_Target;
  float depth : SV_Depth;
};

[shader("fragment")]
FragmentOutput fragmentMain(FragmentInput input, float4 position : SV_Position) {
  float4 worldPos = gBufferPosition.Sample(input.texCoord);
  FragmentOutput output;
  output.color = shade(input, worldPos);
  if (frame.display.y != 0.0) output.color.rgb = linearToSrgb(output.color.rgb);
  output.depth = frame.settings.z;
  if (worldPos.w != 0.0) {
    float depth = gBufferDepth.Load(int3(int2(position.xy), 0));
    // Only the OpenUSD compositor requests forward depth. Native outputs
    // keep the camera depth values and their full floating-point precision.
    output.depth = frame.settings.x != 0.0 ? 1.0 - depth : depth;
  }
  return output;
}
