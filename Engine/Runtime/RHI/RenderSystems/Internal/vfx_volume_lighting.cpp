// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_volume_lighting.h"
#include <algorithm>
#include <cmath>
namespace AE::Render {
float VfxVolumeChordOpticalDepth(float radialSquared,float density) noexcept {
    if (!std::isfinite(radialSquared)||!std::isfinite(density)) return 0.F;
    const float h=std::sqrt(std::clamp(1.F-radialSquared,0.F,1.F));
    return std::clamp(density,0.F,8.F)*h*h*h;
}
float VfxVolumeTransmittance(float opticalDepth) noexcept {
    return std::isfinite(opticalDepth)?std::exp(-std::clamp(opticalDepth,0.F,80.F)):1.F;
}
float VfxVolumeKeyFraction(float fill,float key) noexcept {
    if(!std::isfinite(fill)||!std::isfinite(key))return 0.F;
    const float total=std::clamp(fill+key,0.03F,4.F);
    return std::clamp((total-std::clamp(fill,0.03F,4.F))/total,0.F,1.F);
}
namespace {
bool ReplaceUnique(std::string& source,std::string_view needle,std::string_view replacement) {
    const auto at=source.find(needle);
    if(at==std::string::npos||source.find(needle,at+needle.size())!=std::string::npos)return false;
    source.replace(at,needle.size(),replacement);return true;
}
}
std::string BuildVfxVolumeFragment(std::string_view fragmentSource) {
    if(fragmentSource.find("EvaluateLocalVolume(")!=std::string_view::npos)return {};
    std::string source(fragmentSource);
    static constexpr std::string_view kVertex=R"GLSL(out float vFrame;
flat out vec3 vVolumeKeyFraction;
flat out vec4 vVolumeKeyPositionType;
flat out vec3 vVolumeKeyDirection;
uniform int uVolumeKeyType;
uniform vec3 uVolumeKeyPosition;
uniform vec3 uVolumeKeyDirection;
#ifndef AE_VFX_VERTEX_FALLBACK
layout(std430,binding=1) readonly buffer VfxVolumeData {vec4 volumeData[];};
uniform int uVolumeGpuKey;
#endif
)GLSL";
    if(!ReplaceUnique(source,"out float vFrame;",kVertex) ||
       !ReplaceUnique(source,"vFrame = aFrame.x;",R"GLSL(vFrame = aFrame.x;
    uint packedFraction=uint(aFrame.y);
    vVolumeKeyFraction=vec3(packedFraction&255u,(packedFraction>>8u)&255u,(packedFraction>>16u)&255u)/255.0;
    vVolumeKeyPositionType=vec4(uVolumeKeyPosition,float(uVolumeKeyType));
    vVolumeKeyDirection=uVolumeKeyDirection;
)GLSL") ||
       !ReplaceUnique(source,"vFrame = frame;",R"GLSL(vFrame = frame;
    vVolumeKeyFraction=volumeData[instanceIndex+(uVolumeGpuKey!=0?2:0)].xyz;
    vVolumeKeyPositionType=uVolumeGpuKey!=0?volumeData[0]:vec4(uVolumeKeyPosition,float(uVolumeKeyType));
    vVolumeKeyDirection=uVolumeGpuKey!=0?volumeData[1].xyz:uVolumeKeyDirection;
)GLSL"))return {};
    static constexpr std::string_view kTransport=R"GLSL(out vec4 FragColor;
uniform int uVolumeSteps;
uniform float uVolumeDensity;
uniform float uVolumeAnisotropy;
uniform float uVolumeShadowStrength;
flat in vec3 vVolumeKeyFraction;
flat in vec4 vVolumeKeyPositionType; // 0 none, 1 directional, 2 local
flat in vec3 vVolumeKeyDirection;
uniform vec3 uVolumeShadowDirection;
uniform vec3 uVolumeCameraForward;
uniform int uVolumeShadowCount;
uniform mat4 uVolumeShadowMatrix0;
uniform mat4 uVolumeShadowMatrix1;
uniform mat4 uVolumeShadowMatrix2;
uniform vec3 uVolumeShadowSplits;
uniform sampler2D uVolumeShadow0;
uniform sampler2D uVolumeShadow1;
uniform sampler2D uVolumeShadow2;
uniform float uVolumeShadowBias;
uniform float uVolumeShadowOpacity;
float VolumeMapVisibility(int cascade,vec3 p) {
    vec4 clip=cascade==0?uVolumeShadowMatrix0*vec4(p,1.0):
        cascade==1?uVolumeShadowMatrix1*vec4(p,1.0):uVolumeShadowMatrix2*vec4(p,1.0);
    if(abs(clip.w)<1e-6)return 1.0;
    vec3 q=clip.xyz/clip.w;
    q.xy=q.xy*0.5+0.5;
    q.z=(uDepthNdcScale>0.5&&uDepthNdcScale<1.5)?q.z:q.z*0.5+0.5;
    if(any(lessThanEqual(q,vec3(0.0)))||any(greaterThanEqual(q,vec3(1.0))))return 1.0;
    float d=cascade==0?texture(uVolumeShadow0,q.xy).r:
        cascade==1?texture(uVolumeShadow1,q.xy).r:texture(uVolumeShadow2,q.xy).r;
    return 1.0-uVolumeShadowOpacity*step(d+max(uVolumeShadowBias,0.00008),q.z);
}
float VolumeSceneVisibility(vec3 p) {
    int count=clamp(uVolumeShadowCount,0,3);
    if(count==0||dot(vVolumeKeyDirection,uVolumeShadowDirection)<=0.999)return 1.0;
    float depth=max(dot(p-uCameraPosition,uVolumeCameraForward),0.0);
    int idx=count-1;
    if(depth>uVolumeShadowSplits[idx])return 1.0;
    for(int j=0;j<2;++j)if(j<count&&depth<=uVolumeShadowSplits[j]){idx=j;break;}
    float shadow=VolumeMapVisibility(idx,p);
    float nearDepth=idx==0?0.0:uVolumeShadowSplits[idx-1];
    float farDepth=uVolumeShadowSplits[idx];
    float fade=smoothstep(farDepth-max(0.1,(farDepth-nearDepth)*0.08),farDepth,depth);
    return mix(shadow,idx+1<count?VolumeMapVisibility(idx+1,p):1.0,fade);
}
vec2 EvaluateLocalVolume(float authoredAlpha) {
    // The derivatives recover the original quad's world-space tangent frame
    // even when a CPU fallback vertex buffer is used. Work in normalized
    // ellipsoid units, but sample the real opaque shadow map in world space.
    vec2 du=dFdx(vCornerUv), dv=dFdy(vCornerUv);
    vec3 wx=dFdx(vWorldPosition), wy=dFdy(vWorldPosition);
    float det=du.x*dv.y-du.y*dv.x;
    if(abs(det)<1e-10||uVolumeSteps<=0)return vec2(authoredAlpha,1.0);
    vec3 U=(wx*dv.y-wy*du.y)/det;
    vec3 V=(wy*du.x-wx*dv.x)/det;
    float lenU=length(U),lenV=length(V);
    if(min(lenU,lenV)<1e-6)return vec2(authoredAlpha,1.0);
    U/=lenU;V/=lenV;
    vec3 N=normalize(cross(U,V));
    if(dot(N,uCameraPosition-vWorldPosition)<0.0)N=-N;
    vec2 q=vCornerUv*2.0-1.0;
    float r2=dot(q,q);
    if(r2>=1.0)return vec2(0.0,1.0);
    float h=sqrt(max(0.0,1.0-r2));
    float radius=min(lenU,lenV)*0.5;
    int count=clamp(uVolumeSteps,1,8);
    float ds=2.0*h/float(count);
    float sigma=-log(max(1.0-clamp(authoredAlpha,0.0,0.9999),0.0001))*
        clamp(uVolumeDensity,0.0,8.0)*0.75;
    float T=1.0, S=0.0;
    for(int i=0;i<8;++i) {
        if(i>=count)break;
        float z=h-(float(i)+0.5)*ds;
        vec3 p=vec3(q,z);
        float rho=max(0.0,1.0-dot(p,p));
        float absorbed=1.0-exp(-sigma*rho*ds);
        vec3 world=vWorldPosition+N*(z*radius);
        float lighting=1.0;
        int keyType=int(vVolumeKeyPositionType.w);
        if(keyType!=0) {
            vec3 toLight=keyType==1 ? -vVolumeKeyDirection : vVolumeKeyPositionType.xyz-world;
            if(dot(toLight,toLight)>1e-10) {
                toLight=normalize(toLight);
                vec3 L=normalize(vec3(dot(U,toLight),dot(V,toLight),dot(N,toLight)));
                float pd=dot(p,L);
                float path=max(0.0,sqrt(max(0.0,pd*pd+1.0-dot(p,p)))-pd);
                // Analytic integral of (1-|p+tL|^2) until the ellipsoid surface.
                float lightTau=sigma*max(0.0,rho*path-pd*path*path-path*path*path/3.0);
                float g=clamp(uVolumeAnisotropy,-0.8,0.8);
                float phase=(1.0-g*g)/pow(max(0.2,1.0+g*g+2.0*g*dot(N,toLight)),1.5);
                float visibility=keyType==1?VolumeSceneVisibility(world):1.0;
                float received=exp(-lightTau)*visibility*clamp(phase,0.2,2.5);
                lighting=mix(1.0,0.22+1.18*received,clamp(uVolumeShadowStrength,0.0,1.0));
            }
        }
        S+=T*absorbed*lighting;
        T*=1.0-absorbed;
    }
    float opacity=clamp(1.0-T,0.0,1.0);
    return vec2(opacity,opacity>1e-5?clamp(S/opacity,0.15,2.5):1.0);
}
)GLSL";
    if(!ReplaceUnique(source,"out vec4 FragColor;",kTransport)||
       !ReplaceUnique(source,"float alpha = clamp(base.a, 0.0, 1.0);",R"GLSL(float alpha = clamp(base.a, 0.0, 1.0);
    vec2 volume=EvaluateLocalVolume(alpha);
    alpha=volume.x;
    base.rgb*=vec3(1.0)+clamp(vVolumeKeyFraction,vec3(0),vec3(1))*(volume.y-1.0);
)GLSL"))return {};
    return source;
}
} // namespace AE::Render
