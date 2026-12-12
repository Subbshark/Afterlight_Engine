// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "low_vault.h"

namespace AE::Core::MantleRootRoute {
inline constexpr std::size_t kMaximumKeys = 1024;
inline constexpr float kVerticalTolerance = .001F;
inline constexpr float kMinTravel = .02F;

// Keys are authored positions in a common world orientation, relative to the first
// sample. Scale rise and forward travel independently to land on the collision-verified
// endpoint. Preserve the timing and intermediate lateral sway, rather than layering a
// second ascent. A clip that jumps above its final height isn't a planted mantle.
[[nodiscard]] inline bool Fit(Scene::AnimationLowVault& v,
    std::vector<Scene::MantleRootKey> keys, Math::Vector3 forward, float maxScale) {
    if (keys.size() < 2 || keys.size() > kMaximumKeys ||
        !(maxScale >= 1.F && maxScale <= 3.F) ||
        keys.front().phase != 0.F || keys.back().phase != 1.F) return false;
    const auto rawStart = keys.front().center, rawEnd = keys.back().center-rawStart;
    const auto travel = v.landing-v.start;
    const float rawForward = Math::Dot(rawEnd,forward);
    if (!(rawEnd.y >= kMinTravel && rawForward >= kMinTravel)) return false;
    const float yFit = travel.y/rawEnd.y;
    const float fFit = Math::Dot(travel,forward)/rawForward;
    if (!(yFit >= 1.F/maxScale && yFit <= maxScale && fFit >= 1.F/maxScale && fFit <= maxScale)) return false;
    const Math::Vector3 side{-forward.z,0,forward.x};
    const float endSide = Math::Dot(rawEnd,side);
    float last = -1.F;
    for (auto& key : keys) {
        const auto delta = key.center-rawStart;
        const float rise = delta.y*yFit;
        if (!Math::IsFinite(delta) || !std::isfinite(key.phase) || key.phase <= last ||
            rise < -kVerticalTolerance || rise > travel.y+kVerticalTolerance) return false;
        last = key.phase;
        key.center = v.start + forward*(Math::Dot(delta,forward)*fFit)
            + side*(Math::Dot(delta,side)-key.phase*endSide)
            + Math::Vector3{0,std::clamp(rise,0.F,travel.y),0};
    }
    keys.front().center = v.start;
    keys.back().center = v.landing;
    v.mantleRoute = std::move(keys);
    return true;
}

// A marked climb may approach horizontally, but cannot carry the body upward
// before the authored plant. Check keys between the endpoints as well.
[[nodiscard]] inline bool NoEarlyLift(const Scene::AnimationLowVault& v,float plant) {
    if (v.mantleRoute.empty()) return true;
    const auto ceiling = v.start.y+kVerticalTolerance;
    if (LowVault::At(v,plant).y > ceiling) return false;
    for (const auto& key : v.mantleRoute)
        if (key.phase < plant && key.center.y > ceiling) return false;
    return true;
}
} // namespace AE::Core::MantleRootRoute
