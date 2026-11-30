// Dome light helpers shared by environment.slang and lighting.slang.
static const float domePi = 3.14159265359;

// Direction through a cube face texel, following the Vulkan cube face
// orientation. uv is in [0, 1] across the face.
float3 cubeDirection(uint face, float2 uv) {
  float2 c = uv * 2.0 - 1.0;
  switch (face) {
    case 0: return float3(1.0, -c.y, -c.x);
    case 1: return float3(-1.0, -c.y, c.x);
    case 2: return float3(c.x, 1.0, c.y);
    case 3: return float3(c.x, -1.0, -c.y);
    case 4: return float3(c.x, -c.y, 1.0);
    default: return float3(-c.x, -c.y, -1.0);
  }
}

// UsdLux latlong mapping: +Y is the top row, the image center faces +Z.
// EnvironmentPass.cpp inverts it to place the dome's suns.
float2 latLongUv(float3 direction) {
  float3 d = normalize(direction);
  float u = (atan2(d.z, d.x) + 0.5 * domePi) / (2.0 * domePi);
  return float2(u - floor(u), acos(clamp(d.y, -1.0, 1.0)) / domePi);
}

// Real spherical harmonics basis through band two, matching EnvironmentPass.cpp.
void shBasis(float3 d, out float basis[9]) {
  basis[0] = 0.282095;
  basis[1] = 0.488603 * d.y;
  basis[2] = 0.488603 * d.z;
  basis[3] = 0.488603 * d.x;
  basis[4] = 1.092548 * d.x * d.y;
  basis[5] = 1.092548 * d.y * d.z;
  basis[6] = 0.315392 * (3.0 * d.z * d.z - 1.0);
  basis[7] = 1.092548 * d.x * d.z;
  basis[8] = 0.546274 * (d.x * d.x - d.y * d.y);
}
