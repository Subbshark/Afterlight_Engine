// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_graph.h"

#include <array>
#include <string_view>

namespace AE::PoseWarping {

struct StrideSettings final {
    // Each leg lists its thigh, direct child shin, and direct child foot.
    std::array<std::array<std::string_view, 3>, 2> legs{};
    float minScale = 0.55F;
    float maxScale = 1.6F;
    float blendRate = 5.F; // maximum change in stride factor per second; zero is immediate
};
struct StrideInput final {
    float scale = 1.F;
    float heading = 0.F; // skeleton +Y up; degrees, +Z is zero, +X is +90
    float weight = 1.F;
};
struct StrideState final { float scale = 1.F; };
enum class StrideStatus { Applied, Limited, Disabled, InvalidInput, InvalidRig };

[[nodiscard]] bool ValidStrideSettings(const StrideSettings& settings) noexcept;
[[nodiscard]] StrideStatus ApplyStrideWarp(AeGraphPose& pose, const StrideSettings& settings,
                                           const StrideInput& input, StrideState& state,
                                           float deltaSeconds) noexcept;

} // namespace AE::PoseWarping
