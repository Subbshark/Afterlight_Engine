// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "ae_graph.h"

namespace AE::MotionWarping {
struct Settings final {
    AeGraphWarpWindow window{0.15, 0.85, {}, 0.0F};
    float maxTranslation = 0.65F;  // additional motion, not total approach distance
    float maxYaw = 1.04719755F;
    float positionTolerance = 0.03F;
    float yawTolerance = 0.08726646F;
};
struct State final {
    uint64_t clip = 0;
    double lastTime = 0;
    float sourceXZ[2]{}, startXZ[2]{}, correctionXZ[2]{}, expectedXZ[2]{}, targetXZ[2]{};
    float startYaw{}, yawDelta{}, basisYaw{}, basisScale{}, targetYaw{}, lastYaw{};
    AeGraphWarpStatus status = AE_GRAPH_WARP_WAITING;
    bool active{}, verifying{};
};
[[nodiscard]] bool Valid(const Settings& settings) noexcept;
[[nodiscard]] AeGraphWarpOutput Step(const Settings& settings, State& state, const AeGraphWarpStep& frame) noexcept;
} // namespace AE::MotionWarping
