// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_pose.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <string>
#include <string_view>

namespace AE::MotionRig {
using namespace detail;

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
} // namespace AE::MotionRig
