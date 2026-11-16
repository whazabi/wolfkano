#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
layout(location=0) in vec3 worldPosition;
layout(location=1) in vec3 worldNormal;
layout(location=2) in vec2 uvs[6];
layout(location=0) out vec4 baseColor;
layout(location=1) out vec4 normalRoughness;
layout(location=2) out vec4 emissiveMetallic;
layout(location=3) out vec4 positionFlags;
layout(location=4) out int primId;
layout(location=5) out int instanceId;
void main(){
 vec4 t0=decodeMap(texture(baseMap,uvs[0]),0);
 float alpha=clamp(surface.data[0].a*decodeMap(texture(opacityMap,uvs[5]),5).x,0,1);
 if(alpha<max(surface.data[2].y,.001))discard;
 if(surface.data[2].y>0)alpha=1;
 vec3 N=normalize(worldNormal),V=normalize(constants.camera.xyz-worldPosition);
 if(dot(N,V)<0)N=-N;
 if(surface.data[18].y>.5){
  vec3 q1=dFdx(worldPosition),q2=dFdy(worldPosition);vec2 s1=dFdx(uvs[3]),s2=dFdy(uvs[3]);
  float det=s1.x*s2.y-s1.y*s2.x;
  if(abs(det)>1e-8){vec3 T=normalize((q1*s2.y-q2*s1.y)/det);T=normalize(T-N*dot(N,T));
   vec3 B=cross(N,T)*sign(det);N=normalize(mat3(T,B,N)*normalize(decodeMap(texture(normalMap,uvs[3]),3).xyz));}
 }
 baseColor=vec4(surface.data[0].rgb*t0.rgb,alpha);
 normalRoughness=vec4(N,clamp(surface.data[1].a*decodeMap(texture(roughMap,uvs[1]),1).x,.04,1));
 emissiveMetallic=vec4(surface.data[1].rgb*decodeMap(texture(emissiveMap,uvs[4]),4).rgb,
  clamp(surface.data[2].x*decodeMap(texture(metalMap,uvs[2]),2).x,0,1));
 positionFlags=vec4(worldPosition,(surface.data[2].z>.5?2:1)+(constants.selected>.5?4:0));
 primId=constants.objectId;instanceId=constants.instanceId;
}
