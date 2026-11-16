#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
layout(set=0,binding=0) uniform sampler2D baseMap;
layout(set=0,binding=1) uniform sampler2D normalMap;
layout(set=0,binding=2) uniform sampler2D emissiveMap;
layout(set=0,binding=3) uniform sampler2D positionMap;
layout(set=0,binding=4) uniform sampler2D aoMap;
layout(set=0,binding=5) uniform sampler2D shadowMap;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 outColor;
void main(){
 ivec2 pixel=ivec2(gl_FragCoord.xy);vec4 position=texelFetch(positionMap,pixel,0);
 if(position.w<.5)discard;
 vec4 base=texelFetch(baseMap,pixel,0),nr=texelFetch(normalMap,pixel,0),em=texelFetch(emissiveMap,pixel,0);
 vec3 N=normalize(nr.xyz),V=normalize(frame.camera.xyz-position.xyz),F0=mix(vec3(.04),base.rgb,em.a),result=vec3(0);
 int lightCount=int(frame.lights[24].x),flags=int(position.w);
 if(lightCount==0)result=base.rgb*((flags&2)!=0?.15+.85*max(dot(N,V),0):1);
 for(int i=0;i<8;++i){
  if(i>=lightCount)break;
  vec4 p=frame.lights[i*3],c=frame.lights[i*3+1],direction=frame.lights[i*3+2];
  if(p.w==2){result+=base.rgb*c.rgb;continue;}
  vec3 delta=p.xyz-position.xyz;float distance2=max(dot(delta,delta),.01);
  vec3 L=p.w==0?normalize(-direction.xyz):normalize(delta),radiance=c.rgb*(p.w==0?1:1/distance2);
  if(p.w==3)radiance*=smoothstep(direction.w,c.w,dot(normalize(direction.xyz),-L));
  float nl=max(dot(N,L),0),nv=max(dot(N,V),.001);if(nl<=0)continue;
  vec3 H=normalize(V+L);float nh=max(dot(N,H),0),vh=max(dot(V,H),0),a=nr.a*nr.a,a2=a*a;
  float d=a2/(3.14159265*pow(nh*nh*(a2-1)+1,2)),k=(nr.a+1)*(nr.a+1)/8;
  float g=nl/(nl*(1-k)+k)*nv/(nv*(1-k)+k);
  vec3 f=F0+(1-F0)*pow(1-vh,5),spec=d*g*f/max(4*nv*nl,.001);
  float shadow=1;
  if(frame.settings.y>.5&&i==int(frame.viewport.w)){
   vec4 q=frame.shadowViewProjection*vec4(position.xyz,1);vec3 s=q.xyz/q.w;
   if(q.w>0&&all(lessThanEqual(abs(s.xy),vec2(1)))&&s.z>=0&&s.z<=1){
    vec2 st=s.xy*.5+.5;float z=texture(shadowMap,st).r;shadow=s.z-.001<=z?1:0;
   }
  }
  result+=((1-f)*(1-em.a)*base.rgb/3.14159265+spec)*radiance*nl*shadow;
 }
 if(frame.settings.x>.5)result*=texelFetch(aoMap,pixel,0).r;
 result+=em.rgb;if((flags&4)!=0)result=vec3(1,.48,.08);
 outColor=vec4(result,base.a);
}
