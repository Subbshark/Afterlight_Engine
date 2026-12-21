// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "entity.h"
#include "vector3.h"
#include <cstdint>

namespace AE::Scene {
// Runtime-only sample populated by the stock controller after each accepted physics step.
struct CharacterAnimationMotion final {
    Entity source = kInvalidEntity;
    std::uint64_t sequence = 0;
    float seconds = 0.F;
    bool grounded = false, braking = false, blocked = false;
    Math::Vector3 actual{}, desired{}, travel{}, position{}, right{}, forward{};
    float remainingStopMetres = 0.F;
    float floorY = 0.F;
};
} // namespace AE::Scene
