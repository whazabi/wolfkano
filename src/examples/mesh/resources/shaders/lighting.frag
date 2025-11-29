#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require

layout(set = 0, binding = 0) uniform sampler2D gBufferWorldNormal;
layout(set = 0, binding = 1) uniform sampler2D gBufferSpecular;
layout(set = 0, binding = 2) uniform sampler2D gBufferBaseColor;
layout(set = 0, binding = 3) uniform sampler2D gBufferDepth;
layout(set = 0, binding = 4) uniform sampler2D gBufferPosition;
layout(set = 0, binding = 5) uniform sampler2D ambientOcclusion;

// #define USESAMPLERFORSHADOW // To Enable it, enable also in LightingPass.cpp

#if defined(USESAMPLERFORSHADOW)
layout(set = 0, binding = 6) uniform sampler2D shadowMap;
#else
layout(set = 0, binding = 6) uniform sampler2DShadow shadowMap;
#endif

layout(set = 1, binding = 0) uniform Transforms {
  mat4 viewProj;
  mat4 viewProjInv;
  mat4 viewInv;
}
cameraData;

layout(set = 1, binding = 1) uniform Lights {
  vec4 pos;
  vec4 dir;
  vec4 color;
  vec4 ambientColor;  // environment light color
  mat4 VP;
  float innerConeAngle;
  float outerConeAngle;
}
lightData;

layout(location = 0) in vec2 fragTexCoord;

layout(location = 0) out vec4 outColor;

#include "brdf.glsl"

vec3 generateWorldPositionFromDepth(vec2 texturePos, float depth) {
  texturePos.y = 1.0f - texturePos.y;
  vec4 ndc = vec4((texturePos * 2.0) - 1.0, depth, 1.0);
  vec4 worldPosition = cameraData.viewProjInv * ndc;
  worldPosition /= worldPosition.w;
  return worldPosition.xyz;
}

const float nearDistance = 10.0f;
const float farDistance = 4000.0f;

float calculateLinearDepth(float depth) {
  return (2.0 * nearDistance) /
         (farDistance + nearDistance - depth * (farDistance - nearDistance));
}

float computeShadow(vec4 clipSpaceCoordWrtLight) {
  vec3 ndcCoordWrtLight = clipSpaceCoordWrtLight.xyz / clipSpaceCoordWrtLight.w;

  vec3 zeroToOneCoordWrtLight = ndcCoordWrtLight;

  // z in vulkan is already in 0 to 1 space
  zeroToOneCoordWrtLight.xy = (zeroToOneCoordWrtLight.xy + 1.0) / 2.0;

  // y needs to be inverted in vulkan
  zeroToOneCoordWrtLight.y = 1.0 - zeroToOneCoordWrtLight.y;

  const float depthBias = 0.00000005;
  zeroToOneCoordWrtLight.z = zeroToOneCoordWrtLight.z - depthBias;

#if defined(USESAMPLERFORSHADOW)
  float depthFromShadowMap = texture(shadowMap, zeroToOneCoordWrtLight.xy).x;
  return step(zeroToOneCoordWrtLight.z, depthFromShadowMap);
#else
  return texture(shadowMap,
                 zeroToOneCoordWrtLight);  // if using sampler2DShadow
#endif
}

float PCF(vec4 clipSpaceCoordWrtLight) {
  // Check if fragment is within light's viewing frustum first
  vec3 ndcCoord = clipSpaceCoordWrtLight.xyz / clipSpaceCoordWrtLight.w;
  
  // If outside the light's frustum, no shadow
  if (ndcCoord.x < -1.0 || ndcCoord.x > 1.0 || 
      ndcCoord.y < -1.0 || ndcCoord.y > 1.0 || 
      ndcCoord.z < 0.0 || ndcCoord.z > 1.0 ||
      clipSpaceCoordWrtLight.w <= 0.0) {
    return 1.0; // No shadow - fully lit
  }

  vec2 texCoord = ndcCoord.xy;
  texCoord = texCoord * .5 + .5;
  texCoord.y = 1.0 - texCoord.y;

  vec2 texSize = textureSize(shadowMap, 0);

  float result = 0.0;
  vec2 offset = (1.0 / texSize) * clipSpaceCoordWrtLight.w;

  for (float i = -1.5; i <= 1.5; i += 1.0) {
    for (float j = -1.5; j <= 1.5; j += 1.0) {
      result += computeShadow(clipSpaceCoordWrtLight +
                              vec4(vec2(i, j) * offset, 0.0, 0.0));
    }
  }
  return result / 16.0;
}

void main() {
  // float depth = texture(gBufferDepth, fragTexCoord).r;
  vec4 worldPos = texture(gBufferPosition, fragTexCoord);

  vec3 basecolor = texture(gBufferBaseColor, fragTexCoord).rgb;

  if (worldPos.x == 0.0 && worldPos.y == 0.0 && worldPos.z == 0.0 &&
      worldPos.w == 0.0) {
    outColor = vec4(basecolor, 1.0);
    return;
  }

  vec2 gbufferSpecularData = texture(gBufferSpecular, fragTexCoord).rg;
  float metallic = gbufferSpecularData.r;
  float roughness = gbufferSpecularData.g;
  vec4 gbufferNormalData = texture(gBufferWorldNormal, fragTexCoord);
  vec3 N = normalize(gbufferNormalData.xyz);

  vec3 camPos = cameraData.viewInv[3].xyz;
  vec3 V = normalize(camPos - worldPos.xyz);

  vec3 F0 = vec3(0.04);
  F0 = mix(F0, basecolor, metallic);
  vec3 L = normalize(lightData.pos.xyz - worldPos.xyz);
  float NdotL = max(dot(N, L), 0.0);

  vec3 H = normalize(V + L);
  float NdotH = max(dot(N, H), 0.0);
  float NdotV = max(dot(N, V), 0.0);
  float VdotH = max(dot(H, V), 0.0);

  vec3 F = fresnelSchlick(VdotH, F0);
  float D = distributionGGX(NdotH, roughness);
  float G = geometrySmith(NdotV, NdotL, roughness);

  vec3 specular = D * G * F / (4.0 * NdotV * NdotL + 0.0001);

  vec3 kD = vec3(1.0) - F;

  vec3 diffuse = kD * basecolor / 3.14159265359;

  vec3 ambient = lightData.ambientColor.rgb * basecolor;

  // // Spotlight calculations
  vec3 lightToFragment = lightData.pos.xyz - worldPos.xyz;
  vec3 lightDirection = normalize(-lightData.dir.xyz);  // This should be the spotlight's facing direction
  float distanceToLight = length(lightToFragment) * 0.001;
  float attenuation = 1.0 / (distanceToLight * distanceToLight+0.0001);
  vec3 lightDir = normalize(lightToFragment);
  float cosTheta = dot(lightDirection, -lightDir);  // Check angle between light ray and spotlight direction
  float spotAttenuation =
      smoothstep(lightData.innerConeAngle, lightData.outerConeAngle, cosTheta);
  vec3 lightIntensity= spotAttenuation * attenuation * lightData.color.rgb;


  // Final light contribution

  vec3 finalColor = (NdotL * (lightIntensity) * (diffuse + specular)) + ambient;

  float ao = texture(ambientOcclusion, fragTexCoord).r;
  finalColor *= ao;

  outColor = vec4(finalColor, 1.0);

  vec4 clipSpaceCoordWrtLight = lightData.VP * vec4(worldPos.xyz, 1.0f);
  float vis = PCF(clipSpaceCoordWrtLight);

  if (vis <= .001) {
    vis = .3;
  }

  outColor.xyz *= vis;
}