// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_graph.h"

#include <array>
#include <cstdint>
#include <string_view>

namespace AE::PoseWarping {

struct FootPlantSettings {
    std::array<std::array<std::string_view, 3>, 2> legs{};
    std::array<std::array<float, 3>, 2> sole{}; // foot-local metres
    float blendIn = .045F, release = .09F, maxCorrection = .12F, tolerance = .025F;
};

struct FootLock {
    enum class Phase { Swing, Locked, Releasing, WaitForSwing };
    Phase phase = Phase::Swing;
    std::array<float, 3> anchor{}, facing{}, correction{};
    float elapsed{};
};
struct FootPlantState {
    std::array<FootLock, 2> feet{};
    std::uint64_t owner{}, skeleton{}, support{};
    std::array<float, 3> position{};
    float scale{}, groundY{};
    std::array<float, 4> bounds{};
};
enum class FootPlantStatus { Disabled, Unavailable, MissingTiming, InvalidRig, Swing, Applied, Releasing, Limited };

[[nodiscard]] bool ValidFootPlantSettings(const FootPlantSettings& settings) noexcept;
[[nodiscard]] FootPlantStatus ApplyFootPlant(AeGraphPose& pose, const FootPlantSettings& settings,
                                              FootPlantState& state, float weight) noexcept;

} // namespace AE::PoseWarping
