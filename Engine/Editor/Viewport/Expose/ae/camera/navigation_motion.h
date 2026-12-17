// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <algorithm>
#include <cmath>

#include "ae/math/vec.h"

namespace ae::camera {

// Editor input is sampled, not simulated: don't apply all elapsed time as a single
// movement after a slow frame, a resize, or a resumed app.
[[nodiscard]] inline float NavigationFrameSeconds(float elapsed) {
    return std::isfinite(elapsed) ? std::clamp(elapsed, 0.0F, 1.0F / 30.0F) : 0.0F;
}

// Keep full-stick speed, but give the first half of travel more precision.
[[nodiscard]] inline math::Vec3 PrecisionStick(math::Vec3 direction) {
    const float length = math::Length(direction);
    return length > 1.0F ? direction * (1.0F / length) : direction * length;
}

// Integrate the eased velocity over the frame instead of moving for the entire
// frame at its final speed. Taps and acceleration feel alike at 30, 60, and 120 Hz.
[[nodiscard]] inline math::Vec3 AdvanceNavigation(math::Vec3& velocity,
                                                   const math::Vec3& wanted,
                                                   float elapsed, float smoothing) {
    const float dt = NavigationFrameSeconds(elapsed);
    if (dt == 0.0F) {
        return {};
    }
    if (smoothing <= 0.001F) {
        velocity = wanted;
        return wanted * dt;
    }
    const float rate = 2.1F / smoothing;
    const float blend = -std::expm1(-dt * rate);
    const math::Vec3 residual = velocity - wanted;
    velocity = velocity - residual * blend;
    return wanted * dt + residual * (blend / rate);
}

} // namespace ae::camera
