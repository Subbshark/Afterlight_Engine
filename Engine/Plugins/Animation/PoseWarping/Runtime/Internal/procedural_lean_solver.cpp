// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "procedural_lean_solver.h"
#include "leg_ik.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace AE::PoseWarping {
namespace {
using namespace LegIK;

bool Within(float value, float maximum) noexcept { return value >= 0.F && value <= maximum; }

// Smoothly remove sensor noise. Acceleration has already been transformed by
// the driver. Differencing local velocities here would miss steady turns.
float Target(float acceleration, float deadZone, float strength, float limitDegrees) noexcept {
    constexpr float gravity = 9.81F;
    const float magnitude = std::max(0.F, std::abs(acceleration) - deadZone);
    const float angle = std::atan2(magnitude, gravity) * strength;
    return std::copysign(std::min(angle, limitDegrees * std::numbers::pi_v<float> / 180.F), acceleration);
}

bool Ancestor(const AeGraphPose& pose, int ancestor, int child) noexcept {
    // ResolveFrame has already validated the complete path to the root.
    for (int i = pose.bones[child].parent; i >= 0; i = pose.bones[i].parent)
        if (i == ancestor) return true;
    return false;
}

Quaternion AddSwing(const Frames& frames, const AeGraphPose& pose, int bone,
                    Vector axis, float halfAngle) noexcept {
    const auto parent = frames[pose.bones[bone].parent].rotation;
    const auto v = axis * std::sin(halfAngle);
    const Quaternion swing{v.x, v.y, v.z, std::cos(halfAngle)};
    // Compute both shares in the original parent frames. They are rotations
    // about the same rig-space axis, so their product gives one chest swing
    // even with arbitrarily oriented intermediate spine joints.
    return Multiply(Conjugate(parent), Multiply(swing, frames[bone].rotation));
}

void Write(AeGraphPose& pose, int index, Quaternion q) noexcept {
    auto& r = pose.local[index].rotation;
    r[0] = q.x; r[1] = q.y; r[2] = q.z; r[3] = q.w;
}
} // namespace

bool ValidLeanSettings(const LeanSettings& s) noexcept {
    return !s.hips.empty() && !s.spine.empty() && !s.chest.empty() &&
           s.hips != s.spine && s.hips != s.chest && s.spine != s.chest &&
           Within(s.sideLimit, 35.F) && Within(s.forwardLimit, 35.F) && Within(s.brakeLimit, 35.F) &&
           Within(s.strength, 2.F) && Within(s.turnGain, 2.F) && Within(s.accelerationGain, 2.F) &&
           Within(s.brakeGain, 2.F) && Within(s.deadZone, 5.F) && Within(s.spineShare, 1.F) &&
           Within(s.response, 2.F) && Within(s.recovery, 2.F);
}

LeanStatus ApplyProceduralLean(AeGraphPose& pose, const LeanSettings& s, const LeanInput& in,
                               LeanState& state, float dt) noexcept {
    const auto clear = [&](LeanStatus why) { state = {}; return why; };
    if (!ValidLeanSettings(s) || !Within(in.weight, 1.F) ||
        !std::isfinite(in.lateral) || !std::isfinite(in.forward) || !std::isfinite(dt) || dt < 0.F)
        return clear(LeanStatus::InvalidInput);
    if (in.weight == 0.F || s.strength == 0.F) return clear(LeanStatus::Disabled);
    if (!in.manual && (in.reset || dt > .25F)) return clear(LeanStatus::Reset);
    if (pose.structSize < offsetof(AeGraphPose, restLocal) || !pose.bones || !pose.local ||
        pose.boneCount == 0 || pose.boneCount > kMaxBones) return clear(LeanStatus::InvalidRig);
    const int hips = FindUniqueBone(pose, s.hips);
    const int spine = FindUniqueBone(pose, s.spine);
    const int chest = FindUniqueBone(pose, s.chest);
    Frames frames{};
    if (hips < 0 || spine < 0 || chest < 0 || !ResolveFrame(pose, frames, chest) ||
        !Ancestor(pose, spine, chest) || !Ancestor(pose, hips, spine)) return clear(LeanStatus::InvalidRig);

    // A wrongly assigned thigh and shin also form a chain below the hips.
    // Reject descending chains using the upright bind pose, never a bent clip.
    if (pose.structSize >= offsetof(AeGraphPose, restLocal) + sizeof(pose.restLocal) && pose.restLocal) {
        Frames rest{};
        if (!ResolveFrame(pose, rest, chest, pose.restLocal) ||
            rest[spine].position.y < rest[hips].position.y - kEpsilon ||
            rest[chest].position.y <= rest[hips].position.y + kEpsilon)
            return clear(LeanStatus::InvalidRig);
    }

    if (state.spine != spine || state.chest != chest) state = {0.F, 0.F, spine, chest};
    const bool braking = in.forward < 0.F;
    const float pitch = Target(in.forward, s.deadZone, s.strength * (braking ? s.brakeGain : s.accelerationGain),
                               braking ? s.brakeLimit : s.forwardLimit);
    const float roll = -Target(in.lateral, s.deadZone, s.strength * s.turnGain, s.sideLimit);
    const bool neutral = pitch == 0.F && roll == 0.F;
    const float tau = neutral ? s.recovery : s.response;
    const float blend = in.manual ? 1.F : dt == 0.F ? 0.F : tau == 0.F ? 1.F : -std::expm1(-dt / tau);
    state.pitch = std::lerp(state.pitch, pitch, blend);
    state.roll = std::lerp(state.roll, roll, blend);
    const float angle = std::hypot(state.pitch, state.roll);
    if (angle < kEpsilon) {
        state.pitch = state.roll = 0.F;
        return LeanStatus::Neutral;
    }
    const Vector axis{state.pitch / angle, 0.F, state.roll / angle};
    constexpr float maxSwing = 35.F * std::numbers::pi_v<float> / 180.F;
    const float half = .5F * std::min(angle, maxSwing) * in.weight;
    auto lower = AddSwing(frames, pose, spine, axis, half * s.spineShare);
    auto upper = AddSwing(frames, pose, chest, axis, half * (1.F - s.spineShare));
    if (!Normalize(lower) || !Normalize(upper)) return clear(LeanStatus::InvalidRig);
    if (s.spineShare > 0.F) Write(pose, spine, lower);
    if (s.spineShare < 1.F) Write(pose, chest, upper);
    return in.manual ? LeanStatus::Preview : LeanStatus::Applied;
}
} // namespace AE::PoseWarping
