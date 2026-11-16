layout(std140,set=0,binding=7) uniform Frame {
  mat4 viewProjection, inverseViewProjection, shadowViewProjection;
  vec4 camera;
  vec4 lights[25];
  vec4 viewport; // width, height, draw count, shadow light index (-1 disabled)
  vec4 settings; // SSAO, shadows
} frame;
