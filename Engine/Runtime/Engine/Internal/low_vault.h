// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include "animation_graph_component.h"
#include "character_world_query.h"
#include "aabb.h"

namespace AE::Core::LowVault {
struct Settings {
    float reach = .8F;
    float minHeight = .30F;
    float maxHeight = .85F;
    float maxDepth = 1.10F;
    float landingGap = .14F;
    float overhead = .10F;
    float duration = .9F;
    float mantleHeight = 1.65F;
    float mantleDuration = 1.3F;
};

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
    auto p = v.start + (v.landing - v.start) * Ease((t-.30F)/.48F);
    p.y = t < .32F ? v.start.y + (v.apexY-v.start.y)*Ease(t/.32F)
        : t > .74F ? v.apexY + (v.landing.y-v.apexY)*Ease((t-.74F)/.26F) : v.apexY;
    return p;
}

[[nodiscard]] inline bool Valid(const Settings& s) noexcept {
    return s.reach >= .05F && s.reach <= 2.F && s.minHeight >= .10F &&
        s.maxHeight >= s.minHeight && s.maxHeight <= 1.35F &&
        s.maxDepth >= .08F && s.maxDepth <= 2.F && s.landingGap >= .05F &&
        s.landingGap <= .65F && s.overhead >= .05F && s.overhead <= .40F &&
        s.duration >= .40F && s.duration <= 3.F &&
        s.mantleHeight >= s.maxHeight && s.mantleHeight <= 2.5F &&
        s.mantleDuration >= .40F && s.mantleDuration <= 4.F;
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

// Use every authored root segment, or the legacy parametric path, for the same
// conservative capsule checks. The live mover repeats clearance every step.
[[nodiscard]] inline bool VerifyPath(const Scene::ICharacterWorldQuery& world,
                                    const Scene::AnimationLowVault& v,Scene::TraversalDebugTrace* debug) {
    constexpr int legacySegments = 32;
    const auto segments = v.mantleRoute.empty() ? legacySegments : static_cast<int>(v.mantleRoute.size())-1;
    if (debug) {
        debug->path.clear();
        debug->path.reserve(segments+1);
        debug->path.push_back(v.start);
    }
    for (int i=1; i<=segments; ++i) {
        const auto a = v.mantleRoute.empty() ? At(v,static_cast<float>(i-1)/segments) : v.mantleRoute[i-1].center;
        const auto b = v.mantleRoute.empty() ? At(v,static_cast<float>(i)/segments) : v.mantleRoute[i].center;
        if (!Clear(world,a,b,debug ? &debug->blockedCenter : nullptr)) return false;
        if (debug) debug->path.push_back(b);
    }
    if (debug) debug->state = Scene::TraversalDebugState::Flying;
    return true;
}

// The physics backend supplies bounds for a static candidate and a footprint check. The same
// full-size envelope is then swept during preflight and at every live character step.
template<class Bounds, class SoundFootprint>
[[nodiscard]] std::optional<Scene::AnimationLowVault> Plan(
    const Scene::ICharacterWorldQuery& world, Math::Vector3 half, Math::Vector3 forward,
    const Settings& settings, Bounds&& bounds, SoundFootprint&& soundFootprint,
    bool allowMantle = false, Rejection* rejection = nullptr, Scene::TraversalDebugTrace* debug = nullptr,
    bool authoredMantle = false) {
    const auto fail = [&](Rejection why) -> std::optional<Scene::AnimationLowVault> {
        if (rejection) *rejection = why;
        if (debug) { debug->state = Scene::TraversalDebugState::Refused; debug->reason = Reason(why); }
        return std::nullopt;
    };
    const auto start = world.GetCenter();
    if (!Valid(settings) || !Math::IsFinite(start) || !Math::IsFinite(half) ||
        !Math::IsFinite(forward) || half.x <= kSkin || half.y <= kSkin || half.z <= kSkin ||
        std::abs(forward.y) > .001F ||
        std::abs(Math::LengthSquared(forward)-1.F) > .001F ||
        !world.GetOverlapsAt(start).empty()) return fail(Rejection::Invalid);
    const auto probeOrigin = start + Math::Vector3{0,2*kSkin,0};
    const auto first = world.Sweep(probeOrigin,forward*settings.reach,kSkin);
    if (debug) {
        debug->start = start;
        debug->reached = start;
        debug->halfExtents = half;
        debug->probed = true;
        debug->probeEnd = first ? first->position : probeOrigin + forward*settings.reach;
    }
    if (!first || Math::Dot(first->normal, forward) > -.55F) return fail(Rejection::NoObstacle);
    const auto barrier = bounds(first->entity);
    if (!barrier) return fail(Rejection::UnsupportedObstacle);
    if (debug) { debug->obstacleCenter = barrier->GetCenter(); debug->obstacleHalf = barrier->GetExtents(); }
    const float floor = start.y - half.y;
    const float height = barrier->max.y - floor;
    const auto extent = [&](Math::Vector3 h) {
        return std::abs(forward.x)*h.x + std::abs(forward.z)*h.z;
    };
    const float span = 2*extent(barrier->GetExtents());
    if (!std::isfinite(height) || height < settings.minHeight) return fail(Rejection::OutsideReach);
    const bool mantle = height > settings.maxHeight || span > settings.maxDepth;
    if (debug) debug->mantle = mantle;
    if (mantle && (!allowMantle || height > settings.mantleHeight ||
                    span < 2.F*extent(half)+settings.landingGap)) return fail(Rejection::OutsideReach);
    const float middle = Math::Dot(barrier->GetCenter()-start,forward);
    const float finish = mantle
        ? middle - span*.5F + extent(half) + settings.landingGap*.5F
        : middle + span*.5F + extent(half) + settings.landingGap;
    if (!std::isfinite(finish) || finish <= .05F || finish > 5.F) return fail(Rejection::OutsideReach);
    auto above = start + forward*finish;
    above.y = barrier->max.y + half.y + settings.overhead;
    const auto down = world.Sweep(above, {0, -(height+settings.overhead+kSupportTravel), 0}, kSkin);
    if (!down || (down->entity == first->entity) != mantle || down->normal.y < .99F) {
        if (debug) debug->blockedCenter = down ? down->position : above - Math::Vector3{0,height+settings.overhead+kSupportTravel,0};
        return fail(Rejection::NoLanding);
    }
    auto landing = above;
    landing.y -= down->travel;
    landing.y += kSkin;
    if (debug) debug->landingCenter = landing;
    const float intended = mantle ? barrier->max.y + half.y : start.y;
    if (std::abs((landing.y - 2*kSkin) - intended) > kSupportTravel ||
        !soundFootprint(down->entity,landing,half)) {
        if (debug && !debug->blockedCenter) debug->blockedCenter = landing;
        return fail(Rejection::NoLanding);
    }
    Scene::AnimationLowVault v;
    v.start = v.expected = start;
    v.landing = landing;
    v.apexY = above.y;
    v.duration = mantle ? settings.mantleDuration : settings.duration;
    v.obstacle = first->entity;
    v.support = down->entity;
    v.phase = Scene::LowVaultPhase::Flying;
    if (!(mantle && authoredMantle) && !VerifyPath(world,v,debug)) return fail(Rejection::BlockedPath);
    return v;
}
} // namespace AE::Core::LowVault
