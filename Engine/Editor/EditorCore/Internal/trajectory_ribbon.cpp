// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "trajectory_ribbon.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>

namespace AE::Editor {
namespace {

using Vec3=Math::Vector3;
using Kind = AE::Scene::SwingFloorKind;
constexpr Vec3 kPast{.24F,.24F,.25F};
constexpr Vec3 kPastEdge{.68F,.66F,.62F};
constexpr Vec3 kInk{.035F,.035F,.037F};
constexpr Vec3 kIvory{.99F,.96F,.88F};
constexpr Vec3 kBlocked{1.F,.64F,.27F};
constexpr float kHalfStroke=.006F, kLift=.018F, kMaxStep=.19F, kMinimumSlopeNormal=.62F;

Vec3 Point(AE::Math::Vector3 point) { return {point.x,point.y,point.z}; }
bool Finite(Vec3 p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
std::optional<TrajectoryFloorHit> Floor(const TrajectoryFloorProbe& probe,Vec3 at) {
    if (!Finite(at)) return std::nullopt;
    auto hit=probe(at);
    if (!hit || !Finite(hit->point) || !Finite(hit->normal) || hit->normal.y<kMinimumSlopeNormal) return std::nullopt;
    hit->point=hit->point+hit->normal*kLift;
    return hit;
}
void Triangle(std::vector<TrajectoryRibbonTriangle>& mesh,Vec3 a,Vec3 b,Vec3 c,Vec3 color) {
    mesh.push_back({a,b,c,color});
}

struct CrossSection { Vec3 left,right; };
std::optional<CrossSection> Section(const TrajectoryFloorProbe& probe,Vec3 p,Vec3 tangent,float halfWidth) {
    const Vec3 normal{-tangent.z,0,tangent.x};
    if (Math::LengthSquared(normal)<1e-8F) return std::nullopt;
    const Vec3 sideways=Math::Normalize(normal)*halfWidth;
    const auto a=Floor(probe,p+sideways),b=Floor(probe,p-sideways);
    if (!a || !b || std::abs(a->point.y-b->point.y)>kMaxStep) return std::nullopt;
    return CrossSection{a->point,b->point};
}

Vec3 Curve(Vec3 a,Vec3 b,Vec3 c,Vec3 d,float t) {
    const auto u=(b*2.F+(c-a)*t+(a*2.F-b*5.F+c*4.F-d)*(t*t)+(b*3.F-a-c*3.F+d)*(t*t*t))*.5F;
    const auto bound=[](float f,float x,float y) { return std::clamp(f,std::min(x,y),std::max(x,y)); };
    return {bound(u.x,b.x,c.x),bound(u.y,b.y,c.y),bound(u.z,b.z,c.z)};
}

void Quad(std::vector<TrajectoryRibbonTriangle>& mesh,Vec3 a,Vec3 b,Vec3 c,Vec3 d,Vec3 tint) {
    Triangle(mesh,a,b,c,tint);
    Triangle(mesh,a,c,d,tint);
}

void Strip(std::span<const Vec3> points,std::span<const Kind> kinds,Vec3 core,Vec3 edge,float edgeWidth,
           const TrajectoryFloorProbe& probe,std::vector<TrajectoryRibbonTriangle>& mesh) {
    std::optional<CrossSection> previous;
    for (std::size_t i=1;i<points.size();++i) {
        const auto canDraw=[](Kind kind) { return kind!=Kind::NoFloor && kind!=Kind::Blocked; };
        if (!kinds.empty() && (!canDraw(kinds[i-1]) || (i>1 && !canDraw(kinds[i-2])))) {
            previous.reset();
            continue;
        }
        const auto a=points[i>1 ? i-2 : i-1],b=points[i-1],c=points[i],d=points[std::min(i+1,points.size()-1)];
        if (!Finite(a) || !Finite(b) || !Finite(c) || !Finite(d)) { previous.reset(); continue; }
        const float length=std::hypot(c.x-b.x,c.z-b.z);
        if (length<.002F) continue;
        const int steps=static_cast<int>(std::clamp(std::ceil(length/.10F),1.F,14.F));
        const auto sample=[&](float t) { return Curve(a,b,c,d,t); };
        const float halfWidth=kHalfStroke;
        const float fraction=edgeWidth/(2.F*halfWidth);
        const auto inner=[&](const CrossSection& rail) {
            return CrossSection{rail.left+(rail.right-rail.left)*fraction,
                                rail.right+(rail.left-rail.right)*fraction};
        };
        for (int j=0;j<=steps;++j) {
            const float t=static_cast<float>(j)/static_cast<float>(steps);
            const auto tangent=sample(std::min(1.F,t+.015F))-sample(std::max(0.F,t-.015F));
            const auto section=Section(probe,sample(t),tangent,halfWidth);
            if (previous && section && std::abs(previous->left.y-section->left.y)<=kMaxStep &&
                std::abs(previous->right.y-section->right.y)<=kMaxStep) {
                const auto near=inner(*previous),far=inner(*section);
                Quad(mesh,previous->left,near.left,far.left,section->left,edge);
                Quad(mesh,near.left,near.right,far.right,far.left,core);
                Quad(mesh,near.right,previous->right,section->right,far.right,edge);
            }
            previous=section;
        }
    }
}

Vec3 OnPlane(const TrajectoryFloorHit& hit,float x,float z) {
    return hit.point+Vec3{x,-(hit.normal.x*x+hit.normal.z*z)/hit.normal.y,z};
}

void Ring(const TrajectoryFloorHit& hit,float outer,float inner,Vec3 tint,std::vector<TrajectoryRibbonTriangle>& mesh) {
    const auto at=[&](int i,float r) {
        const auto a=2.F*std::numbers::pi_v<float>*static_cast<float>(i)/12.F;
        return OnPlane(hit,r*std::cos(a),r*std::sin(a));
    };
    for (int i=0;i<12;++i) Quad(mesh,at(i,outer),at(i+1,outer),at(i+1,inner),at(i,inner),tint);
}

struct GlyphLine { float x0,y0,x1,y1; };
using GlyphProjection=std::function<Vec3(float,float)>;

void Stroke(const GlyphProjection& at,GlyphLine s,float width,Vec3 tint,
            std::vector<TrajectoryRibbonTriangle>& mesh) {
    const float dx=s.x1-s.x0,dy=s.y1-s.y0,len=std::hypot(dx,dy);
    if (len<1e-6F) return;
    const float nx=-dy*width/len,ny=dx*width/len;
    Quad(mesh,at(s.x0+nx,s.y0+ny),at(s.x1+nx,s.y1+ny),
         at(s.x1-nx,s.y1-ny),at(s.x0-nx,s.y0-ny),tint);
}

void Mark(const TrajectoryFloorHit& hit,std::size_t index,float yaw,bool blocked,
          std::vector<TrajectoryRibbonTriangle>& mesh) {
    const Vec3 f{-std::sin(yaw),0,-std::cos(yaw)},r{-f.z,0,f.x};
    const auto at=[&](float x,float y) { const auto d=r*x+f*y; return OnPlane(hit,d.x,d.z); };
    if (blocked) {
        Stroke(at,{-.065F,-.065F,.065F,.065F},.010F,kBlocked,mesh);
        Stroke(at,{-.065F,.065F,.065F,-.065F},.010F,kBlocked,mesh);
        return;
    }
    Ring(hit,.076F,.070F,kInk,mesh);
    Ring(hit,.070F,.052F,kIvory,mesh);
    Ring(hit,.052F,.047F,kInk,mesh);
    constexpr float x0=.098F,x1=.161F,y0=-.048F,y1=.048F;
    constexpr std::array<unsigned,5> masks{0x06,0x5B,0x4F,0x66,0x6D};
    constexpr GlyphLine segments[7]={{x0,y1,x1,y1},{x1,0,x1,y1},{x1,y0,x1,0},{x0,y0,x1,y0},
                                     {x0,y0,x0,0},{x0,0,x0,y1},{x0,0,x1,0}};
    constexpr GlyphLine chevrons[2]={{-.034F,.104F,0,.157F},{0,.157F,.034F,.104F}};
    // Base ink precedes the narrower inner strokes so the rims do not cross over
    // digit joins. Both layers still depth-test against the world.
    for (const auto& c:chevrons) Stroke(at,c,.012F,kInk,mesh);
    for (int i=0;i<7;++i) if (masks[index]&(1U<<i)) Stroke(at,segments[i],.009F,kInk,mesh);
    for (const auto& c:chevrons) Stroke(at,c,.006F,kIvory,mesh);
    for (int i=0;i<7;++i) if (masks[index]&(1U<<i)) Stroke(at,segments[i],.005F,kIvory,mesh);
}
} // namespace

void AppendTrajectoryRibbon(const AE::Scene::SwingFloorOverlay& path,
                            const TrajectoryFloorProbe& probe,std::vector<TrajectoryRibbonTriangle>& mesh) {
    if (!path.valid || !probe || !Finite(Point(path.root)) || !std::isfinite(path.rootYaw)) return;
    std::array<Vec3,6> future{};
    std::array<Vec3,4> past{};
    future[0]=past[0]=Point(path.root);
    for (std::size_t i=0;i<path.points.size();++i) future[i+1]=Point(path.points[i]);
    const auto count=std::min<std::size_t>(path.pastCount,path.past.size());
    for (std::size_t i=0;i<count;++i) past[i+1]=Point(path.past[i]);
    Strip(std::span<const Vec3>(past).first(count+1),{},kPast,kPastEdge,.001F,probe,mesh);
    Strip(future,path.kinds,kInk,kIvory,.002F,probe,mesh);
    if (const auto root=Floor(probe,future[0])) {
        Ring(*root,.051F,.040F,kInk,mesh);
        Ring(*root,.040F,0.F,kIvory,mesh);
    }
    for (std::size_t i=0;i<path.points.size();++i) {
        if (path.kinds[i]==Kind::NoFloor || !std::isfinite(path.query[i][3])) continue;
        if (const auto hit=Floor(probe,future[i+1])) {
            const float yaw=path.rootYaw+path.query[i][3]*(std::numbers::pi_v<float>/180.F);
            Mark(*hit,i,yaw,path.kinds[i]==Kind::Blocked,mesh);
        }
    }
}
} // namespace AE::Editor
