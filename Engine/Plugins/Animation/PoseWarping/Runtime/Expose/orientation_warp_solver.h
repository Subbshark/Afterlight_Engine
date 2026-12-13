// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_graph.h"

#include <string_view>

namespace AE::PoseWarping {

struct OrientationSettings final {
    std::string_view pelvis, chest;
    float sourceHeading = 0.F;
    float maxYaw = 60.F;
    float reverseFadeStart = 120.F;
    float speed = 360.F; // degrees per second; zero applies the target immediately
    float chestFollow = 0.F;
};
struct OrientationInput final {
    float targetHeading = 0.F;
    float weight = 1.F;
    bool moving = true;
};
struct OrientationState final {
    float yaw = 0.F;
};
enum class OrientationStatus { Applied, Limited, Disabled, InvalidInput, InvalidRig };

[[nodiscard]] bool ValidOrientationSettings(const OrientationSettings& settings) noexcept;
[[nodiscard]] OrientationStatus ApplyOrientationWarp(
    AeGraphPose& pose, const OrientationSettings& settings, const OrientationInput& input,
    OrientationState& state, float deltaSeconds) noexcept;

} // namespace AE::PoseWarping
