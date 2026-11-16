#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
layout(location=2) in vec2 uvs[6];
void main(){float a=surface.data[0].a*decodeMap(texture(opacityMap,uvs[5]),5).x;
 if(a<max(surface.data[2].y,.001))discard;}
