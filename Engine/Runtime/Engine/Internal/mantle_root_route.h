// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "low_vault.h"

namespace AE::Core::MantleRootRoute {
inline constexpr std::size_t kMaximumKeys = 1024;
inline constexpr float kVerticalTolerance = .001F;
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
