// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_pose.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>

namespace AE::MotionRig {
using namespace detail;

namespace {
// Intersect the forward head ray with the shoulder-centered reach shell. Clamp the
// preferred distance along the ray, not radially from the shoulder (which would leave the ray).
std::optional<float> ReachableAimDistance(V fromShoulder, V unitRay, float preferred, float minimum, float maximum) {
    const float center = -Dot(fromShoulder, unitRay);
    const V perpendicular = fromShoulder + unitRay * center;
    const float missSquared = Dot(perpendicular, perpendicular);
    const float outerSquared = maximum * maximum - missSquared;
    if (outerSquared < 0.0F)
        return std::nullopt;
    const float outer = std::sqrt(outerSquared);
    const float low = std::max(0.0F, center - outer), high = center + outer;
    if (high < low)
        return std::nullopt;
    const float distance = std::clamp(preferred, low, high);
    const float innerSquared = minimum * minimum - missSquared;
    if (innerSquared <= 0.0F)
        return distance;
    const float inner = std::sqrt(innerSquared);
    const float before = center - inner, after = center + inner;
    if (distance <= before || distance >= after)
        return distance;
    if (before >= low && (after > high || distance - before <= after - distance))
        return before;
    return after <= high ? std::optional<float>{after} : std::nullopt;
}

struct Sphere {
    V center;
    float radius = 0.0F;
};
struct BendCircle {
    V center, bend, side, tip;
    float radius;
    V At(float angle) const { return center + (bend * std::cos(angle) + side * std::sin(angle)) * radius; }
};
struct ClearanceResult {
    float angle;
    bool limited;
};
// Preserve the wrist and elbow flex: only move the elbow around its analytic bend circle.
ClearanceResult ClearElbow(const BendCircle &circle, const std::array<Sphere, 2> &spheres,
                            const ElbowClearanceState *state, float seconds) {
    constexpr float pi = std::numbers::pi_v<float>;
    constexpr float step = pi / 72.0F;
    const auto wrap = [](float a) { return std::remainder(a, 2.0F * pi); };
    const auto clearance = [&](float angle) {
        const V elbow = circle.At(angle);
        float score = std::numeric_limits<float>::infinity();
        for (const auto &sphere : spheres) {
            if (sphere.radius > 0.0F) {
                score = std::min(score, std::sqrt(SquaredDistanceToSegment(sphere.center, elbow, circle.tip)) - sphere.radius);
            }
        }
        return score;
    };
    const bool hasPrevious = state && state->initialized && std::isfinite(state->bendAngle);
    const float previous = hasPrevious ? wrap(state->bendAngle) : 0.0F;
    const float preferredMargin = clearance(0);
    const float previousMargin = hasPrevious ? clearance(previous) : preferredMargin;
    if (preferredMargin >= 0.0F && std::abs(previous) < epsilon) {
        return {0.0F, false};
    }

    float best = 0.0F, bestMargin = preferredMargin;
    const auto cost = [&](float angle) {
        return std::abs(wrap(angle)) + (hasPrevious ? 0.4F * std::abs(wrap(angle - previous)) : 0.0F);
    };
    const auto consider = [&](float angle) {
        const float margin = clearance(angle);
        if ((margin >= 0.0F && (bestMargin < 0.0F || cost(angle) + 1.0e-5F < cost(best))) ||
            (margin < 0.0F && bestMargin < 0.0F && margin > bestMargin + 1.0e-6F)) {
            best = wrap(angle);
            bestMargin = margin;
        }
    };
    if (preferredMargin < 0.0F) {
        consider(previous);
        for (int n = 1; n <= 72; ++n) {
            consider(static_cast<float>(n) * step);
            if (n < 72) { consider(-static_cast<float>(n) * step); }
        }
        for (float increment = step * 0.5F; increment > step / 256.0F; increment *= 0.5F) {
            const float near = best;
            consider(near + increment);
            consider(near - increment);
        }
    }

    // Ease back toward the guide on the same clear arc, never through a blocker.
    // If a moving proxy already overlaps the previous pose, choose the nearest safe solution now.
    if (hasPrevious && previousMargin >= 0.0F && bestMargin >= 0.0F) {
        const float allowance = std::isfinite(seconds) ? std::clamp(seconds, 0.0F, 0.1F) * pi : 0.0F;
        const float travel = std::clamp(wrap(best - previous), -allowance, allowance);
        const int samples = std::max(1, static_cast<int>(std::ceil(std::abs(travel) / step)));
        float safe = previous;
        for (int k = 1; k <= samples; ++k) {
            const float next = previous + travel * static_cast<float>(k) / static_cast<float>(samples);
            if (clearance(next) < 0.0F) {
                // Stop at the boundary rather than sticking one sample away from it.
                float blocked = next;
                for (int i = 0; i < 8; ++i) {
                    const float midpoint = (safe + blocked) * 0.5F;
                    if (clearance(midpoint) >= 0.0F) { safe = midpoint; }
                    else { blocked = midpoint; }
                }
                break;
            }
            safe = next;
        }
        return {wrap(safe), false};
    }
    return {best, bestMargin < 0.0F};
}
} // namespace

SolveStatus ApplyArm(AeGraphPose &pose, const ArmSettings &s,
                     ElbowClearanceState *clearanceState, float deltaSeconds) noexcept {
    if (!std::isfinite(s.weight) || !Finite(s.target, 3) || !Finite(s.orientation, 4) || !Finite(s.pole, 3) ||
        !std::isfinite(s.minimumBendDegrees) || !std::isfinite(s.maximumBendDegrees) || s.minimumBendDegrees < 0 ||
        s.maximumBendDegrees > 179.9F || s.minimumBendDegrees > s.maximumBendDegrees ||
        Dot(ReadQ(s.orientation), ReadQ(s.orientation)) < epsilon)
        return SolveStatus::InvalidSettings;
    if (s.headAim && (!s.anchored || !Finite(s.aimAxis, 3) || !std::isfinite(s.aimDistance) ||
                      s.aimDistance < 0.0F || !std::isfinite(Length(ReadV(s.aimAxis))) ||
                      Length(ReadV(s.aimAxis)) <= epsilon))
        return SolveStatus::InvalidSettings;
    const auto validProxy = [](const ClearanceProxy &proxy) {
        return std::isfinite(proxy.radius) && proxy.radius >= 0.0F && Finite(proxy.offset, 3) &&
               (proxy.radius == 0.0F || !proxy.bone.empty());
    };
    if (s.avoidBody && (!validProxy(s.face) || !validProxy(s.chest) ||
                        !std::isfinite(s.forearmRadius) || s.forearmRadius < 0.0F))
        return SolveStatus::InvalidSettings;
    if (s.weight <= 0) {
        if (clearanceState) { *clearanceState = {}; }
        return SolveStatus::Disabled;
    }
    Frames global{};
    const auto frames = ReadFrames(pose, global);
    if (frames != SolveStatus::Applied)
        return frames;
    int upper = -1, lower = -1, hand = -1, anchor = -1, poleFrame = -1, face = -1, chest = -1;
    for (std::uint32_t i = 0; i < pose.boneCount; ++i) {
        const auto &bone = pose.bones[i];
        const auto match = [&](const std::string &name, int &index) {
            if (name == bone.name) {
                if (index != -1)
                    return false;
                index = static_cast<int>(i);
            }
            return true;
        };
        if (!match(s.upper, upper) || !match(s.lower, lower) || !match(s.hand, hand) || !match(s.anchor, anchor) ||
            (!s.poleFrame.empty() && !match(s.poleFrame, poleFrame)) ||
            (s.avoidBody && ((s.face.radius > 0 && !match(s.face.bone, face)) ||
                             (s.chest.radius > 0 && !match(s.chest.bone, chest)))))
            return SolveStatus::InvalidSkeleton;
    }
    if (upper < 0 || lower < 0 || hand < 0 || (s.anchored && anchor < 0) ||
        (!s.poleFrame.empty() && poleFrame < 0) ||
        (s.avoidBody && ((s.face.radius > 0 && face < 0) || (s.chest.radius > 0 && chest < 0))))
        return SolveStatus::MissingBone;
    if (upper == lower || lower == hand || upper == hand || pose.bones[lower].parent != upper ||
        pose.bones[hand].parent != lower)
        return SolveStatus::InvalidSkeleton;
    // References inside the solved chain would move with the solve and feed back into its own target.
    for (const int ref : {s.anchored ? anchor : -1, poleFrame, face, chest})
        for (int i = ref; i >= 0; i = pose.bones[i].parent)
            if (i == upper)
                return SolveStatus::InvalidSkeleton;
    V target = ReadV(s.target);
    Q orientation = Normalize(ReadQ(s.orientation));
    if (s.anchored) {
        target = global[anchor].position + Rotate(global[anchor].rotation, target * global[anchor].scale);
        orientation = Normalize(Mul(global[anchor].rotation, orientation));
    }
    const auto &a = global[upper];
    const auto &b = global[lower];
    const auto &c = global[hand];
    const float l1 = Length(b.position - a.position), l2 = Length(c.position - b.position);
    if (!(l1 > epsilon) || !(l2 > epsilon) || !std::isfinite(l1 + l2))
        return SolveStatus::InvalidSkeleton;
    const auto reach = [&](float degrees) {
        return std::sqrt(
            std::max(0.0F, l1 * l1 + l2 * l2 + 2 * l1 * l2 * std::cos(degrees * std::numbers::pi_v<float> / 180)));
    };
    const float minimum = std::max(epsilon, reach(s.maximumBendDegrees));
    const float maximum = std::max(minimum, reach(s.minimumBendDegrees));
    bool aimAdjusted = false;
    if (s.headAim) {
        const auto &head = global[anchor];
        const V forward = Rotate(head.rotation, Unit(ReadV(s.aimAxis)));
        const float preferred = s.aimDistance * head.scale;
        if (!std::isfinite(preferred))
            return SolveStatus::InvalidSettings;
        const auto aimed = ReachableAimDistance(head.position - a.position, forward, preferred, minimum, maximum);
        if (!aimed)
            return SolveStatus::AimUnreachable;
        target = head.position + forward * *aimed;
        aimAdjusted = std::abs(*aimed - preferred) > epsilon;
    }
    const V delta = target - a.position;
    const float requested = Length(delta);
    if (!std::isfinite(requested))
        return SolveStatus::InvalidSettings;
    V direction = requested > epsilon ? delta * (1 / requested) : Unit(c.position - a.position);
    if (Length(direction) < epsilon)
        direction = Unit(b.position - a.position);
    const int poleReference = poleFrame >= 0 ? poleFrame : (s.anchored && s.poleAnchored ? anchor : -1);
    const V pole = poleReference >= 0 ? Rotate(global[poleReference].rotation, ReadV(s.pole)) : ReadV(s.pole);
    V bend = pole - direction * Dot(pole, direction);
    if (Length(bend) < epsilon) {
        const V old = b.position - a.position;
        bend = old - direction * Dot(old, direction);
    }
    bend = Length(bend) > epsilon ? Unit(bend) : Perpendicular(direction);
    const float distance = std::clamp(requested, minimum, maximum);
    const float along = (l1 * l1 - l2 * l2 + distance * distance) / (2 * distance);
    const float height = std::sqrt(std::max(0.0F, l1 * l1 - along * along));
    const V tip = a.position + direction * distance;
    const BendCircle circle{a.position + direction * along, bend, Unit(Cross(direction, bend)), tip, height};
    ClearanceResult adjustment{0.0F, false};
    if (s.avoidBody && (face >= 0 || chest >= 0)) {
        const auto sphere = [&](const int index, const ClearanceProxy &proxy) -> Sphere {
            if (index < 0) { return {}; }
            const auto &frame = global[index];
            return {frame.position + Rotate(frame.rotation, ReadV(proxy.offset) * frame.scale),
                    proxy.radius * frame.scale + s.forearmRadius * b.scale};
        };
        const std::array<Sphere, 2> spheres{sphere(face, s.face), sphere(chest, s.chest)};
        for (const auto &proxy : spheres)
            if (!std::isfinite(proxy.radius) || !std::isfinite(Dot(proxy.center, proxy.center)))
                return SolveStatus::InvalidSettings;
        adjustment = ClearElbow(circle, spheres, clearanceState, deltaSeconds);
    }
    const V elbow = circle.At(adjustment.angle);
    const Q rootGlobal = Normalize(Mul(Between(b.position - a.position, elbow - a.position), a.rotation));
    const Q midGlobal = Normalize(Mul(Between(c.position - b.position, tip - elbow), b.rotation));
    const int parent = pose.bones[upper].parent;
    const Q parentRotation = parent >= 0 ? global[parent].rotation : Q{};
    const Q rootLocal = Normalize(Mul(Inverse(parentRotation), rootGlobal));
    const Q midLocal = Normalize(Mul(Inverse(rootGlobal), midGlobal));
    const Q tipLocal = Normalize(Mul(Inverse(midGlobal), orientation));
    const float weight = std::clamp(s.weight, 0.0F, 1.0F);
    const Q outputs[]{Blend(Normalize(ReadQ(pose.local[upper].rotation)), rootLocal, weight),
                      Blend(Normalize(ReadQ(pose.local[lower].rotation)), midLocal, weight),
                      Blend(Normalize(ReadQ(pose.local[hand].rotation)), tipLocal, weight)};
    for (const Q q : outputs)
        if (!std::isfinite(Dot(q, q)))
            return SolveStatus::InvalidSettings;
    Write(pose.local[upper].rotation, outputs[0]);
    Write(pose.local[lower].rotation, outputs[1]);
    if (s.orientHand)
        Write(pose.local[hand].rotation, outputs[2]);
    if (clearanceState)
        *clearanceState = {adjustment.angle, s.avoidBody && (face >= 0 || chest >= 0)};
    if (adjustment.limited)
        return SolveStatus::ClearanceLimited;
    return aimAdjusted || std::abs(distance - requested) > epsilon ? SolveStatus::Clamped : SolveStatus::Applied;
}
} // namespace AE::MotionRig
