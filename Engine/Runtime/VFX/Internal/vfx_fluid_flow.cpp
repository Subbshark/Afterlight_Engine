// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_fluid_flow.h"
#include "vfx_instance.h"
#include "quaternion.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace AE::VFX {
namespace {
constexpr float kMaxSpeed = 20.0F;
constexpr std::size_t kMaxSources = 256U;
constexpr std::size_t kMaxColliders = 32U;
[[nodiscard]] Math::Vector3 Limit(Math::Vector3 v, float limit=kMaxSpeed) noexcept {
    const float s=Math::LengthSquared(v);
    if (!Math::IsFinite(v) || !std::isfinite(s)) return {};
    return s>limit*limit ? v*(limit/std::sqrt(s)) : v;
}
[[nodiscard]] float Safe(float value,float low,float high) noexcept {
    return std::isfinite(value) ? std::clamp(value,low,high) : low;
}
[[nodiscard]] std::size_t Index(int x,int y,int z,int n) noexcept {
    return static_cast<std::size_t>((z*n+y)*n+x);
}
[[nodiscard]] float SignedDistance(const VfxColliderVolume& col, Math::Vector3 p) noexcept {
    if (!Math::IsFinite(col.center) || !Math::IsFinite(p) || !Math::IsFinite(col.velocity))
        return std::numeric_limits<float>::infinity();
    const auto r=p-col.center;
    if (col.kind==VfxColliderShapeKind::Sphere)
        return Math::Length(r)-Safe(col.radius,0.0F,1000.0F);
    Math::Quaternion q;
    if (!Math::TryNormalize(col.rotation,q)) return std::numeric_limits<float>::infinity();
    const auto local=Math::RotateVector(Math::Conjugate(q),r);
    if (col.kind==VfxColliderShapeKind::Capsule) {
        const float radius=Safe(col.radius,0.0F,1000.0F);
        const float half=std::max(0.0F,Safe(col.height,0.0F,2000.0F)*0.5F-radius);
        return Math::Length(local-Math::Vector3{0.0F,std::clamp(local.y,-half,half),0.0F})-radius;
    }
    const Math::Vector3 d{std::abs(local.x)-Safe(col.halfExtents.x,0.0F,1000.0F),
        std::abs(local.y)-Safe(col.halfExtents.y,0.0F,1000.0F),std::abs(local.z)-Safe(col.halfExtents.z,0.0F,1000.0F)};
    return Math::Length(Math::Vector3{std::max(0.0F,d.x),std::max(0.0F,d.y),std::max(0.0F,d.z)})+
        std::min(0.0F,std::max({d.x,d.y,d.z}));
}
[[nodiscard]] Math::Vector3 Curl(Math::Vector3 p,float phase) noexcept {
    p=Limit(p,10000.0F);
    return {0.5F*(std::sin(p.y+phase)+std::cos(p.z-phase)),
            0.5F*(std::sin(p.z+phase)+std::cos(p.x-phase)),
            0.5F*(std::sin(p.x+phase)+std::cos(p.y-phase))};
}
} // namespace

void VfxFluidFlow::Reset() noexcept {
    m_grid={}; m_phase=0.0F;
    // Release storage on fallback so a world budget limits retained fields as well as advances.
    std::vector<Cell>{}.swap(m_cells); std::vector<Cell>{}.swap(m_next);
    std::vector<float>{}.swap(m_pressure); std::vector<float>{}.swap(m_pressureNext);
    std::vector<float>{}.swap(m_divergence); std::vector<float>{}.swap(m_sourceHeat);
    std::vector<float>{}.swap(m_sourceWeight); std::vector<Math::Vector3>{}.swap(m_sourceVelocity);
}

VfxFluidFlow::Cell VfxFluidFlow::Sample(const Grid& grid, std::span<const Cell> cells,
                                        Math::Vector3 p,const Math::Vector3& fallback) noexcept {
    Cell out{fallback,0.0F,false};
    const int n=grid.size;
    if (n<2 || cells.empty() || !Math::IsFinite(p)) return out;
    const auto d=p-grid.origin;
    const Math::Vector3 c{d.x/grid.spacing.x-0.5F,d.y/grid.spacing.y-0.5F,d.z/grid.spacing.z-0.5F};
    if (c.x < -0.5F || c.y < -0.5F || c.z < -0.5F || c.x > n-0.5F || c.y > n-0.5F || c.z > n-0.5F) return out;
    const Math::Vector3 u{std::clamp(c.x,0.0F,static_cast<float>(n-1)),std::clamp(c.y,0.0F,static_cast<float>(n-1)),std::clamp(c.z,0.0F,static_cast<float>(n-1))};
    const int x0=static_cast<int>(u.x),y0=static_cast<int>(u.y),z0=static_cast<int>(u.z);
    const float fx=u.x-x0,fy=u.y-y0,fz=u.z-z0;
    Math::Vector3 v{}; float heat=0.0F,weight=0.0F;
    for(int z=0;z<2;++z) for(int y=0;y<2;++y) for(int x=0;x<2;++x) {
        const auto& cell=cells[Index(std::min(x0+x,n-1),std::min(y0+y,n-1),std::min(z0+z,n-1),n)];
        if(cell.solid) continue;
        const float w=(x?fx:1-fx)*(y?fy:1-fy)*(z?fz:1-fz);
        v+=cell.velocity*w; heat+=cell.heat*w; weight+=w;
    }
    if(weight>1.0e-5F) {
        const float fade=std::clamp(std::min({c.x+0.5F,c.y+0.5F,c.z+0.5F,n-0.5F-c.x,n-0.5F-c.y,n-0.5F-c.z}),0.0F,1.0F);
        out.velocity=fallback*(1.0F-fade)+v*(fade/weight); out.heat=heat*fade/weight;
    }
    return out;
}
Math::Vector3 VfxFluidFlow::SampleVelocity(const Math::Vector3& p,const Math::Vector3& fallback) const noexcept {
    return Sample(m_grid,m_cells,p,Limit(fallback)).velocity;
}
float VfxFluidFlow::SampleHeat(const Math::Vector3& p) const noexcept { return Sample(m_grid,m_cells,p,{}).heat; }
bool VfxFluidFlow::IsSolidAt(const Math::Vector3& p) const noexcept {
    if(m_cells.empty() || !Math::IsFinite(p)) return false;
    const auto d=p-m_grid.origin; const auto& s=m_grid.spacing;
    const Math::Vector3 c{d.x/s.x,d.y/s.y,d.z/s.z}; const int n=m_grid.size;
    if(c.x<0||c.y<0||c.z<0||c.x>=n||c.y>=n||c.z>=n) return false;
    return m_cells[Index(static_cast<int>(c.x),static_cast<int>(c.y),static_cast<int>(c.z),n)].solid;
}

void VfxFluidFlow::Step(float dt,const Math::Aabb& bounds,std::uint8_t quality,
    const VfxFluidControls& raw,std::span<const VfxFluidSource> sources,std::span<const VfxColliderVolume> colliders) {
    if(quality==0U) { Reset(); return; }
    if(!std::isfinite(dt)||dt<=0.0F||!Math::IsFinite(bounds.min)||!Math::IsFinite(bounds.max)) return;
    dt=std::min(dt,1.0F/30.0F);
    const int n=quality>=2U?12:8;
    const auto center=bounds.GetCenter(), rawExtent=bounds.GetExtents();
    if(!Math::IsFinite(center)||!Math::IsFinite(rawExtent)||rawExtent.x<=0||rawExtent.y<=0||rawExtent.z<=0) { Reset(); return; }
    // Cubical cells use one conservative radius for a stable isotropic pressure stencil.
    const float extent=std::clamp(std::max({rawExtent.x,rawExtent.y,rawExtent.z}),0.25F,20.0F);
    const float dx=2.0F*extent/static_cast<float>(n);
    const Grid next{center-Math::Vector3{extent,extent,extent},{dx,dx,dx},n};
    if(m_grid.size!=0 && (m_grid.size!=n || Math::Length(center-(m_grid.origin+Math::Vector3{0.5F*m_grid.spacing.x*m_grid.size,0.5F*m_grid.spacing.y*m_grid.size,0.5F*m_grid.spacing.z*m_grid.size}))>extent || std::abs(m_grid.spacing.x-dx)>0.001F)) Reset();
    m_phase=std::fmod(m_phase+dt*1.7F,6.2831853F);
    const auto wind=Limit(raw.wind); const float buoyancy=Safe(raw.buoyancy,-10.0F,10.0F),turbulence=Safe(raw.turbulence,0.0F,8.0F),wake=Safe(raw.wakeStrength,0.0F,20.0F);
    const std::size_t count=static_cast<std::size_t>(n*n*n);
    m_next.assign(count,{}); m_pressure.assign(count,0); m_pressureNext.assign(count,0); m_divergence.assign(count,0);
    m_sourceHeat.assign(count,0); m_sourceWeight.assign(count,0); m_sourceVelocity.assign(count,{});
    for(const auto& source:sources.first(std::min(kMaxSources,sources.size()))) {
        if(!Math::IsFinite(source.position)||!Math::IsFinite(source.velocity)) continue;
        const auto r=(source.position-next.origin)*(1.0F/dx);
        if(r.x<0||r.y<0||r.z<0||r.x>=n||r.y>=n||r.z>=n) continue;
        const auto i=Index(static_cast<int>(r.x),static_cast<int>(r.y),static_cast<int>(r.z),n);
        m_sourceHeat[i]+=Safe(source.heat,0,1); m_sourceWeight[i]+=1; m_sourceVelocity[i]+=Limit(source.velocity);
    }
    const auto position=[&](int x,int y,int z){return next.origin+Math::Vector3{(x+0.5F)*dx,(y+0.5F)*dx,(z+0.5F)*dx};};
    const auto limitedColliders=colliders.first(std::min(kMaxColliders,colliders.size()));
    for(int z=0;z<n;++z) for(int y=0;y<n;++y) for(int x=0;x<n;++x) {
        const auto i=Index(x,y,z,n); const auto p=position(x,y,z); auto& cell=m_next[i];
        const auto old=Sample(m_grid,m_cells,p,wind);
        cell=Sample(m_grid,m_cells,p-old.velocity*dt,wind);
        cell.heat=Safe(cell.heat*std::exp(-1.2F*dt),0,1);
        cell.velocity+=(wind-cell.velocity)*(1.0F-std::exp(-0.6F*dt));
        if(m_sourceWeight[i]>0) {
            const float w=m_sourceWeight[i],mix=1.0F-std::exp(-5.0F*dt*std::min(w,4.0F));
            cell.heat=std::clamp(cell.heat+(m_sourceHeat[i]/w-cell.heat)*mix,0.0F,1.0F);
            cell.velocity+=(m_sourceVelocity[i]*(1.0F/w)-cell.velocity)*mix;
        }
        cell.velocity+=(Math::Vector3{0,buoyancy*cell.heat,0}+Curl((p-center)*(1.0F/extent),m_phase)*(turbulence*(0.25F+0.75F*cell.heat)))*dt;
        float best=std::numeric_limits<float>::infinity(); Math::Vector3 boundary{}; Math::Vector3 wakeAccel{};
        for(const auto& col:limitedColliders) {
            const float distance=SignedDistance(col,p);
            if(distance<=0.0F && distance<best) { best=distance;boundary=Limit(VfxColliderSurfaceVelocity(col,p)); }
            if(distance>0.0F&&distance<2.0F*dx&&IsVfxColliderMoving(col)) {
                const float w=1.0F-distance/(2.0F*dx);
                wakeAccel+=(Limit(VfxColliderSurfaceVelocity(col,p))-cell.velocity)*(w*w*wake);
            }
        }
        if(best<=0) { cell={boundary,0,true}; }
        else { cell.velocity=Limit(cell.velocity+Limit(wakeAccel,50.0F)*dt); cell.solid=false; }
    }
    // Central divergence, fixed Jacobi pressure solve, solid cells supply boundary velocity.
    const auto neighbor=[&](int x,int y,int z){return Index(std::clamp(x,0,n-1),std::clamp(y,0,n-1),std::clamp(z,0,n-1),n);};
    for(int z=0;z<n;++z) for(int y=0;y<n;++y) for(int x=0;x<n;++x) {
        const auto i=Index(x,y,z,n); if(m_next[i].solid) continue;
        m_divergence[i]=(m_next[neighbor(x+1,y,z)].velocity.x-m_next[neighbor(x-1,y,z)].velocity.x+
            m_next[neighbor(x,y+1,z)].velocity.y-m_next[neighbor(x,y-1,z)].velocity.y+
            m_next[neighbor(x,y,z+1)].velocity.z-m_next[neighbor(x,y,z-1)].velocity.z)/(2.0F*dx);
    }
    for(int iter=0;iter<(quality>=2U?6:4);++iter) {
        for(int z=0;z<n;++z) for(int y=0;y<n;++y) for(int x=0;x<n;++x) {
            const auto i=Index(x,y,z,n); if(m_next[i].solid) {m_pressureNext[i]=0;continue;}
            const std::size_t ns[]{neighbor(x+1,y,z),neighbor(x-1,y,z),neighbor(x,y+1,z),neighbor(x,y-1,z),neighbor(x,y,z+1),neighbor(x,y,z-1)};
            float sum=0;int used=0;for(auto j:ns) if(j!=i&&!m_next[j].solid){sum+=m_pressure[j];++used;}
            m_pressureNext[i]=used?std::clamp((sum-m_divergence[i]*dx*dx)/used,-100.0F,100.0F):0;
        }
        m_pressure.swap(m_pressureNext);
    }
    for(int z=0;z<n;++z) for(int y=0;y<n;++y) for(int x=0;x<n;++x) {
        const auto i=Index(x,y,z,n);auto& cell=m_next[i];if(cell.solid) continue;
        const auto pressure=[&](std::size_t j){return m_next[j].solid?m_pressure[i]:m_pressure[j];};
        auto v=cell.velocity-Math::Vector3{pressure(neighbor(x+1,y,z))-pressure(neighbor(x-1,y,z)),pressure(neighbor(x,y+1,z))-pressure(neighbor(x,y-1,z)),pressure(neighbor(x,y,z+1))-pressure(neighbor(x,y,z-1))}*(0.5F/dx);
        // No inward normal velocity through voxelized solid faces (moving boundary respected).
        const auto constrain=[&](float& component,std::size_t low,std::size_t high,int axis){
            const auto axisValue=[&](const Cell& c){return axis==0?c.velocity.x:axis==1?c.velocity.y:c.velocity.z;};
            if(m_next[low].solid) component=std::max(component,axisValue(m_next[low]));
            if(m_next[high].solid) component=std::min(component,axisValue(m_next[high]));
        };
        constrain(v.x,neighbor(x-1,y,z),neighbor(x+1,y,z),0); constrain(v.y,neighbor(x,y-1,z),neighbor(x,y+1,z),1); constrain(v.z,neighbor(x,y,z-1),neighbor(x,y,z+1),2);
        cell.velocity=Limit(v);
    }
    m_cells.swap(m_next); m_grid=next;
}
} // namespace AE::VFX
