layout(set=0,binding=0) uniform sampler2D baseMap;
layout(set=0,binding=1) uniform sampler2D roughMap;
layout(set=0,binding=2) uniform sampler2D metalMap;
layout(set=0,binding=3) uniform sampler2D normalMap;
layout(set=0,binding=4) uniform sampler2D emissiveMap;
layout(set=0,binding=5) uniform sampler2D opacityMap;
layout(std140,set=0,binding=6) uniform Parameters { vec4 data[58]; } surface;
layout(push_constant) uniform Constants { mat4 vp; vec4 camera; float selected; int objectId; int instanceId; float padding; } constants;
vec4 decodeMap(vec4 sampleValue,int slot) {
 vec4 v=sampleValue*surface.data[3+slot]+surface.data[9+slot];
 int c=int(surface.data[15+slot].x); return c>=0?vec4(v[c]):v;
}
