// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "ae_graph.h"
#include <string_view>

namespace AE::PoseWarping {

struct LeanSettings {
    std::string_view hips, spine, chest;
    float sideLimit = 14.F, forwardLimit = 10.F, brakeLimit = 8.F; // degrees
    float strength = .6F, deadZone = .15F; // gain, m/s²
    float response = .10F, recovery = .16F; // time constants in seconds
    float spineShare = .4F;
    float turnGain = 1.F, accelerationGain = 1.F, brakeGain = 1.F;
};
struct LeanInput {
    float lateral{}, forward{}; // measured rig-space X and Z, m/s²
    float weight = 1.F;
    bool manual{}, reset{};
};
struct LeanState {
    float pitch{}, roll{}; // filtered skeleton-space rotation vector, radians
    int spine = -1, chest = -1;
};
enum class LeanStatus { Applied, Preview, Neutral, Disabled, Reset, InvalidInput, InvalidRig };

[[nodiscard]] bool ValidLeanSettings(const LeanSettings& settings) noexcept;
[[nodiscard]] LeanStatus ApplyProceduralLean(AeGraphPose& pose, const LeanSettings& settings,
    const LeanInput& input, LeanState& state, float deltaSeconds) noexcept;

} // namespace AE::PoseWarping
