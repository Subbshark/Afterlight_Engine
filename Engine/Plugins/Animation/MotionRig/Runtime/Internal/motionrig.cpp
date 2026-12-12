// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <cstdint>
#include <numbers>
#include <limits>
#include <optional>
#include <string_view>

namespace AE::MotionRig {
namespace {
constexpr float epsilon = 1.0e-6F;
// Matrix decomposition during animation export can introduce a few ppm of
// axis drift even when the authored joint scale is uniform.
constexpr float uniformScaleTolerance = 1.0e-5F;
struct V {
    float x{}, y{}, z{};
};
struct Q {
    float x{}, y{}, z{}, w{1};
};
V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V Cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Length(V a) { return std::sqrt(Dot(a, a)); }
V Unit(V a) {
    const float n = Length(a);
    return n > epsilon ? a * (1 / n) : V{};
}
V ReadV(const float *a) { return {a[0], a[1], a[2]}; }
Q ReadQ(const float *a) { return {a[0], a[1], a[2], a[3]}; }
float Dot(Q a, Q b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
Q Normalize(Q a) {
    const float s = 1 / std::sqrt(Dot(a, a));
    return {a.x * s, a.y * s, a.z * s, a.w * s};
}
Q Inverse(Q a) { return {-a.x, -a.y, -a.z, a.w}; }
Q Mul(Q a, Q b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
V Rotate(Q q, V v) {
    const V t = Cross({q.x, q.y, q.z}, v) * 2;
    return v + t * q.w + Cross({q.x, q.y, q.z}, t);
}
V Perpendicular(V v) {
    const V axis = std::abs(v.x) < 0.7F ? V{1, 0, 0} : V{0, 1, 0};
    return Unit(Cross(v, axis));
}
Q Between(V a, V b) {
    a = Unit(a);
    b = Unit(b);
    const float d = std::clamp(Dot(a, b), -1.0F, 1.0F);
    if (d < -0.999999F) {
        const V axis = Perpendicular(a);
        return {axis.x, axis.y, axis.z, 0};
    }
    const V c = Cross(a, b);
    return Normalize({c.x, c.y, c.z, 1 + d});
}
Q Blend(Q a, Q b, float t) {
    float d = Dot(a, b);
    if (d < 0) {
        b = {-b.x, -b.y, -b.z, -b.w};
        d = -d;
    }
    float x = 1 - t, y = t;
    if (d < 0.9995F) {
        const float angle = std::acos(std::clamp(d, 0.0F, 1.0F));
        x = std::sin((1 - t) * angle) / std::sin(angle);
        y = std::sin(t * angle) / std::sin(angle);
    }
    return Normalize({a.x * x + b.x * y, a.y * x + b.y * y, a.z * x + b.z * y, a.w * x + b.w * y});
}
void Write(float *out, Q q) {
    out[0] = q.x;
    out[1] = q.y;
    out[2] = q.z;
    out[3] = q.w;
}
bool Finite(const float *a, int count) {
    for (int i = 0; i < count; ++i)
        if (!std::isfinite(a[i]))
            return false;
    return true;
}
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
float SquaredDistanceToSegment(V at, V from, V to) {
    const V segment = to - from;
    const float size = Dot(segment, segment);
    const float t = size > epsilon * epsilon ? std::clamp(Dot(at - from, segment) / size, 0.0F, 1.0F) : 0.0F;
    const V offset = at - (from + segment * t);
    return Dot(offset, offset);
}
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

struct Global {
    V position;
    Q rotation;
    float scale{1};
};

using Frames = std::array<Global, 256>;
SolveStatus ReadFrames(const AeGraphPose &pose, Frames &global) {
    if (pose.structSize < offsetof(AeGraphPose, restLocal) || pose.boneCount == 0 || pose.boneCount > global.size() ||
        !pose.bones || !pose.local)
        return SolveStatus::InvalidSkeleton;
    for (std::uint32_t i = 0; i < pose.boneCount; ++i) {
        const auto &bone = pose.bones[i];
        const auto &local = pose.local[i];
        if (!bone.name || bone.parent < -1 || bone.parent >= static_cast<int>(i) || !Finite(local.position, 3) ||
            !Finite(local.rotation, 4) || !Finite(local.scale, 3) ||
            !std::isfinite(Dot(ReadQ(local.rotation), ReadQ(local.rotation))) ||
            Dot(ReadQ(local.rotation), ReadQ(local.rotation)) < epsilon)
            return SolveStatus::InvalidSkeleton;
        const auto [smallest, largest] = std::minmax({local.scale[0], local.scale[1], local.scale[2]});
        if (smallest <= epsilon || largest - smallest > uniformScaleTolerance * largest)
            return SolveStatus::UnsupportedScale;
        const float scale = local.scale[0] + (local.scale[1] - local.scale[0]) / 3.0F +
                            (local.scale[2] - local.scale[0]) / 3.0F;
        auto &out = global[i];
        out = {ReadV(local.position), Normalize(ReadQ(local.rotation)), scale};
        if (bone.parent >= 0) {
            const auto &parent = global[bone.parent];
            out.position = parent.position + Rotate(parent.rotation, out.position * parent.scale);
            out.rotation = Normalize(Mul(parent.rotation, out.rotation));
            out.scale *= parent.scale;
        }
        if (!std::isfinite(out.scale) || !std::isfinite(Dot(out.position, out.position)))
            return SolveStatus::InvalidSkeleton;
    }
    return SolveStatus::Applied;
}
Q AxisTurn(V unitAxis, float radians) {
    const float s = std::sin(radians * 0.5F);
    return {unitAxis.x * s, unitAxis.y * s, unitAxis.z * s, std::cos(radians * 0.5F)};
}
int FindUnique(const AeGraphPose &pose, const std::string &name) {
    int found = -1;
    for (std::uint32_t i = 0; i < pose.boneCount; ++i) {
        if (name != pose.bones[i].name)
            continue;
        if (found >= 0)
            return -1;
        found = static_cast<int>(i);
    }
    return found;
}
bool IsInChain(const AeGraphPose &pose, int index, int ancestor) {
    for (int i = index; i >= 0; i = pose.bones[i].parent)
        if (i == ancestor)
            return true;
    return false;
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
    Frames world{};
    const auto frames = ReadFrames(pose, world);
    if (frames != SolveStatus::Applied)
        return frames;
    const int pelvis = FindUnique(pose, s.pelvis), target = FindUnique(pose, s.target);
    if (pelvis < 0 || target < 0)
        return SolveStatus::MissingBone;
    if (IsInChain(pose, target, pelvis))
        return SolveStatus::InvalidSkeleton;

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

    const int stable = s.stabilize.empty() ? -1 : FindUnique(pose, s.stabilize);
    if (!s.stabilize.empty() && stable < 0)
        return SolveStatus::MissingBone;
    if (stable >= 0 && (stable == pelvis || !IsInChain(pose, stable, pelvis) ||
        IsInChain(pose, stable, legs[0].thigh) || IsInChain(pose, stable, legs[1].thigh) ||
        IsInChain(pose, legs[0].thigh, stable) || IsInChain(pose, legs[1].thigh, stable)))
        return SolveStatus::InvalidSkeleton;

    const auto &root = world[pelvis];
    const auto flat = [&](V v) { return v - up * Dot(v, up); };
    const V from = Unit(flat(Rotate(root.rotation, localForward)));
    const V to = Unit(flat(world[target].position - root.position));
    constexpr float rad = std::numbers::pi_v<float> / 180.0F;
    const float heading = std::atan2(Dot(up, Cross(from, to)), Dot(from, to));
    const float magnitude = std::abs(heading);
    const float rear = std::clamp((magnitude - 150.0F * rad) / (29.0F * rad), 0.0F, 1.0F);
    const float rearFade = 1.0F - rear * rear * (3.0F - 2.0F * rear);
    const float contribution = std::max(0.0F, magnitude - s.startDegrees * rad);
    const float desired = std::copysign(std::min(contribution, s.maxDegrees * rad) * s.weight * rearFade, heading);
    PlantedTurnState next = state; // A rejected candidate must not advance a step.
    const float dt = std::min(deltaSeconds, 0.1F);
    const float maxChange = dt * s.speedDegrees * rad;
    const auto moveYaw = [&](float previous) {
        return std::clamp(previous + std::clamp(desired - previous, -maxChange, maxChange),
                          -s.maxDegrees * s.weight * rad, s.maxDegrees * s.weight * rad);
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
    const float limited = next.swing >= 0 ? next.swingPelvisYaw : moveYaw(previous);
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

namespace {
constexpr int gripJoints = GripJoints;
struct FingerChain {
    std::array<int, gripJoints> index{};
    int size{};
};
bool ContainsInsensitive(std::string_view name, std::string_view token) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; };
    return std::search(name.begin(), name.end(), token.begin(), token.end(),
                       [&](char a, char b) { return lower(a) == b; }) != name.end();
}
int FingerName(std::string_view name) {
    constexpr std::array names{"thumb", "index", "middle", "ring", "pinky"};
    // Exclude scaffolding that must not be rotated as a finger joint.
    if (ContainsInsensitive(name, "tip") || ContainsInsensitive(name, "end") ||
        ContainsInsensitive(name, "leaf") || ContainsInsensitive(name, "twist") ||
        ContainsInsensitive(name, "meta") || ContainsInsensitive(name, "helper"))
        return -1;
    for (int d = 0; d < GripDigits; ++d)
        if (ContainsInsensitive(name, names[d]))
            return d;
    return ContainsInsensitive(name, "little") ? 4 : -1;
}
FingerChain MapFinger(const AeGraphPose &pose, int hand, int digit, const std::string &overrideRoot) {
    FingerChain chain;
    int root = overrideRoot.empty() ? -1 : FindUnique(pose, overrideRoot);
    if (!overrideRoot.empty() && (root <= hand || !IsInChain(pose, root, hand)))
        return chain;
    if (overrideRoot.empty()) {
        for (int i = hand + 1; i < static_cast<int>(pose.boneCount); ++i) {
            if (FingerName(pose.bones[i].name) != digit || !IsInChain(pose, i, hand))
                continue;
            bool belowNamed = false;
            for (int parent = pose.bones[i].parent; parent != hand; parent = pose.bones[parent].parent)
                belowNamed |= FingerName(pose.bones[parent].name) == digit;
            if (!belowNamed) {
                if (root >= 0) // Ambiguous: use the optional override instead of guessing.
                    return {};
                root = i;
            }
        }
    }
    for (int joint = root; joint >= 0 && chain.size < gripJoints; ) {
        chain.index[chain.size++] = joint;
        int child = -1;
        for (int i = joint + 1; i < static_cast<int>(pose.boneCount); ++i) {
            if (pose.bones[i].parent != joint || FingerName(pose.bones[i].name) != digit)
                continue;
            if (child >= 0)
                return {};
            child = i;
        }
        if (child < 0 && !overrideRoot.empty()) {
            // Arbitrary names are supported for manually mapped, unbranched chains.
            for (int i = joint + 1; i < static_cast<int>(pose.boneCount); ++i) {
                if (pose.bones[i].parent != joint)
                    continue;
                const std::string_view name = pose.bones[i].name;
                if (ContainsInsensitive(name, "tip") || ContainsInsensitive(name, "end") ||
                    ContainsInsensitive(name, "leaf") || ContainsInsensitive(name, "twist") ||
                    ContainsInsensitive(name, "helper"))
                    continue;
                if (child >= 0)
                    return {};
                child = i;
            }
        }
        joint = child;
    }
    return chain.size >= 2 ? chain : FingerChain{};
}
float GripSmooth(float t) {
    t = std::clamp(t, 0.0F, 1.0F);
    return t * t * (3 - 2 * t);
}
float EaseGrip(float current, float goal, float response, float dt) {
    const float t = dt > 0 ? (response == 0 ? 1 : -std::expm1(-response * std::min(dt, 0.25F))) : 0;
    const float result = std::lerp(current, goal, t);
    return std::abs(result - goal) < epsilon ? goal : result;
}
V TipOffset(const AeGraphPose &pose, int distal, V fallback) {
    const float previousLength = Length(ReadV(pose.local[distal].position));
    int found = -1;
    for (std::uint32_t id = static_cast<std::uint32_t>(distal + 1); id < pose.boneCount; ++id) {
        if (pose.bones[id].parent != distal)
            continue;
        const std::string_view name = pose.bones[id].name;
        if (!ContainsInsensitive(name, "tip") && !ContainsInsensitive(name, "end") &&
            !ContainsInsensitive(name, "leaf"))
            continue;
        const float length = Length(ReadV(pose.restLocal[id].position));
        if (!std::isfinite(length) || length < previousLength * 0.15F || length > previousLength * 1.5F)
            continue;
        if (found >= 0)
            return fallback;
        found = static_cast<int>(id);
    }
    return found >= 0 ? ReadV(pose.restLocal[found].position) : fallback;
}
V SteerGripAxis(V prior, V desired, float response, float dt) {
    if (Dot(prior, prior) < epsilon || response == 0)
        return desired;
    if (Dot(desired, desired) < epsilon || dt <= 0)
        return prior;
    constexpr float radians = std::numbers::pi_v<float> / 180;
    const float distance = std::acos(std::clamp(Dot(prior, desired), -1.0F, 1.0F));
    if (distance <= 0.001F)
        return desired;
    const float secs = std::min(dt, 0.25F);
    const float travel = std::min(distance * -std::expm1(-response * secs), 360 * radians * secs);
    V axis = Unit(Cross(prior, desired));
    if (Dot(axis, axis) < epsilon)
        axis = Perpendicular(prior);
    return Unit(Rotate(AxisTurn(axis, travel), prior));
}
struct GripSurface {
    V center, halfExtents;
    Q rotation;
    float radius, height;
    uint32_t shape;
    const AeGraphTargetMesh *mesh = nullptr;

    float SampleMesh(V a, V b, float *nearest = nullptr) const {
        const float start[]{a.x, a.y, a.z}, end[]{b.x, b.y, b.z};
        return mesh->segmentDistance(mesh->context, start, end, nearest);
    }

    float LocalDistance(V p) const {
        if (shape == AE_GRAPH_TARGET_CAPSULE) {
            const float halfBarrel = height * 0.5F - radius;
            p.y -= std::clamp(p.y, -halfBarrel, halfBarrel);
            return Length(p) - radius;
        }
        V d;
        if (shape == AE_GRAPH_TARGET_BOX) {
            d = V{std::abs(p.x), std::abs(p.y), std::abs(p.z)} - halfExtents;
        } else {
            d = {std::hypot(p.x, p.z) - radius, std::abs(p.y) - height * 0.5F, 0};
        }
        const float inside = shape == AE_GRAPH_TARGET_BOX ? std::max({d.x, d.y, d.z}) : std::max(d.x, d.y);
        return Length({std::max(d.x, 0.0F), std::max(d.y, 0.0F), std::max(d.z, 0.0F)}) +
               std::min(inside, 0.0F);
    }
    float PointDistance(V p) const {
        if (mesh)
            return SampleMesh(p, p);
        return shape == AE_GRAPH_TARGET_SPHERE ? Length(p - center) - radius
            : LocalDistance(Rotate(Inverse(rotation), p - center));
    }
    float SegmentDistance(V a, V b) const {
        if (mesh)
            return SampleMesh(a, b);
        if (shape == AE_GRAPH_TARGET_SPHERE)
            return std::sqrt(SquaredDistanceToSegment(center, a, b)) - radius;
        a = Rotate(Inverse(rotation), a - center);
        b = Rotate(Inverse(rotation), b - center);
        // Signed distance to a convex body is convex along the segment. Its 1-Lipschitz
        // bound gives a conservative clearance for the unresolved portion of the search.
        for (int n = 0; n < 15; ++n) {
            const V d = (b - a) * (1.0F / 3.0F);
            const V left = a + d, right = b - d;
            if (LocalDistance(left) <= LocalDistance(right))
                b = right;
            else
                a = left;
        }
        return LocalDistance((a + b) * 0.5F) - Length(b - a) * 0.5F;
    }
    V SteeringPoint(V p) const {
        if (mesh) {
            float nearest[3]{};
            const float distance = SampleMesh(p, p, nearest);
            return std::isfinite(distance) && Finite(nearest, 3) ? ReadV(nearest) : p;
        }
        if (shape != AE_GRAPH_TARGET_CYLINDER && shape != AE_GRAPH_TARGET_CAPSULE)
            return center;
        const V axis = Rotate(rotation, {0, 1, 0});
        const float halfSpan = height * 0.5F - (shape == AE_GRAPH_TARGET_CAPSULE ? radius : 0);
        return center + axis * std::clamp(Dot(p - center, axis), -halfSpan, halfSpan);
    }
};
struct PalmPad {
    V tip;
    float radius{};
};
struct PalmResult {
    V shift{};
    std::array<int, 3> joints{-1, -1, -1};
    std::array<Q, 3> output{};
    bool corrected{};
    bool limited{};
};

// Keep the incoming elbow's bend plane and world wrist rotation. This consumes
// the upstream wrist as a goal, not the upstream node's settings, and preserves
// all joint offsets/scales. It also works directly after a clip.
PalmResult ClearPalm(const AeGraphPose &pose, const GripSettings &settings, PalmClearanceState &state,
                     const Frames &frames, const GripSurface &surface,
                     const std::array<FingerChain, GripDigits> &fingers, int hand, float dt) {
    const int lower = pose.bones[hand].parent;
    const int upper = lower >= 0 ? pose.bones[lower].parent : -1;
    if (upper < 0) {
        state = {};
        return {.limited = true};
    }
    const auto &a = frames[upper];
    const auto &b = frames[lower];
    const auto &wrist = frames[hand];
    const V want = wrist.position;
    const float l1 = Length(b.position - a.position), l2 = Length(want - b.position);
    const float cap = settings.palmTravel * settings.weight;
    if (std::min(l1, l2) <= epsilon || !std::isfinite(l1 + l2) || cap <= epsilon) {
        state = {};
        return {.limited = true};
    }
    std::array<PalmPad, GripDigits> pads{};
    for (std::size_t i = 0; i < fingers.size(); ++i) {
        if (!fingers[i].size)
            continue;
        const V tip = frames[fingers[i].index[0]].position - want;
        const float span = Length(tip);
        if (span > epsilon)
            pads[i] = {tip, span * settings.palmPadRatio + settings.palmClearance};
    }
    if (std::none_of(pads.begin(), pads.end(), [](const PalmPad &pad) { return pad.radius > 0; })) {
        state = {};
        return {.limited = true};
    }
    const auto margin = [&](V position) {
        float clearance = std::numeric_limits<float>::infinity();
        for (const auto &pad : pads) {
            if (pad.radius <= 0)
                continue;
            const float sample = surface.SegmentDistance(position, position + pad.tip);
            if (!std::isfinite(sample))
                return -std::numeric_limits<float>::infinity();
            clearance = std::min(clearance, sample - pad.radius);
        }
        return clearance;
    };
    const V originalHeading = Unit(want - a.position);
    // Stay just off singular full-extension/fold poses; do not clamp a wrist
    // we're not actually correcting.
    const float minimum = std::abs(l1 - l2) + std::min(l1, l2) * 0.0001F;
    const float maximum = l1 + l2 - std::min(l1, l2) * 0.0001F;
    const auto reachable = [&](V p) {
        if (Length(p - want) <= epsilon)
            return want;
        const V offset = p - a.position;
        const float distance = Length(offset);
        const V heading = distance > epsilon ? offset * (1 / distance)
            : Length(originalHeading) > epsilon ? originalHeading : Unit(b.position - a.position);
        return a.position + heading * std::clamp(distance, minimum, maximum);
    };
    constexpr float contactTolerance = 0.00002F;
    const auto allowed = [&](V p) { return Length(p - want) <= cap + epsilon; };
    const AeGraphTargetMotion *motion = pose.structSize >= sizeof(AeGraphPose) ? pose.targetMotion : nullptr;
    const bool hasMotion = motion && Finite(motion->origin, 3) && Finite(motion->signature, 9);
    bool same = hasMotion && state.ready && motion->entity == state.target.entity &&
        motion->geometry == state.target.geometry &&
        std::equal(std::begin(motion->signature), std::end(motion->signature), std::begin(state.target.signature));
    for (std::size_t i = 0; same && i < pads.size(); ++i) {
        // The guarantee is for translating proxies. A changed wrist orientation/
        // animated finger base takes the current-frame recovery path.
        same = Length(pads[i].tip - ReadV(state.tip[i].data())) <= contactTolerance &&
            std::abs(pads[i].radius - state.radius[i]) <= contactTolerance;
    }
    const V previous = ReadV(state.wrist);
    const V carried = same ? previous + ReadV(motion->origin) - ReadV(state.target.origin) : previous;
    const float desiredMargin = margin(want);
    V candidate = want;
    bool swept = false, found = desiredMargin >= 0;
    if (same && margin(carried) >= 0) {
        // In the current prop frame, the previous hand follows the prop's
        // translation. March from that known clear side toward the intended
        // wrist; distance to a fixed surface is 1-Lipschitz for translation.
        // This catches a thin sheet even when both endpoint poses are clear.
        const float blend = state.corrected && desiredMargin >= 0 && dt > 0
            ? EaseGrip(0, 1, settings.response, dt) : 1;
        const V eased = want + (previous - want) * (1 - blend);
        const V goal = Length(eased - want) <= contactTolerance ? want : reachable(eased);
        V safe = carried;
        const float goalMargin = margin(goal);
        for (int step = 0; step < 32; ++step) {
            const float clearance = margin(safe);
            const V direction = goal - safe;
            const float distance = Length(direction);
            if (distance <= epsilon)
                break;
            // The two safe balls can cover the whole interval. In
            // particular, this lets the palm leave a contact without sticking
            // to an outward-moving prop just because its start margin is tiny.
            if (goalMargin >= 0 && clearance + goalMargin >= distance + epsilon) {
                safe = goal;
                break;
            }
            if (clearance <= contactTolerance)
                break;
            const V next = safe + direction * (std::min(clearance - contactTolerance * 0.5F, distance) / distance);
            if (margin(next) < 0)
                break;
            safe = next;
        }
        // A straight arm can be on the reach boundary while the palm is
        // on the contact boundary. A radial clamp alone can re-enter contact.
        // Certify the final leg, or back away into clearance before projecting.
        const auto link = [&](V from, float fromMargin, V to) {
            const float toMargin = margin(to);
            const float step = Length(to - from);
            return fromMargin >= 0 && toMargin >= 0 &&
                (step <= epsilon || fromMargin + toMargin >= step + epsilon);
        };
        candidate = reachable(safe);
        const float safeMargin = margin(safe);
        const float projection = Length(candidate - safe);
        found = allowed(candidate) && link(safe, safeMargin, candidate);
        if (!found && projection > epsilon) {
            const V gradientStep{contactTolerance * 4, 0, 0};
            const V x = gradientStep, y{0, gradientStep.x, 0}, z{0, 0, gradientStep.x};
            const V outward = Unit({margin(safe+x) - margin(safe-x),
                                    margin(safe+y) - margin(safe-y),
                                    margin(safe+z) - margin(safe-z)});
            for (const V direction : {outward, Unit(carried - want)}) {
                if (found || !std::isfinite(Dot(direction, direction)) || Length(direction) <= epsilon)
                    continue;
                for (float retreat = std::max(projection * 2, contactTolerance * 2);
                     retreat <= cap; retreat *= 2) {
                    const V outside = safe + direction * retreat;
                    const V actual = reachable(outside);
                    const float outsideMargin = margin(outside);
                    if (allowed(actual) && link(safe, safeMargin, outside) && link(outside, outsideMargin, actual)) {
                        candidate = actual;
                        found = true;
                        break;
                    }
                }
            }
        }
        swept = true;
    }
    if (!swept && !found && std::isfinite(desiredMargin)) {
        // Spawn/scrub already embedded, or rotation/shape changed: recover
        // within the artist's wrist-travel limit without inventing continuity.
        const V normal = surface.mesh ? Unit(want - surface.SteeringPoint(want)) : Unit(want - surface.center);
        const V up = Rotate(wrist.rotation, {0, 1, 0});
        const V side = Rotate(wrist.rotation, {0, 0, 1});
        const V front = Rotate(wrist.rotation, {1, 0, 0});
        const V dirs[]{normal, normal * -1, up, up * -1, side, side * -1,
                       front, front * -1, originalHeading * -1};
        float best = std::numeric_limits<float>::infinity();
        for (const V direction : dirs) {
            if (Length(direction) <= epsilon)
                continue;
            float blocked = 0;
            for (int i = 1; i <= 8; ++i) {
                float clear = cap * static_cast<float>(i) / 8;
                const auto acceptable = [&](float d) {
                    const V p = reachable(want + direction * d);
                    return allowed(p) && margin(p) >= contactTolerance;
                };
                if (!acceptable(clear)) {
                    blocked = clear;
                    continue;
                }
                for (int refine = 0; refine < 8; ++refine) {
                    const float mid = (clear + blocked) * 0.5F;
                    if (acceptable(mid)) clear = mid;
                    else blocked = mid;
                }
                const V p = reachable(want + direction * clear);
                if (Length(p - want) < best) {
                    best = Length(p - want);
                    candidate = p;
                    found = true;
                }
                break;
            }
        }
    }
    PalmResult result;
    if (found && Length(candidate - want) > epsilon) {
        const V heading = Unit(candidate - a.position);
        const float length = Length(candidate - a.position);
        V bend = b.position - a.position;
        bend = bend - heading * Dot(bend, heading);
        if (Length(bend) < epsilon) {
            bend = Rotate(a.rotation, {0, 1, 0});
            bend = bend - heading * Dot(bend, heading);
        }
        bend = Length(bend) > epsilon ? Unit(bend) : Perpendicular(heading);
        const float along = (l1*l1 - l2*l2 + length*length) / (2 * length);
        const V elbow = a.position + heading * along + bend * std::sqrt(std::max(0.0F, l1*l1 - along*along));
        const Q root = Normalize(Mul(Between(b.position - a.position, elbow - a.position), a.rotation));
        const Q mid = Normalize(Mul(Between(want - b.position, candidate - elbow), b.rotation));
        const Q parent = pose.bones[upper].parent >= 0 ? frames[pose.bones[upper].parent].rotation : Q{};
        result.output = {Normalize(Mul(Inverse(parent), root)), Normalize(Mul(Inverse(root), mid)),
                         Normalize(Mul(Inverse(mid), wrist.rotation))};
        const V achievedElbow = a.position + Rotate(root, ReadV(pose.local[lower].position) * a.scale);
        const V achieved = achievedElbow + Rotate(mid, ReadV(pose.local[hand].position) * b.scale);
        found = allowed(achieved) && Length(achieved - candidate) <= contactTolerance && margin(achieved) >= 0;
        if (found) {
            candidate = achieved;
            result.joints = {upper, lower, hand};
            result.shift = achieved - want;
            result.corrected = true;
        }
    }
    if (found && hasMotion) {
        state.target = *motion;
        state.wrist[0] = candidate.x;
        state.wrist[1] = candidate.y;
        state.wrist[2] = candidate.z;
        for (std::size_t i = 0; i < pads.size(); ++i) {
            state.tip[i] = {pads[i].tip.x, pads[i].tip.y, pads[i].tip.z};
            state.radius[i] = pads[i].radius;
        }
        state.ready = true;
        state.corrected = result.corrected;
    } else if (!same) {
        state = {};
    }
    result.limited = !found;
    return result;
}
struct GripFinger {
    std::array<Q, gripJoints> input{}, straight{};
    std::array<V, gripJoints> offsets{}, flexAxis{};
    std::array<float, gripJoints> angles{}, scales{}, pads{};
    Global parent{};
    V tip{};
    int size{};

    float Evaluate(const GripSurface &surface, float curl, float weight,
                   std::array<Q, gripJoints> *localOut = nullptr) const {
        Global frame = parent;
        float margin = std::numeric_limits<float>::infinity();
        std::array<V, gripJoints + 1> points{};
        for (int i = 0; i < size; ++i) {
            points[i] = frame.position + Rotate(frame.rotation, offsets[i] * frame.scale);
            const Q target = Dot(flexAxis[i], flexAxis[i]) > epsilon
                ? Normalize(Mul(straight[i], AxisTurn(flexAxis[i], curl * angles[i]))) : straight[i];
            const Q local = Blend(input[i], target, weight);
            if (localOut)
                (*localOut)[i] = local;
            frame = {points[i], Normalize(Mul(frame.rotation, local)), scales[i]};
        }
        points[size] = frame.position + Rotate(frame.rotation, tip * frame.scale);
        for (int i = 0; i < size; ++i)
            margin = std::min(margin, surface.SegmentDistance(points[i], points[i + 1]) -
                (surface.mesh ? std::max(pads[i], 0.00025F) : pads[i]));
        return margin;
    }
};
} // namespace

bool ValidGrip(const GripSettings &s) noexcept {
    return !s.hand.empty() && Finite(s.center, 3) && std::isfinite(s.radius) && s.radius > epsilon &&
        std::isfinite(s.approach) && s.approach > epsilon && std::isfinite(s.padRatio) && s.padRatio >= 0 &&
        s.padRatio <= 0.5F && std::isfinite(s.response) && s.response >= 0 && s.response <= 120 &&
        std::isfinite(s.weight) && s.weight >= 0 && s.weight <= 1 &&
        (!s.avoidPalm || (std::isfinite(s.palmTravel) && s.palmTravel > epsilon && s.palmTravel <= 1 &&
         std::isfinite(s.palmPadRatio) && s.palmPadRatio >= 0 && s.palmPadRatio <= 0.5F &&
         std::isfinite(s.palmClearance) && s.palmClearance > epsilon && s.palmClearance <= 0.05F));
}

SolveStatus ApplyGrip(AeGraphPose &pose, const GripSettings &s, GripState &state, float dt, const AeGraphTargetPrimitive *primitive, const AeGraphTargetMesh *mesh) noexcept {
    if (!ValidGrip(s) || !std::isfinite(dt))
        return SolveStatus::InvalidSettings;
    if (s.weight == 0) {
        state = {};
        return SolveStatus::Disabled;
    }
    if (pose.structSize < offsetof(AeGraphPose, targetSphere) || !pose.restLocal)
        return SolveStatus::InvalidSkeleton;
    Frames current;
    const auto status = ReadFrames(pose, current);
    if (status != SolveStatus::Applied)
        return status;
    const int hand = FindUnique(pose, s.hand);
    if (hand < 0)
        return SolveStatus::MissingBone;
    std::array<FingerChain, GripDigits> chains;
    std::array<bool, 256> used{};
    unsigned mapped = 0;
    for (int d = 0; d < GripDigits; ++d) {
        chains[d] = MapFinger(pose, hand, d, s.roots[d]);
        for (int i = 0; i < chains[d].size; ++i) {
            const int joint = chains[d].index[i];
            if (used[joint]) {
                state = {};
                return SolveStatus::InvalidSettings;
            }
            used[joint] = true;
        }
        if (chains[d].size > 0)
            mapped |= 1u << d;
    }
    if (!mapped) {
        state = {};
        return SolveStatus::MissingBone;
    }
    auto joints = state.joints;
    for (int d = 0; d < GripDigits; ++d) {
        joints[d].fill(-1);
        for (int j = 0; j < chains[d].size; ++j)
            joints[d][j] = chains[d].index[j];
    }
    if (state.mapped != mapped || state.joints != joints)
        state = {};
    state.mapped = mapped;
    state.joints = joints;
    GripSurface surface{ReadV(s.center), {}, {}, s.radius, 0, AE_GRAPH_TARGET_SPHERE};
    if (primitive) {
        const Q q = ReadQ(primitive->rotation);
        const float norm = Dot(q, q);
        if (!Finite(primitive->center, 3) || !std::isfinite(norm) || norm <= epsilon ||
            primitive->shape > AE_GRAPH_TARGET_CYLINDER)
            return SolveStatus::InvalidSettings;
        if (primitive->shape == AE_GRAPH_TARGET_BOX) {
            const V h = ReadV(primitive->halfExtents);
            if (!Finite(primitive->halfExtents, 3) || std::min({h.x, h.y, h.z}) <= epsilon)
                return SolveStatus::InvalidSettings;
        } else if (!std::isfinite(primitive->radius) || primitive->radius <= epsilon ||
                   (primitive->shape != AE_GRAPH_TARGET_SPHERE &&
                    (!std::isfinite(primitive->height) || primitive->height <= epsilon ||
                     (primitive->shape == AE_GRAPH_TARGET_CAPSULE && primitive->height < 2 * primitive->radius)))) {
            return SolveStatus::InvalidSettings;
        }
        surface = {ReadV(primitive->center), ReadV(primitive->halfExtents), Normalize(q),
                   primitive->radius, primitive->height, primitive->shape};
    }
    if (mesh && !mesh->segmentDistance)
        return SolveStatus::InvalidSettings;
    surface.mesh = mesh;
    const auto palm = s.avoidPalm ? ClearPalm(pose, s, state.palm, current, surface, chains, hand, dt) : PalmResult{};
    if (!s.avoidPalm)
        state.palm = {};
    state.palmCorrected = palm.corrected;
    state.palmLimited = palm.limited;
    if (palm.corrected)
        for (auto id = static_cast<std::uint32_t>(hand); id < pose.boneCount; ++id)
            if (IsInChain(pose, static_cast<int>(id), hand))
                current[id].position = current[id].position + palm.shift;
    float reach = 0;
    bool palmLimited = palm.limited;
    // The fixed rest local offsets give a reach estimate independent of a clenched input.
    for (const auto &chain : chains) {
        if (chain.size == 0)
            continue;
        const V knuckle = current[chain.index[0]].position;
        float length = Length(knuckle - current[hand].position);
        if (!s.avoidPalm && surface.mesh && length > epsilon &&
            surface.SegmentDistance(current[hand].position, knuckle) < length * 0.12F)
            palmLimited = true;
        for (int i = 1; i < chain.size; ++i)
            length += Length(ReadV(pose.local[chain.index[i]].position)) * current[chain.index[i - 1]].scale;
        const int distal = chain.index[chain.size - 1];
        const V tail = Rotate(Inverse(Normalize(ReadQ(pose.local[distal].rotation))),
                              ReadV(pose.local[distal].position)) * 0.75F;
        length += Length(TipOffset(pose, distal, tail)) * current[distal].scale;
        reach = std::max(reach, length);
    }
    const float palmDistance = surface.PointDistance(current[hand].position);
    if (!std::isfinite(reach) || !std::isfinite(palmDistance) || reach <= epsilon)
        return SolveStatus::InvalidSkeleton;
    const float gap = palmDistance - reach;
    const float goalInfluence = GripSmooth(1 - gap / s.approach);
    const float close = GripSmooth(1 - (gap + reach * 0.22F) / (reach * 0.48F));
    const bool first = !state.ready;
    state.ready = true;
    state.influence = first ? goalInfluence : EaseGrip(state.influence, goalInfluence, s.response, dt);
    state.contacts = 0;
    bool limited = palmLimited;
    bool hasGeometry = false;
    std::array<GripFinger, GripDigits> fingers{};
    for (int d = 0; d < GripDigits; ++d) {
        const auto &chain = chains[d];
        if (!chain.size)
            continue;
        auto &f = fingers[d];
        const int rootParent = pose.bones[chain.index[0]].parent;
        f.parent = current[rootParent];
        f.size = chain.size;
        Global frame = f.parent;
        for (int i = 0; i < f.size; ++i) {
            const int joint = chain.index[i];
            const auto &bind = pose.restLocal[joint];
            const float bindNorm = Dot(ReadQ(bind.rotation), ReadQ(bind.rotation));
            if (!Finite(bind.rotation, 4) || !std::isfinite(bindNorm) || bindNorm < epsilon)
                return SolveStatus::InvalidSkeleton;
            f.offsets[i] = ReadV(pose.local[joint].position);
            f.straight[i] = Normalize(ReadQ(bind.rotation));
            f.input[i] = Normalize(ReadQ(pose.local[joint].rotation));
            f.scales[i] = current[joint].scale;
            const V next = i + 1 < f.size ? ReadV(pose.local[chain.index[i + 1]].position) : f.tip;
            frame.position = frame.position + Rotate(frame.rotation, f.offsets[i] * frame.scale);
            frame.rotation = Normalize(Mul(frame.rotation, f.straight[i]));
            frame.scale = f.scales[i];
            V direction = next;
            if (i + 1 == f.size) {
                // The distal joint has no mandatory tip bone. Extrapolate the previous segment
                // into this joint's rest frame to estimate the fingertip capsule.
                direction = TipOffset(pose, joint, Rotate(Inverse(f.straight[i]), f.offsets[i]) * 0.75F);
                f.tip = direction;
            }
            const float length = Length(direction) * frame.scale;
            if (!std::isfinite(length) || length <= epsilon) {
                f.size = 0;
                break;
            }
            const V toward = Rotate(Inverse(frame.rotation), surface.SteeringPoint(frame.position) - frame.position);
            const V cross = Cross(Unit(direction), Unit(toward));
            const float steering = GripSmooth(Length(cross) / 0.28F);
            auto &saved = state.flex[d][i];
            const V axis = SteerGripAxis(ReadV(saved.data()), Unit(cross), s.response, dt);
            saved = {axis.x, axis.y, axis.z};
            f.flexAxis[i] = axis;
            f.pads[i] = s.padRatio * length;
            constexpr float radians = std::numbers::pi_v<float> / 180;
            constexpr float bend[gripJoints]{62, 92, 65};
            constexpr float opposition[gripJoints]{48, 57, 61};
            f.angles[i] = (d == 0 ? opposition[i] : bend[i]) * radians * steering;
        }
        hasGeometry |= f.size > 0;
    }
    if (!hasGeometry)
        return SolveStatus::InvalidSkeleton;
    if (palm.corrected)
        for (std::size_t i = 0; i < palm.joints.size(); ++i)
            Write(pose.local[palm.joints[i]].rotation, palm.output[i]);
    if (state.influence <= 0) {
        state.curl.fill(0);
        state.flex = {};
        return palmLimited ? SolveStatus::ClearanceLimited : SolveStatus::Applied;
    }
    const float weight = state.influence * s.weight;
    for (int d = 0; d < GripDigits; ++d) {
        const auto &chain = chains[d];
        const auto &f = fingers[d];
        if (!f.size)
            continue;
        const auto clearance = [&](float curl) { return f.Evaluate(surface, curl, weight); };
        float curl = 0;
        float clear = clearance(0);
        // Don't curl a digit fully into empty space before its open pose is near the sphere.
        // Each digit starts wrapping at a different distance, avoiding a hard correction when
        // a moving collider first intersects a previously over-curled finger.
        const float openGap = f.Evaluate(surface, 0, 1);
        const float wrapGoal = std::min(close, GripSmooth(1 - openGap / (reach * 0.55F)));
        const float goal = first ? wrapGoal : EaseGrip(state.curl[d], wrapGoal, s.response, dt);
        if (clear >= 0) {
            // Stop at first surface hit, never pick a pose that passed through the sphere.
            constexpr int samples = 24;
            for (int i = 1; i <= samples; ++i) {
                const float candidate = goal * static_cast<float>(i) / static_cast<float>(samples);
                if (clearance(candidate) >= 0) {
                    curl = candidate;
                    continue;
                }
                float blocked = candidate;
                for (int n = 0; n < 10; ++n) {
                    const float mid = (curl + blocked) * 0.5F;
                    if (clearance(mid) >= 0) curl = mid;
                    else blocked = mid;
                }
                state.contacts |= 1u << d;
                break;
            }
        } else {
            // A moving sphere can touch even the open finger. Try limited extension and
            // report an unresolvable overlap; the finger-only modifier never moves the hand.
            for (int i = 1; i <= 12; ++i) {
                const float test = -0.28F * static_cast<float>(i) / 12.0F;
                const float here = clearance(test);
                if (here > clear) {
                    curl = test;
                    clear = here;
                }
                if (here >= 0)
                    break;
            }
            // An automatic opening can be the thing that intersects an irregular target.
            // Never introduce that overlap when the incoming finger was already clear.
            if (surface.mesh && clear < 0 && f.Evaluate(surface, 0, 0) >= 0) {
                state.curl[d] = 0;
                limited = true;
                continue;
            }
            limited |= clear < 0;
        }
        state.curl[d] = std::max(0.0F, curl);
        std::array<Q, gripJoints> output;
        f.Evaluate(surface, curl, weight, &output);
        for (int i = 0; i < f.size; ++i)
            Write(pose.local[chain.index[i]].rotation, output[i]);
    }
    return limited ? SolveStatus::ClearanceLimited : SolveStatus::Applied;
}

const char *DescribeStatus(SolveStatus s) noexcept {
    switch (s) {
    case SolveStatus::Applied:
        return "Arm solved.";
    case SolveStatus::Clamped:
        return "Target limited by arm reach or elbow bend limits.";
    case SolveStatus::AimUnreachable:
        return "The forward head ray misses the arm reach; input pose preserved.";
    case SolveStatus::ClearanceLimited:
        return "No clear elbow/forearm bend found without moving the hand target; using best clearance.";
    case SolveStatus::Disabled:
        return "Weight is zero; input pose preserved.";
    case SolveStatus::InvalidSettings:
        return "Invalid target, orientation, weight or elbow limits; input pose preserved.";
    case SolveStatus::InvalidSkeleton:
        return "Invalid hierarchy, arm chain or transform; input pose preserved.";
    case SolveStatus::MissingBone:
        return "A configured bone was not found; input pose preserved.";
    case SolveStatus::MissingTarget:
        return "Choose a loaded static mesh or enabled primitive collider; input pose preserved.";
    case SolveStatus::UnsupportedScale:
        return "Positive uniform bone scale is required; input pose preserved.";
    }
    return "Unknown solver status.";
}
} // namespace AE::MotionRig
