// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_pose.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace AE::MotionRig {
using namespace detail;

SolveStatus ApplyPlantedTurn(AeGraphPose &pose, const PlantedTurnSettings &s, PlantedTurnState &state,
                             float deltaSeconds) noexcept {
    if (!std::isfinite(s.weight) || s.weight < 0.0F || s.weight > 1.0F ||
        !std::isfinite(deltaSeconds) || deltaSeconds < 0.0F ||
        !Finite(s.up, 3) || !Finite(s.forward, 3) ||
        !std::isfinite(s.startDegrees) || s.startDegrees < 0.0F || s.startDegrees >= 150.0F ||
        !std::isfinite(s.maxDegrees) || s.maxDegrees < 0.0F || s.maxDegrees > 45.0F ||
        !std::isfinite(s.speedDegrees) || s.speedDegrees <= 0.0F || s.speedDegrees > 360.0F ||
        (s.step && (!std::isfinite(s.stepTrigger) || s.stepTrigger < 4.0F || s.stepTrigger > 30.0F ||
                    !std::isfinite(s.stepHeight) || s.stepHeight <= 0.0F || s.stepHeight > 0.15F ||
                    !std::isfinite(s.stepDuration) || s.stepDuration < 0.15F || s.stepDuration > 1.0F)))
        return SolveStatus::InvalidSettings;
    const V up = Unit(ReadV(s.up)), localForward = Unit(ReadV(s.forward));
    if (Length(up) < epsilon || Length(localForward) < epsilon)
        return SolveStatus::InvalidSettings;
    if (s.weight == 0.0F || s.maxDegrees == 0.0F) {
        if (deltaSeconds > 0.0F)
            state = {};
        return SolveStatus::Disabled;
    }
    const auto* look = pose.structSize >= offsetof(AeGraphPose, lookTarget) + sizeof(pose.lookTarget)
        ? pose.lookTarget : nullptr;
    if (look && (look->structSize < sizeof(AeGraphLookTarget) || look->valid != 1U ||
                 !Finite(look->position, 3) || !std::isfinite(look->alpha) ||
                 look->alpha <= 0.F || look->alpha > 1.F)) {
        if (deltaSeconds > 0.F)
            state = {};
        return SolveStatus::MissingTarget;
    }
    const float weight = s.weight * (look ? look->alpha : 1.F);
    Frames world{};
    const auto frames = ReadFrames(pose, world);
    if (frames != SolveStatus::Applied)
        return frames;
    const int pelvis = FindUnique(pose, s.pelvis);
    const int target = look ? look->targetBone : FindUnique(pose, s.target);
    if (pelvis < 0)
        return SolveStatus::MissingBone;
    if (!look && target < 0) {
        if (deltaSeconds > 0.F)
            state = {};
        return SolveStatus::MissingTarget;
    }
    if (target < -1 || target >= static_cast<int>(pose.boneCount) ||
        (target >= 0 && IsInChain(pose, target, pelvis))) {
        if (deltaSeconds > 0.F)
            state = {};
        return SolveStatus::InvalidSkeleton;
    }

    struct Leg {
        int thigh, shin, ankle;
        float upperLength, lowerLength;
    };
    Leg legs[2]{};
    for (int i = 0; i < 2; ++i) {
        auto &l = legs[i];
        l = {FindUnique(pose, s.thigh[i]), FindUnique(pose, s.shin[i]), FindUnique(pose, s.foot[i]), 0.0F, 0.0F};
        if (l.thigh < 0 || l.shin < 0 || l.ankle < 0)
            return SolveStatus::MissingBone;
        if (l.thigh == pelvis || !IsInChain(pose, l.thigh, pelvis) ||
            pose.bones[l.shin].parent != l.thigh || pose.bones[l.ankle].parent != l.shin)
            return SolveStatus::InvalidSkeleton;
        l.upperLength = Length(world[l.shin].position - world[l.thigh].position);
        l.lowerLength = Length(world[l.ankle].position - world[l.shin].position);
        if (l.upperLength <= epsilon || l.lowerLength <= epsilon || !std::isfinite(l.upperLength + l.lowerLength))
            return SolveStatus::InvalidSkeleton;
    }
    if (IsInChain(pose, legs[0].thigh, legs[1].thigh) || IsInChain(pose, legs[1].thigh, legs[0].thigh))
        return SolveStatus::InvalidSkeleton;

    const int stable = look ? look->aimedBone : (s.stabilize.empty() ? -1 : FindUnique(pose, s.stabilize));
    if (look && (stable < 0 || stable >= static_cast<int>(pose.boneCount)))
        return SolveStatus::InvalidSkeleton;
    if (!look && !s.stabilize.empty() && stable < 0)
        return SolveStatus::MissingBone;
    if (stable >= 0 && (stable == pelvis || !IsInChain(pose, stable, pelvis) ||
        IsInChain(pose, stable, legs[0].thigh) || IsInChain(pose, stable, legs[1].thigh) ||
        IsInChain(pose, legs[0].thigh, stable) || IsInChain(pose, legs[1].thigh, stable)))
        return SolveStatus::InvalidSkeleton;

    const auto &root = world[pelvis];
    const auto flat = [&](V v) { return v - up * Dot(v, up); };
    const V from = Unit(flat(Rotate(root.rotation, localForward)));
    const V goal = look ? ReadV(look->position) : world[target].position;
    const V to = Unit(flat(goal - root.position));
    constexpr float rad = std::numbers::pi_v<float> / 180.0F;
    const float heading = std::atan2(Dot(up, Cross(from, to)), Dot(from, to));
    const float magnitude = std::abs(heading);
    const float rear = std::clamp((magnitude - 150.0F * rad) / (29.0F * rad), 0.0F, 1.0F);
    const float rearFade = 1.0F - rear * rear * (3.0F - 2.0F * rear);
    const float contribution = std::max(0.0F, magnitude - s.startDegrees * rad);
    const float desired = std::copysign(std::min(contribution, s.maxDegrees * rad) * weight * rearFade, heading);
    PlantedTurnState next = state; // A rejected candidate must not advance a step.
    const float dt = std::min(deltaSeconds, 0.1F);
    const float maxChange = dt * s.speedDegrees * rad;
    const auto moveYaw = [&](float previous) {
        return std::clamp(previous + std::clamp(desired - previous, -maxChange, maxChange),
                          -s.maxDegrees * weight * rad, s.maxDegrees * weight * rad);
    };
    struct AnkleGoal { V position; Q rotation; };
    const std::array<AnkleGoal, 2> incoming{{
        {world[legs[0].ankle].position, world[legs[0].ankle].rotation},
        {world[legs[1].ankle].position, world[legs[1].ankle].rotation}}};
    std::array<AnkleGoal, 2> feet = incoming;
    const auto canPlant = [&](float yaw, const std::array<AnkleGoal, 2> &goals,
                              int guardFoot = -1, float guard = 0.0F) {
        const Q turn = AxisTurn(up, yaw);
        for (int i = 0; i < 2; ++i) {
            const auto &l = legs[i];
            const V newThigh = root.position + Rotate(turn, world[l.thigh].position - root.position);
            const float d = Length(goals[i].position - newThigh);
            const float margin = epsilon + (i == guardFoot ? guard : 0.0F);
            if (d < std::abs(l.upperLength - l.lowerLength) + margin ||
                d > l.upperLength + l.lowerLength - margin)
                return false;
        }
        return true;
    };
    bool stepBlocked = false;
    if (s.step) {
        // This node has no terrain queries or entity motion. Let authored
        // locomotion take over rather than pulling its moving feet back.
        bool changed = next.stanceReady &&
            (Length(root.position - ReadV(next.pelvisOrigin)) > 0.003F ||
             std::abs(Dot(root.rotation, ReadQ(next.pelvisRotation))) < 0.99996F);
        for (int i = 0; next.stanceReady && i < 2; ++i)
            changed = changed || Length(incoming[i].position - ReadV(next.ankleOrigin[i])) > 0.003F ||
                std::abs(Dot(incoming[i].rotation, ReadQ(next.ankleRotation[i]))) < 0.99996F;
        const auto writeV = [](float *out, V at) { out[0] = at.x; out[1] = at.y; out[2] = at.z; };
        if (changed) {
            next = {};
            stepBlocked = true;
        }
        if (!next.stanceReady) {
            writeV(next.pelvisOrigin, root.position);
            Write(next.pelvisRotation, root.rotation);
            for (int i = 0; i < 2; ++i) {
                writeV(next.ankleOrigin[i], incoming[i].position);
                Write(next.ankleRotation[i], incoming[i].rotation);
            }
            next.stanceReady = true;
        }
        const V pivot = ReadV(next.pelvisOrigin);
        const V across = flat(ReadV(next.ankleOrigin[0]) - ReadV(next.ankleOrigin[1]));
        const float stanceWidth = Length(across);
        const auto goal = [&](int i, float angle) -> AnkleGoal {
            const Q spin = AxisTurn(up, angle);
            return {pivot + Rotate(spin, ReadV(next.ankleOrigin[i]) - pivot),
                    Normalize(Mul(spin, ReadQ(next.ankleRotation[i])))};
        };
        const auto easeAt = [](float t) { return t*t*(3.0F - 2.0F*t); };
        const auto liftAt = [&](float t) {
            const float arch = std::sin(std::numbers::pi_v<float> * t);
            return s.stepHeight * arch * arch;
        };
        const auto swingAt = [&](int i, float angle, float t) -> AnkleGoal {
            AnkleGoal g = goal(i, next.stanceYaw[i] + (angle - next.stanceYaw[i]) * easeAt(t));
            g.position = g.position + up * liftAt(t);
            return g;
        };
        feet = {goal(0, next.stanceYaw[0]), goal(1, next.stanceYaw[1])};
        // A planted frame precedes every new swing. Start the side shown by
        // the turn; if it is already there, the lagging foot gets its turn.
        if (dt > 0.0F)
            next.settleTime = std::max(0.0F, next.settleTime - dt);
        if (!changed && dt > 0.0F && next.swing < 0 && next.settleTime == 0.0F && stanceWidth > 0.02F) {
            const float targetYaw = desired;
            const float sum = next.stanceYaw[0] + next.stanceYaw[1];
            const int lead = targetYaw >= 0.5F * sum ? 0 : 1;
            for (const int i : {lead, 1 - lead}) {
                const float delta = targetYaw - next.stanceYaw[i];
                if (std::abs(delta) < s.stepTrigger * rad)
                    continue;
                const float land = next.stanceYaw[i] + std::clamp(delta, -30.0F * rad, 30.0F * rad);
                bool feasible = true;
                constexpr int samples = 32;
                const float radius = Length(flat(ReadV(next.ankleOrigin[i]) - pivot));
                const float distancePerRadian = radius * std::abs(land - next.stanceYaw[i]);
                const V side = Rotate(AxisTurn(up, (land + next.stanceYaw[1-i]) * 0.5F), Unit(across));
                for (int sample = 0; sample <= samples && feasible; ++sample) {
                    const float t = static_cast<float>(sample) / samples;
                    const float h = 0.5F / samples;
                    auto planned = feet;
                    planned[i] = swingAt(i, land, t);
                    // Reserve the maximum path excursion between this sample
                    // and any nearby phase: arc length plus vertical travel.
                    const auto excursion = [&](float end) {
                        return distancePerRadian * std::abs(easeAt(end) - easeAt(t)) +
                               std::abs(liftAt(end) - liftAt(t));
                    };
                    const float guard = std::max(excursion(std::max(0.0F, t - h)),
                                                 excursion(std::min(1.0F, t + h)));
                    feasible = Dot(flat(planned[0].position - planned[1].position), side) >
                               0.4F * stanceWidth + guard && canPlant(next.yaw, planned, i, guard);
                }
                if (!feasible) {
                    stepBlocked = true;
                    continue;
                }
                next.swing = i;
                next.swingGoal = land;
                next.swingTime = 0.0F;
                next.swingPelvisYaw = next.yaw;
                break;
            }
        } else if (next.swing >= 0) {
            const int i = next.swing;
            const float newTime = std::min(s.stepDuration, next.swingTime + dt);
            const auto candidate = swingAt(i, next.swingGoal, newTime / s.stepDuration);
            auto planned = feet;
            planned[i] = candidate;
            if (canPlant(next.swingPelvisYaw, planned)) {
                feet = planned;
                next.swingTime = newTime;
                if (newTime >= s.stepDuration) {
                    feet[i] = goal(i, next.swingGoal);
                    next.stanceYaw[i] = next.swingGoal;
                    next.swing = -1;
                    next.settleTime = 0.12F;
                }
            } else {
                // Paused or numerically infeasible frame: keep the exact
                // preceding lifted frame. Never put a foot down by snapping.
                feet[i] = swingAt(i, next.swingGoal, next.swingTime / s.stepDuration);
                stepBlocked = true;
            }
        }
    } else {
        const float priorYaw = next.yaw;
        next = {};
        next.yaw = priorYaw;
    }

    const float previous = std::isfinite(next.yaw) ? next.yaw : 0.0F;
    // A held Editor preview can recompute the pose without consuming time or
    // starting/advancing a step. Live evaluation keeps its normal speed limit.
    const float limited = next.swing >= 0 ? next.swingPelvisYaw
        : (look && deltaSeconds == 0.F ? desired : moveYaw(previous));
    float yaw = limited;
    if (!canPlant(yaw, feet)) {
        // Start from a known feasible angle before searching toward the
        // requested one. With stepped feet, zero is no longer always safe.
        const float anchor = s.step && canPlant(previous, feet) ? previous : 0.0F;
        if (!canPlant(anchor, feet)) {
            if (!s.step || (next.swing < 0 && next.stanceYaw[0] == 0.0F && next.stanceYaw[1] == 0.0F)) {
                if (deltaSeconds > 0.0F) {
                    next.yaw = 0.0F;
                    state = next;
                }
                return SolveStatus::Clamped;
            }
            return SolveStatus::InvalidSkeleton;
        }
        float at = 0.0F, out = 1.0F;
        for (int i = 0; i < 12; ++i) {
            const float mid = (at + out) * 0.5F;
            if (canPlant(anchor + (limited - anchor) * mid, feet))
                at = mid;
            else
                out = mid;
        }
        yaw = anchor + (limited - anchor) * at;
    }
    const bool movedFeet = s.step && (next.swing >= 0 || next.stanceYaw[0] != 0.0F || next.stanceYaw[1] != 0.0F);
    if (std::abs(yaw) <= epsilon && !movedFeet) {
        if (deltaSeconds > 0.0F) {
            next.yaw = 0.0F;
            state = next;
        }
        return stepBlocked || limited != yaw ? SolveStatus::Clamped : SolveStatus::Applied;
    }

    const Q turn = AxisTurn(up, yaw);
    const Q pelvisRotation = Normalize(Mul(turn, root.rotation));
    const int pelvisParentIndex = pose.bones[pelvis].parent;
    const Q pelvisParent = pelvisParentIndex >= 0 ? world[pelvisParentIndex].rotation : Q{};
    Q hipLocal[2], kneeLocal[2], ankleLocal[2];
    for (int i = 0; i < 2; ++i) {
        const auto &l = legs[i];
        const auto &thigh = world[l.thigh], &shin = world[l.shin], &ankle = world[l.ankle];
        const V start = root.position + Rotate(turn, thigh.position - root.position);
        const V toFoot = feet[i].position - start;
        const float d = Length(toFoot);
        const V direction = Unit(toFoot);
        const V originalUpper = shin.position - thigh.position;
        const V originalLower = ankle.position - shin.position;
        const V swingingUpper = Rotate(turn, originalUpper);
        const V swingingLower = Rotate(turn, originalLower);
        V pole = swingingUpper - direction * Dot(swingingUpper, direction);
        if (Length(pole) <= epsilon)
            pole = Perpendicular(direction);
        const float along = (l.upperLength*l.upperLength - l.lowerLength*l.lowerLength + d*d)/(2*d);
        const float height = std::sqrt(std::max(0.0F, l.upperLength*l.upperLength - along*along));
        const V newUpper = direction*along + Unit(pole)*height;
        const V newLower = toFoot - newUpper;
        const Q hipWorld = Normalize(Mul(Between(swingingUpper, newUpper), Mul(turn, thigh.rotation)));
        const Q kneeWorld = Normalize(Mul(Between(swingingLower, newLower), Mul(turn, shin.rotation)));
        const Q parentAfterTurn = Normalize(Mul(turn, world[pose.bones[l.thigh].parent].rotation));
        hipLocal[i] = Normalize(Mul(Inverse(parentAfterTurn), hipWorld));
        kneeLocal[i] = Normalize(Mul(Inverse(hipWorld), kneeWorld));
        ankleLocal[i] = Normalize(Mul(Inverse(kneeWorld), feet[i].rotation));
        for (const Q q : {hipLocal[i], kneeLocal[i], ankleLocal[i]})
            if (!std::isfinite(Dot(q, q)))
                return SolveStatus::InvalidSettings;
    }
    Q stableLocal{};
    if (stable >= 0) {
        // Retain a look solved upstream: re-aiming after the pelvis has moved
        // would evaluate the rear threshold against a different forward axis.
        const Q stableParent = Normalize(Mul(turn, world[pose.bones[stable].parent].rotation));
        stableLocal = Normalize(Mul(Inverse(stableParent), world[stable].rotation));
        if (!std::isfinite(Dot(stableLocal, stableLocal)))
            return SolveStatus::InvalidSettings;
    }
    Write(pose.local[pelvis].rotation, Normalize(Mul(Inverse(pelvisParent), pelvisRotation)));
    if (stable >= 0)
        Write(pose.local[stable].rotation, stableLocal);
    for (int i = 0; i < 2; ++i) {
        const auto &l = legs[i];
        Write(pose.local[l.thigh].rotation, hipLocal[i]);
        Write(pose.local[l.shin].rotation, kneeLocal[i]);
        Write(pose.local[l.ankle].rotation, ankleLocal[i]);
    }
    if (deltaSeconds > 0.0F) {
        next.yaw = yaw;
        state = next;
    }
    return stepBlocked || std::abs(yaw - limited) > epsilon ? SolveStatus::Clamped : SolveStatus::Applied;
}
} // namespace AE::MotionRig
