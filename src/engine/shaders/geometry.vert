#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv0;
layout(location=3) in vec2 uv1;
layout(location=4) in vec2 uv2;
layout(location=5) in vec2 uv3;
layout(location=6) in vec2 uv4;
layout(location=7) in vec2 uv5;
layout(location=0) out vec3 worldPosition;
layout(location=1) out vec3 worldNormal;
layout(location=2) out vec2 uvs[6];
void main(){
 mat4 model=mat4(surface.data[51],surface.data[52],surface.data[53],surface.data[54]);
 mat3 normals=mat3(surface.data[55].xyz,surface.data[56].xyz,surface.data[57].xyz);
 worldPosition=(model*vec4(position,1)).xyz; worldNormal=normals*normal;
 uvs=vec2[6](uv0,uv1,uv2,uv3,uv4,uv5);
 gl_Position=constants.vp*vec4(worldPosition,1);
}
