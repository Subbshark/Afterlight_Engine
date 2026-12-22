// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <array>

namespace AE::SwingTrajectory {
// World XZ, metres. Yaw in radians. Yaw 0 faces -Z.
struct Vec2 final { float x{}, z{}; };
struct Motion final { Vec2 velocity; float facingYaw{}; };
struct Sample final { float seconds{}; Vec2 position, velocity; float facingYaw{}; };
using Samples = std::array<Sample, 5>; // [0] is #1, [4] is #5
struct State final { std::array<Motion, 5> aim{}; bool ready{}; };

// Position and yaw come back relative to the current motion root.
// offsets are positive and ascending. desired.facingYaw is the facing intent,
// never derived from velocity, so backward input stays a backpedal.
[[nodiscard]] Samples Predict(State& state, const Motion& current, const Motion& desired,
                       const std::array<float, 5>& offsets, float halflife, float dt) noexcept;
} // namespace AE::SwingTrajectory
