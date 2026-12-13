// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_pose.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace AE::MotionRig {
using namespace detail;

SolveStatus ApplyEyeFocus(AeGraphPose &pose, const EyeFocusSettings &s, EyeFocusState &state, float dt) noexcept {
    constexpr float radians = std::numbers::pi_v<float> / 180.0F;
    const auto bounded = [](float n, float max) { return n >= 0 && n <= max; };
    const auto unitAxis = [](const float *v) {
        const float n = std::hypot(v[0], v[1], v[2]);
        return n > epsilon && n <= 10.0F;
    };
    const auto clear = [&](SolveStatus status) {
        state = {};
        return status;
    };
    if (!bounded(s.weight, 1) || !bounded(s.yawDegrees, 60) || !bounded(s.pitchDegrees, 45) ||
        !bounded(s.convergenceDegrees, 15) || !bounded(s.response, 120) || !std::isfinite(dt) ||
        !unitAxis(s.forward) || !unitAxis(s.up) || !unitAxis(s.optical[0]) || !unitAxis(s.optical[1]) ||
        s.eye[0].empty() || s.eye[1].empty() || s.eye[0] == s.eye[1] || s.head.empty() || s.target.empty())
        return clear(SolveStatus::InvalidSettings);
    const V forward = Unit(ReadV(s.forward));
    const V right = Unit(Cross(Unit(ReadV(s.up)), forward));
    if (Length(right) < epsilon)
        return clear(SolveStatus::InvalidSettings);
    const V up = Cross(forward, right);
    if (s.weight == 0)
        return clear(SolveStatus::Disabled);
    Frames world;
    const auto frames = ReadFrames(pose, world);
    if (frames != SolveStatus::Applied)
        return clear(frames);
    const int head = FindUnique(pose, s.head);
    const int target = FindUnique(pose, s.target);
    const int eyes[]{FindUnique(pose, s.eye[0]), FindUnique(pose, s.eye[1])};
    if (head < 0 || target < 0 || eyes[0] < 0 || eyes[1] < 0)
        return clear(SolveStatus::MissingBone);
    if (eyes[0] == head || eyes[1] == head || !IsInChain(pose, eyes[0], head) || !IsInChain(pose, eyes[1], head) ||
        IsInChain(pose, eyes[0], eyes[1]) || IsInChain(pose, eyes[1], eyes[0]) || IsInChain(pose, target, head))
        return clear(SolveStatus::InvalidSkeleton);
    const auto invHead = Inverse(world[head].rotation);
    const V span = (world[eyes[1]].position - world[eyes[0]].position) * 0.5F;
    const V half = Rotate(invHead, span);
    const V to = Rotate(invHead, (world[target].position - world[eyes[0]].position) - span);
    const float halfSpacing = Length(half), depth = Dot(to, forward), distance = Length(to);
    if (!std::isfinite(halfSpacing) || !std::isfinite(distance) || halfSpacing <= epsilon)
        return clear(SolveStatus::InvalidSkeleton);

    const float yawMax = s.yawDegrees * radians, pitchMax = s.pitchDegrees * radians;
    const float maxParallax = std::sin(s.convergenceDegrees * radians);
    const auto yawOf = [&](V direction) { return std::atan2(Dot(direction, right), Dot(direction, forward)); };
    const auto pitchOf = [&](V direction) {
        return std::atan2(Dot(direction, up), std::hypot(Dot(direction, forward), Dot(direction, right)));
    };
    const auto direction = [&](float yaw, float pitch) {
        const float c = std::cos(pitch);
        return forward * (c * std::cos(yaw)) + right * (c * std::sin(yaw)) + up * std::sin(pitch);
    };
    EyeFocusState goal{};
    bool limited = true;
    if (depth > epsilon && distance > epsilon) {
        const float yaw = yawOf(to), pitch = pitchOf(to);
        goal.yaw = std::clamp(yaw, -yawMax, yawMax);
        goal.pitch = std::clamp(pitch, -pitchMax, pitchMax);
        // A ball with radius halfSpacing about the virtual point spans at most
        // asin(halfSpacing / distance) from the shared ray. This bounds both
        // eyes even when their axis is not horizontal or the target is lateral.
        goal.inverseDistance = std::min(1.0F / distance, maxParallax / halfSpacing);
        float gate = std::clamp(depth / (distance * 0.15F), 0.0F, 1.0F);
        gate = gate * gate * (3.0F - 2.0F * gate);
        goal.influence = gate;
        limited = yaw != goal.yaw || pitch != goal.pitch || gate < 1.0F ||
                  (maxParallax > 0 && goal.inverseDistance < 1.0F / distance);
    }
    if (!state.ready) {
        state = goal; // Graph initialization/scrubbing may evaluate at time zero.
        state.ready = true;
    } else if (dt > 0) {
        const float alpha = s.response == 0 ? 1.0F : -std::expm1(-s.response * std::min(dt, 0.25F));
        const auto ease = [alpha](float from, float to) {
            const float result = std::lerp(from, to, alpha);
            return std::abs(result - to) < epsilon ? to : result;
        };
        state.yaw = ease(state.yaw, goal.yaw);
        state.pitch = ease(state.pitch, goal.pitch);
        state.inverseDistance = ease(state.inverseDistance, goal.inverseDistance);
        state.influence = ease(state.influence, goal.influence);
    }
    if (state.influence <= 0)
        return limited ? SolveStatus::Clamped : SolveStatus::Applied;
    const V common = direction(std::clamp(state.yaw, -yawMax, yawMax), std::clamp(state.pitch, -pitchMax, pitchMax));
    const V parallax = half * std::clamp(state.inverseDistance, 0.0F, maxParallax / halfSpacing);
    for (int i = 0; i < 2; ++i) {
        const int eye = eyes[i];
        const V sight = common + parallax * (i == 0 ? 1.0F : -1.0F);
        const Q eyeWorld = world[eye].rotation;
        const V visibleAxis = Rotate(eyeWorld, Unit(ReadV(s.optical[i])));
        const Q delta = Between(visibleAxis, Rotate(world[head].rotation, sight));
        const Q solved = Mul(Inverse(world[pose.bones[eye].parent].rotation), Mul(delta, eyeWorld));
        Write(pose.local[eye].rotation, Blend(Normalize(ReadQ(pose.local[eye].rotation)), Normalize(solved),
                                              s.weight * state.influence));
    }
    return limited ? SolveStatus::Clamped : SolveStatus::Applied;
}
} // namespace AE::MotionRig
