// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "swing_trajectory.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace AE::SwingTrajectory {
namespace {
float Wrap(float a) noexcept {
    constexpr float pi = std::numbers::pi_v<float>;
    a = std::remainder(a, 2.F * pi);
    return a < -pi + .05F ? a + 2.F * pi : a; // stable turn side near 180
}

} // namespace

// Position and yaw come back relative to the current motion root.
// offsets are positive and ascending. desired.facingYaw is the facing intent,
// never derived from velocity, so backward input stays a backpedal.
Samples Predict(State& state, const Motion& current, const Motion& desired,
                       const std::array<float, 5>& offsets, float halflife, float dt) noexcept {
    constexpr std::array<float, 5> react{.14F, .11F, .08F, .06F, .04F};
    halflife = std::max(halflife, .01F);
    dt = std::max(dt, 0.F);
    if (!state.ready) { state.aim.fill(current); state.ready = true; }
    const float c = std::cos(current.facingYaw), s = std::sin(current.facingYaw);
    const auto local = [&](Vec2 w) { return Vec2{w.x * c - w.z * s, w.x * s + w.z * c}; };
    Samples out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        auto& aim = state.aim[i];
        const float a = 1.F - std::exp2(-dt / react[i]);
        aim.velocity.x += (desired.velocity.x - aim.velocity.x) * a;
        aim.velocity.z += (desired.velocity.z - aim.velocity.z) * a;
        aim.facingYaw = Wrap(aim.facingYaw + Wrap(desired.facingYaw - aim.facingYaw) * a);

        // Critically damped response. Half the change is done at one halflife.
        const auto keep = [&](float t) {
            const float y = 1.678347F * t / halflife;
            return (1.F + y) * std::exp(-y);
        };
        const auto velocity = [&](float t) {
            const float k = keep(t);
            return Vec2{aim.velocity.x + (current.velocity.x - aim.velocity.x) * k,
                        aim.velocity.z + (current.velocity.z - aim.velocity.z) * k};
        };
        constexpr int steps = 16;
        const float t = offsets[i], h = t / steps;
        Vec2 position{};
        for (int n = 0; n < steps; ++n) {
            const Vec2 v = velocity((n + .5F) * h);
            position.x += v.x * h;
            position.z += v.z * h;
        }
        const float yaw = Wrap(aim.facingYaw - current.facingYaw) * (1.F - keep(t));
        out[i] = {t, local(position), local(velocity(t)), Wrap(yaw)};
    }
    return out;
}
} // namespace AE::SwingTrajectory
