// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_arc_geometry.h"
#include <algorithm>
#include <array>
#include <cmath>
#include "vector3.h"
#include "quaternion.h"
namespace AE::Render {
namespace {
constexpr float pi=3.14159265358979323846F;
float FiniteClamp(float v,float lo,float hi) noexcept {return std::isfinite(v)?std::clamp(v,lo,hi):lo;}
}
void AppendVfxArcGeometry(const VfxArcGeometryDesc& d,std::vector<VfxSpriteFallbackVertex>& out) {
    if(!Math::IsFinite(d.center)||!Math::IsFinite(d.axis)||!Math::IsFinite(d.tint)||!Math::IsFinite(d.coreTint)||
        Math::LengthSquared(d.axis)<=1e-8F||!std::isfinite(d.radius)||!std::isfinite(d.width)||!std::isfinite(d.alpha)||
        d.radius<=0||d.width<=0||d.alpha<=0||!std::isfinite(d.arcDegrees)||d.arcDegrees==0) return;
    const auto axis=Math::Normalize(d.axis);
    const auto ref=std::abs(axis.y)<0.9F?Math::Vector3{0,1,0}:Math::Vector3{1,0,0};
    Math::Quaternion frame{};
    if (!Math::TryNormalize(d.frameRotation, frame)) return;
    const auto localRight = Math::Normalize(Math::Cross(ref,axis));
    const auto localUp = Math::Cross(axis,localRight);
    const auto right = Math::RotateVector(frame,localRight);
    const auto up = Math::RotateVector(frame,localUp);
    const float radius=std::min(d.radius,30.0F),width=std::min({d.width,6.0F,1.9F*radius});
    const float span=FiniteClamp(std::abs(d.arcDegrees),0.0F,360.0F)*pi/180.F;
    const float sign=d.arcDegrees<0?-1.F:1.F;
    const bool closed=span>=2*pi-1e-5F;
    const float rotation=std::remainder(FiniteClamp(d.rotationDegrees,-1000000,1000000),360.F)*pi/180.F;
    const float noise=FiniteClamp(d.noise,0,1),phase=std::remainder(FiniteClamp(d.noisePhase,-1000000,1000000),2*pi);
    const int segments=std::clamp(static_cast<int>(std::ceil(std::clamp(d.segments,8,96)*span/(2*pi))),2,96);
    constexpr std::array<float,5> bands{-1.F,-0.35F,0.F,0.35F,1.F};
    constexpr std::array<float,5> opacity{0.F,0.55F,1.F,0.55F,0.F};
    constexpr std::array<float,5> core{0.F,0.25F,1.F,0.25F,0.F};
    const auto make=[&](int segment,std::size_t band){
        const float t=static_cast<float>(segment)/segments;
        // Integer harmonics and a matching closed endpoint give an exact continuous seam.
        const float theta=rotation+sign*span*(closed&&segment==segments?0.F:t);
        const auto radial=right*std::cos(theta)+up*std::sin(theta);
        const float flutter=std::sin(7*theta+phase)*0.45F+std::sin(13*theta-1.7F*phase)*0.3F+std::sin(19*theta+2.1F*phase)*0.25F;
        const float edge=std::sin(11*theta-1.3F*phase)*0.5F+std::cos(23*theta+phase)*0.5F;
        const float r=std::max(0.01F,radius+width*noise*flutter*0.38F+bands[band]*width*0.5F*(1.F+noise*edge*0.65F));
        const float endFade=closed?1.F:std::clamp(std::sin(pi*t)*5.F,0.F,1.F);
        const float flicker=1.F+noise*flutter*0.22F;
        const float coreWeight=core[band];
        const auto tint=d.tint*(1.F-coreWeight)+d.coreTint*coreWeight;
        VfxSpriteFallbackVertex v{};v.position=d.center+radial*r;v.uv={t,(bands[band]+1.F)*0.5F};
        v.red=FiniteClamp(tint.x*flicker,0,8);v.green=FiniteClamp(tint.y*flicker,0,8);v.blue=FiniteClamp(tint.z*flicker,0,8);
        v.alpha=FiniteClamp(d.alpha*opacity[band]*endFade*flicker,0,1);return v;
    };
    for(int i=0;i<segments;++i) for(std::size_t j=0;j+1<bands.size();++j) {
        auto a=make(i,j),b=make(i,j+1),c=make(i+1,j+1),e=make(i+1,j);
        out.push_back(a);out.push_back(b);out.push_back(c);out.push_back(a);out.push_back(c);out.push_back(e);
    }
}
void AppendVfxBeamGeometry(const VfxArcGeometryDesc& d,std::vector<VfxSpriteFallbackVertex>& out) {
    if (!Math::IsFinite(d.center) || !Math::IsFinite(d.axis) || !Math::IsFinite(d.tint) ||
        !Math::IsFinite(d.coreTint) || Math::LengthSquared(d.axis) <= 1e-8F ||
        !std::isfinite(d.radius) || !std::isfinite(d.width) || !std::isfinite(d.alpha) ||
        d.radius <= 0.F || d.width <= 0.F || d.alpha <= 0.F) return;
    Math::Quaternion frame{};
    if (!Math::TryNormalize(d.frameRotation,frame)) return;
    const auto localAxis=Math::Normalize(d.axis);
    const auto ref=std::abs(localAxis.y)<0.9F?Math::Vector3{0,1,0}:Math::Vector3{1,0,0};
    const auto localRight=Math::Normalize(Math::Cross(ref,localAxis));
    const auto axis=Math::RotateVector(frame,localAxis);
    const auto right=Math::RotateVector(frame,localRight);
    const auto up=Math::Cross(axis,right);
    const float length=std::min(d.radius,30.F),width=std::min(d.width,6.F);
    const float noise=FiniteClamp(d.noise,0,1);
    const float phase=std::remainder(FiniteClamp(d.noisePhase,-1000000,1000000),2*pi);
    const float rotation=std::remainder(FiniteClamp(d.rotationDegrees,-1000000,1000000),360.F)*pi/180.F;
    const int segments=std::clamp(d.segments,8,96);
    constexpr std::array<float,5> bands{-1.F,-0.25F,0.F,0.25F,1.F};
    constexpr std::array<float,5> opacity{0.F,0.42F,1.F,0.42F,0.F};
    constexpr std::array<float,5> core{0.F,0.35F,1.F,0.35F,0.F};
    // Three crossed feathered strips have no camera-facing singularity. The
    // core is shared, so normalize each strip's opacity to avoid triple energy.
    for (int strip=0;strip<3;++strip) {
        const float angle=rotation+static_cast<float>(strip)*pi/3.F;
        const auto side=right*std::cos(angle)+up*std::sin(angle);
        const auto make=[&](int i,std::size_t b) {
            const float t=static_cast<float>(i)/segments, taper=std::sin(pi*t);
            const float wobble=0.6F*std::sin(t*27.F-phase)+0.4F*std::sin(t*59.F+phase*1.7F);
            const float drift=std::sin(t*21.F+phase)*taper;
            const auto center=d.center+axis*(length*t)+right*(width*noise*drift*0.17F)+
                up*(width*noise*taper*wobble*0.14F);
            const float halfWidth=width*0.5F*(0.08F+0.92F*std::pow(std::max(0.F,taper),0.38F))*
                (1.F+noise*wobble*0.38F);
            const float endFade=std::clamp(std::min(t,1.F-t)*18.F,0.F,1.F);
            const auto tint=d.tint*(1.F-core[b])+d.coreTint*core[b];
            VfxSpriteFallbackVertex v{};v.position=center+side*(halfWidth*bands[b]);
            v.uv={t,(bands[b]+1.F)*0.5F};
            const float flicker=1.F+noise*wobble*0.18F;
            v.red=FiniteClamp(tint.x*flicker,0,8);v.green=FiniteClamp(tint.y*flicker,0,8);v.blue=FiniteClamp(tint.z*flicker,0,8);
            v.alpha=FiniteClamp(d.alpha*opacity[b]*endFade*flicker*0.56F,0,1);
            return v;
        };
        for(int i=0;i<segments;++i) for(std::size_t j=0;j+1<bands.size();++j) {
            auto a=make(i,j),b=make(i,j+1),c=make(i+1,j+1),e=make(i+1,j);
            out.insert(out.end(),{a,b,c,a,c,e});
        }
    }
}
} // namespace AE::Render
