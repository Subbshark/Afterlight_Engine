// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "character_route_solver.h"
#include <algorithm>
#include <cmath>
namespace AE::MotionWarping {
namespace {
float Dot(const float a[3], const float b[3]) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
bool Finite(const float v[3]) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }
bool Valid(const CharacterRouteSettings& s) {
    return s.reach >= .05F && s.reach <= 2.F && s.minHeight >= .10F &&
        s.maxHeight >= s.minHeight && s.maxHeight <= 1.35F &&
        s.maxDepth >= .08F && s.maxDepth <= 2.F && s.landingGap >= .05F &&
        s.landingGap <= .65F && s.overhead >= .05F && s.overhead <= .40F &&
        s.duration >= .40F && s.duration <= 3.F &&
        s.mantleHeight >= s.maxHeight && s.mantleHeight <= 2.5F &&
        s.mantleDuration >= .40F && s.mantleDuration <= 4.F &&
        s.vaultTakeoffGap >= .02F && s.vaultTakeoffGap <= .24F;
}
}
AeGraphCharacterRoute PlanCharacterRoute(const AeGraphCharacterRouteRequest& r, const CharacterRouteSettings& s) noexcept {
    constexpr float skin=.008F, supportTravel=.20F;
    AeGraphCharacterRoute out{};
    const auto fail = [&](AeGraphRouteResult why) { out.result=why; return out; };
    if (r.structSize < sizeof(r) || !r.world || r.world->structSize < sizeof(*r.world)) return out;
    const auto& w=*r.world;
    if (!w.sweep || !w.occupied || !w.staticBounds || !w.supported || !Valid(s) ||
        !Finite(r.start) || !Finite(r.half) || !Finite(r.forward) ||
        r.half[0]<=skin || r.half[1]<=skin || r.half[2]<=skin ||
        std::abs(r.forward[1])>.001F || std::abs(Dot(r.forward,r.forward)-1.F)>.001F ||
        w.occupied(w.context,r.start)) return out;
    const float origin[]{r.start[0],r.start[1]+2*skin,r.start[2]};
    const float probe[]{r.forward[0]*s.reach,r.forward[1]*s.reach,r.forward[2]*s.reach};
    AeGraphRouteHit first{};
    const bool hit=w.sweep(w.context,origin,probe,skin,&first)!=0;
    out.flags|=AE_GRAPH_ROUTE_PROBED;
    for (int i=0;i<3;++i) out.probeEnd[i]=hit ? first.position[i] : origin[i]+probe[i];
    if (!hit || !first.entity || Dot(first.normal,r.forward)>-.55F) return fail(AE_GRAPH_ROUTE_NO_OBSTACLE);
    float lo[3]{},hi[3]{};
    if (!w.staticBounds(w.context,first.entity,lo,hi) || !Finite(lo) || !Finite(hi))
        return fail(AE_GRAPH_ROUTE_UNSUPPORTED);
    for (int i=0;i<3;++i) {
        if (lo[i]>hi[i]) return fail(AE_GRAPH_ROUTE_UNSUPPORTED);
        out.obstacleCenter[i]=(lo[i]+hi[i])*.5F; out.obstacleHalf[i]=(hi[i]-lo[i])*.5F;
    }
    out.flags|=AE_GRAPH_ROUTE_OBSTACLE;
    out.obstacle=first.entity;
    const float height=hi[1]-(r.start[1]-r.half[1]);
    const auto extent=[&](const float h[3]) { return std::abs(r.forward[0])*h[0]+std::abs(r.forward[2])*h[2]; };
    const float span=2*extent(out.obstacleHalf);
    if (!std::isfinite(height) || height<s.minHeight) return fail(AE_GRAPH_ROUTE_OUTSIDE_REACH);
    const bool mantle=height>s.maxHeight || span>s.maxDepth;
    if (mantle) out.flags|=AE_GRAPH_ROUTE_MANTLE;
    // A probe may find the obstacle long before the capsule reaches takeoff.
    // Returning no route here leaves normal movement/animation in charge; never
    // start a warp or the vault clip just because the long detection sweep hit.
    if (!mantle && (!std::isfinite(first.travel) || first.travel < 0.F ||
                    first.travel > s.vaultTakeoffGap))
        return fail(AE_GRAPH_ROUTE_OUTSIDE_REACH);
    if (mantle && (!r.canMantle || height>s.mantleHeight || span<2*extent(r.half)+s.landingGap))
        return fail(AE_GRAPH_ROUTE_OUTSIDE_REACH);
    const float delta[]{out.obstacleCenter[0]-r.start[0],out.obstacleCenter[1]-r.start[1],
                        out.obstacleCenter[2]-r.start[2]};
    const float middle=Dot(delta,r.forward);
    const float finish=mantle ? middle-span*.5F+extent(r.half)+s.landingGap*.5F
                              : middle+span*.5F+extent(r.half)+s.landingGap;
    if (!(finish>.05F && finish<=5.F)) return fail(AE_GRAPH_ROUTE_OUTSIDE_REACH);
    const float above[]{r.start[0]+r.forward[0]*finish,hi[1]+r.half[1]+s.overhead,r.start[2]+r.forward[2]*finish};
    const float down[]{0,-(height+s.overhead+supportTravel),0};
    AeGraphRouteHit ground{};
    const bool found=w.sweep(w.context,above,down,skin,&ground)!=0;
    if (!found || !ground.entity || (ground.entity==first.entity)!=mantle || ground.normal[1]<.99F) {
        out.flags|=AE_GRAPH_ROUTE_BLOCKED;
        for (int i=0;i<3;++i) out.blocked[i]=found ? ground.position[i] : above[i]+down[i];
        return fail(AE_GRAPH_ROUTE_NO_LANDING);
    }
    std::copy_n(above,3,out.landing); out.landing[1]+=skin-ground.travel;
    out.flags|=AE_GRAPH_ROUTE_LANDING;
    const float intended=mantle ? hi[1]+r.half[1] : r.start[1];
    if (std::abs((out.landing[1]-2*skin)-intended)>supportTravel ||
        !w.supported(w.context,ground.entity,out.landing,r.half)) {
        out.flags|=AE_GRAPH_ROUTE_BLOCKED; std::copy_n(out.landing,3,out.blocked);
        return fail(AE_GRAPH_ROUTE_NO_LANDING);
    }
    out.support=ground.entity;
    out.apexY=above[1]; out.duration=mantle?s.mantleDuration:s.duration;
    return fail(AE_GRAPH_ROUTE_ACCEPTED);
}
} // namespace AE::MotionWarping
