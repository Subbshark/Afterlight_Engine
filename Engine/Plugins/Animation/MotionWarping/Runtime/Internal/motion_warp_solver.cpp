// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motion_warp_solver.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace AE::MotionWarping {
namespace {
constexpr float tau = 2 * std::numbers::pi_v<float>;
constexpr double timeTolerance = 1.e-6;
struct V { float x{}, z{}; };
V Read(const float (&p)[2]) { return {p[0], p[1]}; }
void Write(float (&p)[2], V v) { p[0] = v.x; p[1] = v.z; }
V operator+(V a, V b) { return {a.x + b.x, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.z - b.z}; }
V operator*(V a, float s) { return {a.x * s, a.z * s}; }
float Length(V a) { return std::hypot(a.x, a.z); }
bool Finite(V a) { return std::isfinite(a.x) && std::isfinite(a.z); }
float Wrap(float angle) { return std::remainder(angle, tau); }
float Ease(double time, const AeGraphWarpWindow& window) {
    const float t = static_cast<float>(std::clamp((time - window.startSeconds) /
        (window.endSeconds - window.startSeconds), 0.0, 1.0));
    return t*t*t*(10+t*(-15+6*t));
}
V Rotate(V v, float yaw) {
    const float s = std::sin(yaw), c = std::cos(yaw);
    return {c*v.x + s*v.z, -s*v.x + c*v.z};
}
} // namespace

bool Valid(const Settings& s) noexcept {
    const auto& w = s.window;
    return std::isfinite(w.startSeconds) && std::isfinite(w.endSeconds) && w.startSeconds >= 0 &&
        w.endSeconds <= 600 && w.endSeconds - w.startSeconds >= 0.1 - timeTolerance &&
        Finite(Read(w.markerOffsetXZ)) && Length(Read(w.markerOffsetXZ)) <= 10 &&
        std::isfinite(w.markerYawOffset) && std::abs(w.markerYawOffset) <= tau * 0.5F + 1.e-6F &&
        std::isfinite(s.maxTranslation) && s.maxTranslation >= 0 && s.maxTranslation <= 3 &&
        std::isfinite(s.maxYaw) && s.maxYaw >= 0 && s.maxYaw <= tau * 0.5F + 1.e-6F &&
        std::isfinite(s.positionTolerance) && s.positionTolerance >= 0.001F && s.positionTolerance <= 0.1F &&
        std::isfinite(s.yawTolerance) && s.yawTolerance >= 0.001F && s.yawTolerance <= 0.35F;
}

AeGraphWarpOutput Step(const Settings& s, State& state, const AeGraphWarpStep& f) noexcept {
    AeGraphWarpOutput out{};
    const auto result = [&](AeGraphWarpStatus status) {
        state.status = status;
        out.status = status;
        return out;
    };
    if (f.valid == 0 || !Valid(s) || f.clip == 0 || !std::isfinite(f.before) || !std::isfinite(f.now) ||
        f.now < f.before || !std::isfinite(f.deltaSeconds) || f.deltaSeconds <= 0 || f.deltaSeconds > 0.1F ||
        !Finite(Read(f.actorXZ)) || !Finite(Read(f.targetXZ)) || !Finite(Read(f.rawBeforeXZ)) ||
        !Finite(Read(f.rawNowXZ)) || !Finite(Read(f.rawEndXZ)) || !std::isfinite(f.actorYaw) ||
        !std::isfinite(f.targetYaw) || !std::isfinite(f.skeletonYaw) ||
        !std::isfinite(f.skeletonScale) || f.skeletonScale < 0.0001F) {
        if (state.active || state.verifying) {
            state.active = state.verifying = false;
            return result(AE_GRAPH_WARP_BLOCKED);
        }
        return result(state.status == AE_GRAPH_WARP_BLOCKED ? AE_GRAPH_WARP_BLOCKED : AE_GRAPH_WARP_UNAVAILABLE);
    }
    if (state.clip != f.clip || f.before + timeTolerance < state.lastTime) {
        state = {};
        state.clip = f.clip;
    }
    state.lastTime = f.now;
    const auto& w = s.window;
    const V actual = Read(f.actorXZ);
    const V target = Read(f.targetXZ);
    if (!state.active) {
        if (f.now < w.startSeconds)
            return result(AE_GRAPH_WARP_WAITING);
        if (state.status == AE_GRAPH_WARP_ALIGNED) {
            const bool stillAtMarker = Length(target - Read(state.targetXZ)) <= 0.001F &&
                std::abs(Wrap(f.targetYaw - state.targetYaw)) <= 0.001F &&
                Length(actual - target) <= s.positionTolerance &&
                std::abs(Wrap(f.actorYaw - f.targetYaw)) <= s.yawTolerance;
            return result(stillAtMarker ? AE_GRAPH_WARP_ALIGNED : AE_GRAPH_WARP_BLOCKED);
        }
        if (state.status == AE_GRAPH_WARP_BLOCKED || state.status == AE_GRAPH_WARP_OUT_OF_RANGE)
            return result(state.status);
        // Never start from a seek into a window or a tick across the whole window.
        if (f.before > w.startSeconds + timeTolerance || f.now >= w.endSeconds)
            return result(AE_GRAPH_WARP_UNAVAILABLE);
        state.active = true;
        state.startYaw = state.lastYaw = f.actorYaw;
        state.basisYaw = f.skeletonYaw;
        state.basisScale = f.skeletonScale;
        state.targetYaw = f.targetYaw;
        state.yawDelta = Wrap(f.targetYaw - f.actorYaw);
        Write(state.startXZ, actual);
        Write(state.expectedXZ, actual);
        Write(state.sourceXZ, Read(f.rawBeforeXZ));
        Write(state.targetXZ, target);
        const V naturalEnd = actual + Rotate((Read(f.rawEndXZ) - Read(f.rawBeforeXZ)) * f.skeletonScale, f.skeletonYaw);
        const V correction = target - naturalEnd;
        if (!Finite(correction) || Length(correction) > s.maxTranslation || std::abs(state.yawDelta) > s.maxYaw) {
            state.active = false;
            return result(AE_GRAPH_WARP_OUT_OF_RANGE);
        }
        Write(state.correctionXZ, correction);
    }
    // Verify the controller's achieved position, not the previous request. Do
    // not accumulate catch-up displacement or keep chasing a moved prop.
    if (Length(target - Read(state.targetXZ)) > 0.001F || std::abs(Wrap(f.targetYaw-state.targetYaw)) > 0.001F ||
        Length(actual - Read(state.expectedXZ)) > s.positionTolerance ||
        std::abs(Wrap(f.actorYaw - state.lastYaw)) > s.yawTolerance) {
        state.active = state.verifying = false;
        return result(AE_GRAPH_WARP_BLOCKED);
    }
    if (state.verifying) {
        state.active = state.verifying = false;
        return result(Length(actual - target) <= s.positionTolerance &&
            std::abs(Wrap(f.actorYaw - f.targetYaw)) <= s.yawTolerance ? AE_GRAPH_WARP_ALIGNED : AE_GRAPH_WARP_BLOCKED);
    }
    const bool last = f.now >= w.endSeconds;
    const V raw = last ? Read(f.rawEndXZ) : Read(f.rawNowXZ);
    const float t = Ease(f.now, w);
    const V destination = Read(state.startXZ) + Rotate((raw - Read(state.sourceXZ)) * state.basisScale, state.basisYaw)
            + Read(state.correctionXZ) * t;
    const V command = destination - Read(state.expectedXZ);
    if (!Finite(command)) {
        state.active = false;
        return result(AE_GRAPH_WARP_BLOCKED);
    }
    state.lastYaw = out.yaw = Wrap(state.startYaw + state.yawDelta * t);
    Write(state.expectedXZ, destination);
    Write(out.moveXZ, command);
    state.verifying = last;
    return result(AE_GRAPH_WARP_MOVING);
}
} // namespace AE::MotionWarping
