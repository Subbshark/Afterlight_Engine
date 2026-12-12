// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include "animation_graph_component.h"
#include "animation_external_node.h"
#include "character_world_query.h"
#include "aabb.h"

namespace AE::Core::LowVault {
[[nodiscard]] inline float Ease(float t) noexcept {
    t = std::clamp(t, 0.F, 1.F);
    return t*t*(3.F-2.F*t);
}

// Lift and move forward concurrently, with horizontal lead delayed until clear of the front.
// Complete horizontal movement before descending into the landing patch. Both functions have
// zero velocity at the joins; the conservative sweep verifies the curved route before launch.
[[nodiscard]] inline Math::Vector3 At(const Scene::AnimationLowVault& v, float t) noexcept {
    if (!v.mantleRoute.empty()) {
        const auto b = std::lower_bound(v.mantleRoute.begin(),v.mantleRoute.end(),t,
            [](const Scene::MantleRootKey& key,float phase) { return key.phase < phase; });
        if (b == v.mantleRoute.begin()) return b->center;
        if (b == v.mantleRoute.end()) return v.mantleRoute.back().center;
        if (b->phase == t) return b->center;
        const auto& a = *(b-1);
        return a.center + (b->center-a.center)*((t-a.phase)/(b->phase-a.phase));
    }
    // With an authored grip, the capsule stays grounded until both hands have planted.
    if (v.gripStart > 0) t = std::clamp((t-v.gripStart)/(1.F-v.gripStart),0.F,1.F);
    if (t <= 0.F) return v.start;
    if (t >= 1.F) return v.landing;
    const auto& c = v.routeCurve;
    auto p = v.start + (v.landing - v.start) * Ease((t-c.horizontalStart)/(c.horizontalEnd-c.horizontalStart));
    p.y = t < c.riseEnd ? v.start.y + (v.apexY-v.start.y)*Ease(t/c.riseEnd)
        : t > c.descentStart ? v.apexY + (v.landing.y-v.apexY)*Ease((t-c.descentStart)/(1.F-c.descentStart)) : v.apexY;
    return p;
}

inline constexpr float kSkin = .008F;
inline constexpr float kSupportTravel = .20F;
enum class Rejection { Invalid, NoObstacle, UnsupportedObstacle, OutsideReach, NoLanding, BlockedPath };

[[nodiscard]] inline const char* Reason(Rejection reason) noexcept {
    switch (reason) {
        case Rejection::Invalid: return "invalid limits, character shape or initial clearance";
        case Rejection::NoObstacle: return "no obstacle in front";
        case Rejection::UnsupportedObstacle: return "obstacle needs a supported static collider";
        case Rejection::OutsideReach: return "height or depth exceeds the available traversal clips";
        case Rejection::NoLanding: return "no stable landing for the full footprint";
        case Rejection::BlockedPath: return "insufficient body clearance on the route";
    }
    return "no safe route";
}

[[nodiscard]] inline bool Clear(const Scene::ICharacterWorldQuery& world,
                                Math::Vector3 a, Math::Vector3 b,
                                std::optional<Math::Vector3>* blocked = nullptr) {
    if (!world.GetOverlapsAt(a).empty()) {
        if (blocked) *blocked = a;
        return false;
    }
    if (const auto hit = world.Sweep(a,b-a,kSkin)) {
        if (blocked) *blocked = hit->position;
        return false;
    }
    if (!world.GetOverlapsAt(b).empty()) {
        if (blocked) *blocked = b;
        return false;
    }
    return true;
}

// Sweep every fitted root key, or every procedural interval and its joins.
[[nodiscard]] inline bool VerifyPath(const Scene::ICharacterWorldQuery& world,
                                    const Scene::AnimationLowVault& v,Scene::TraversalDebugTrace* debug) {
    if (debug) {
        debug->path.clear();
        debug->path.push_back(v.start);
    }
    auto previous = v.start;
    const auto visit = [&](Math::Vector3 next) {
        if (!Clear(world,previous,next,debug ? &debug->blockedCenter : nullptr)) return false;
        if (debug) debug->path.push_back(next);
        previous = next;
        return true;
    };
    if (!v.mantleRoute.empty()) {
        for (std::size_t i=1; i<v.mantleRoute.size(); ++i)
            if (!visit(v.mantleRoute[i].center)) return false;
    } else {
        constexpr std::size_t intervals = 32;
        std::array<float,intervals+4> phases{};
        const auto& c = v.routeCurve;
        for (std::size_t i=0;i<intervals;++i) phases[i]=float(i+1)/float(intervals);
        phases[intervals]=c.horizontalStart;
        phases[intervals+1]=c.horizontalEnd;
        phases[intervals+2]=c.riseEnd;
        phases[intervals+3]=c.descentStart;
        std::ranges::sort(phases);
        // Hand plant delays the procedural curve; keep every existing sample of the
        // moving part with or without a contact window.
        float prior=0;
        for (const auto phase : phases) {
            if (phase<=prior) continue;
            if (!visit(At(v,v.gripStart+(1.F-v.gripStart)*phase))) return false;
            prior=phase;
        }
    }
    if (debug) debug->state = Scene::TraversalDebugState::Flying;
    return true;
}

// Validate the plugin's proposal against the actual world before allowing a route.
template<class Bounds, class Footprint>
[[nodiscard]] std::optional<Scene::AnimationLowVault> CheckProposal(const Scene::ICharacterWorldQuery& world,
    const Scene::AnimationCharacterRouteRequest& request, const Scene::AnimationCharacterRoute& plan,
    const std::optional<Scene::AnimationRouteCurve>& curve,
    Bounds&& bounds, Footprint&& footprint, Rejection* rejection = nullptr, Scene::TraversalDebugTrace* debug = nullptr,
    bool authoredMantle = false) {
    const auto fail = [&](Rejection why) -> std::optional<Scene::AnimationLowVault> {
        if (rejection) *rejection = why;
        if (debug) { debug->state = Scene::TraversalDebugState::Refused; debug->reason = Reason(why); }
        return std::nullopt;
    };
    if (debug) {
        debug->mantle=plan.mantle;
        debug->start=debug->reached=request.start; debug->halfExtents=request.half;
        debug->probed=plan.probeEnd.has_value();
        if (plan.probeEnd) debug->probeEnd=*plan.probeEnd;
        debug->obstacleCenter=plan.obstacleCenter; debug->obstacleHalf=plan.obstacleHalf;
        debug->landingCenter=plan.landing; if (!debug->blockedCenter) debug->blockedCenter=plan.blocked;
    }
    using Result=Scene::AnimationCharacterRouteResult;
    switch (plan.result) {
        case Result::NoObstacle: return fail(Rejection::NoObstacle);
        case Result::Unsupported: return fail(Rejection::UnsupportedObstacle);
        case Result::OutsideReach: return fail(Rejection::OutsideReach);
        case Result::NoLanding: return fail(Rejection::NoLanding);
        case Result::Accepted: break;
        default: return fail(Rejection::Invalid);
    }
    if (!plan.landing || !Math::IsFinite(request.start) || !Math::IsFinite(*plan.landing) ||
        !std::isfinite(plan.apexY) || !(plan.duration >= .40F && plan.duration <= 4.F) ||
        Math::LengthSquared(*plan.landing-request.start)>36.F ||
        !(plan.apexY>=std::max(request.start.y,plan.landing->y) && plan.apexY-request.start.y<=3.F) ||
        plan.obstacle==Scene::kInvalidEntity || plan.support==Scene::kInvalidEntity ||
        (plan.support==plan.obstacle)!=plan.mantle || (plan.mantle && !request.canMantle) ||
        !bounds(plan.obstacle)) return fail(Rejection::Invalid);
    const bool useAuthored = plan.mantle && authoredMantle;
    constexpr float minSpan = .02F;
    if (!useAuthored && (!curve ||
        !(curve->horizontalStart >= 0.F && curve->horizontalEnd <= 1.F &&
          curve->horizontalEnd >= curve->horizontalStart + minSpan &&
          curve->riseEnd >= minSpan && curve->riseEnd <= curve->descentStart &&
          curve->descentStart <= 1.F-minSpan))) return fail(Rejection::Invalid);
    const auto support=world.Sweep(*plan.landing,{0,-3*kSkin,0},.001F);
    if (!support || support->entity!=plan.support || support->normal.y<.99F ||
        !footprint(plan.support,*plan.landing,request.half)) {
        if (debug && !debug->blockedCenter) debug->blockedCenter=*plan.landing;
        return fail(Rejection::NoLanding);
    }
    Scene::AnimationLowVault v;
    v.start=v.expected=request.start; v.landing=*plan.landing;
    v.apexY=plan.apexY; v.duration=plan.duration; v.obstacle=plan.obstacle; v.support=plan.support;
    v.phase=Scene::LowVaultPhase::Flying;
    if (!useAuthored) {
        v.routeCurve = *curve;
        if (!VerifyPath(world,v,debug)) return fail(Rejection::BlockedPath);
    }
    return v;
}
} // namespace AE::Core::LowVault
