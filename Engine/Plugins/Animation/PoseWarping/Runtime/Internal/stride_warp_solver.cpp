// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "stride_warp_solver.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace AE::PoseWarping {
namespace {

constexpr int kMaxBones = 256;
constexpr float kEpsilon = 1.e-6F;
constexpr float kUniformTolerance = 1.e-4F;
constexpr float kPoleTolerance = 1.e-4F;
constexpr float kMinScale = 0.25F;
constexpr float kMaxScale = 2.5F;
constexpr float kMaxRate = 100.F;
constexpr float kDegToRad = std::numbers::pi_v<float> / 180.F;

struct Vector {
    float x{}, y{}, z{};
};
Vector operator+(Vector a, Vector b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vector operator-(Vector a, Vector b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vector operator*(Vector v, float s) noexcept { return {v.x * s, v.y * s, v.z * s}; }
float Dot(Vector a, Vector b) noexcept { return a.x*b.x + a.y*b.y + a.z*b.z; }
Vector Cross(Vector a, Vector b) noexcept { return {a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x}; }
bool Finite(Vector v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
float Length(Vector v) noexcept { return std::sqrt(Dot(v, v)); }
bool Normalize(Vector& v, float tolerance = kEpsilon) noexcept {
    const float length = Length(v);
    if (!std::isfinite(length) || length <= tolerance) return false;
    v = v * (1.F / length);
    return true;
}

struct Quaternion { float x{}, y{}, z{}, w = 1.F; };
Quaternion Multiply(Quaternion a, Quaternion b) noexcept {
    return {a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y, a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
            a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w, a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z};
}
Quaternion Conjugate(Quaternion q) noexcept { return {-q.x, -q.y, -q.z, q.w}; }
bool Normalize(Quaternion& q) noexcept {
    const float n = std::sqrt(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
    if (!std::isfinite(n) || n <= kEpsilon) return false;
    q = {q.x/n, q.y/n, q.z/n, q.w/n};
    return true;
}
Vector Rotate(Quaternion q, Vector v) noexcept {
    const Vector u{q.x, q.y, q.z};
    const Vector t = Cross(u, v) * 2.F;
    return v + t*q.w + Cross(u, t);
}

Vector Perpendicular(Vector v, Vector axis) noexcept { return v - axis * Dot(v, axis); }

bool FromTo(Vector oldDir, Vector newDir, Vector hint, Quaternion& out) noexcept {
    if (!Normalize(oldDir) || !Normalize(newDir)) return false;
    const auto cross = Cross(oldDir, newDir);
    const float dot = std::clamp(Dot(oldDir, newDir), -1.F, 1.F);
    if (dot > -1.F + kEpsilon) {
        out = {cross.x, cross.y, cross.z, 1.F + dot};
    } else {
        // A true 180° swing needs an axis. Use the knee plane rather than arbitrary twist.
        hint = Perpendicular(hint, oldDir);
        if (!Normalize(hint)) return false;
        out = {hint.x, hint.y, hint.z, 0.F};
    }
    return Normalize(out);
}

struct Frame { Vector position; Quaternion rotation; float scale = 1.F; bool ready = false; };
using Frames = std::array<Frame, kMaxBones>;
using Leg = std::array<int, 3>;
struct LegWrite { std::array<Quaternion, 3> rotations{}; bool changed = false; };

bool ResolveFrame(const AeGraphPose& pose, Frames& frames, int bone) noexcept {
    std::array<int, kMaxBones> pending{};
    std::size_t count = 0;
    for (int i = bone; i >= 0 && !frames[i].ready;) {
        const int p = pose.bones[i].parent;
        if (p < -1 || p >= i) return false;
        pending[count++] = i;
        i = p;
    }
    while (count > 0) {
        const int i = pending[--count];
        const auto& local = pose.local[i];
        const auto& s = local.scale;
        const auto& r = local.rotation;
        Quaternion rotation{r[0], r[1], r[2], r[3]};
        const Vector position{local.position[0], local.position[1], local.position[2]};
        if (!Finite(position) || !Finite({s[0],s[1],s[2]}) || s[0] <= kEpsilon ||
            s[1] <= kEpsilon || s[2] <= kEpsilon ||
            std::abs(s[0]-s[1]) > kUniformTolerance*s[0] || std::abs(s[0]-s[2]) > kUniformTolerance*s[0] ||
            !Normalize(rotation)) return false;
        const int p = pose.bones[i].parent;
        const Frame parent = p < 0 ? Frame{} : frames[p];
        Frame world{parent.position + Rotate(parent.rotation, position*parent.scale),
                    Multiply(parent.rotation, rotation), parent.scale*s[0], true};
        if (!Normalize(world.rotation) || !Finite(world.position) || !std::isfinite(world.scale) ||
            world.scale <= kEpsilon) return false;
        frames[i] = world;
    }
    return true;
}

int FindUniqueBone(const AeGraphPose& pose, const std::string_view name) noexcept {
    int result = -1;
    for (std::uint32_t i = 0; i < pose.boneCount; ++i) {
        if (!pose.bones[i].name || name != pose.bones[i].name) continue;
        if (result >= 0) return -1;
        result = static_cast<int>(i);
    }
    return result;
}

// Scale the ankle displacement along travel only. When reach is exceeded, constrain
// the requested displacement along that same line rather than dragging the ankle up
// or toward the other leg to reach a point on a sphere.
bool SolveLeg(const AeGraphPose& pose, const Leg& leg, const Frames& frames, const Vector forward,
              const float factor, LegWrite& out, bool& limited) noexcept {
    const auto& upper = frames[leg[0]];
    const auto& lower = frames[leg[1]];
    const auto& foot = frames[leg[2]];
    const Vector oldUpper = lower.position - upper.position;
    const Vector oldLower = foot.position - lower.position;
    const Vector reach = foot.position - upper.position;
    const float a = Length(oldUpper), b = Length(oldLower);
    if (!(a > kEpsilon && b > kEpsilon && std::isfinite(a+b))) return false;
    const float along = Dot(reach, forward);
    const auto side = Perpendicular(reach, forward);
    const float sideSquared = Dot(side, side);
    const float desired = along * factor;
    if (!std::isfinite(sideSquared) || !std::isfinite(desired)) return false;

    // A small relative inset keeps the two circles well-conditioned. Positivity of
    // stride factors means clamping never changes the sign of the ankle projection.
    const float inset = std::min(a,b) * kPoleTolerance;
    const float outer = a + b - inset, inner = std::abs(a - b) + inset;
    const float upperBound = std::sqrt(std::max(0.F, outer*outer - sideSquared));
    const float lowerBound = std::sqrt(std::max(0.F, inner*inner - sideSquared));
    const float corrected = std::copysign(std::clamp(std::abs(desired), lowerBound, upperBound), desired);
    if (std::abs(corrected - desired) > kEpsilon) limited = true;
    if (std::abs(corrected - along) <= kEpsilon) return true;
    const Vector newReach = side + forward * corrected;
    const float distance = Length(newReach);
    if (!std::isfinite(distance) || distance <= kEpsilon ||
        distance > a+b+kEpsilon || distance < std::abs(a-b)-kEpsilon) return false;
    auto oldAxis = reach;
    if (!Normalize(oldAxis)) return false;
    const Vector axis = newReach * (1.F/distance);
    // Transport the animated bend plane with the hip-to-ankle axis. A straight
    // input leg has no well-defined plane: fall back to the authored travel
    // direction, and leave the pose alone if that is parallel too.
    auto pole = Perpendicular(oldUpper, oldAxis);
    if (Normalize(pole, std::min(a,b)*kPoleTolerance)) {
        Quaternion swing;
        if (!FromTo(oldAxis, axis, pole, swing)) return false;
        pole = Rotate(swing, pole);
    } else {
        pole = Perpendicular(forward, axis);
        if (!Normalize(pole)) { limited = true; return true; }
    }
    pole = Perpendicular(pole, axis);
    if (!Normalize(pole)) return false;
    const float portion = (a*a + distance*distance - b*b)/(2.F*distance);
    const float bend = std::sqrt(std::max(0.F, a*a - portion*portion));
    const Vector newUpper = axis*portion + pole*bend;
    const Vector newLower = newReach - newUpper;
    Quaternion upperDelta, lowerDelta;
    const auto normal = Cross(axis, pole);
    if (!FromTo(oldUpper, newUpper, normal, upperDelta) ||
        !FromTo(oldLower, newLower, normal, lowerDelta)) return false;
    const Quaternion upperWorld = Multiply(upperDelta, upper.rotation);
    const Quaternion lowerWorld = Multiply(lowerDelta, lower.rotation);
    const Quaternion parentRotation = frames[pose.bones[leg[0]].parent].rotation;
    out.rotations = {Multiply(Conjugate(parentRotation), upperWorld),
                     Multiply(Conjugate(upperWorld), lowerWorld),
                     Multiply(Conjugate(lowerWorld), foot.rotation)};
    for (auto& q : out.rotations) if (!Normalize(q)) return false;
    out.changed = true;
    return true;
}

} // namespace

bool ValidStrideSettings(const StrideSettings& s) noexcept {
    if (!(s.minScale >= kMinScale && s.minScale <= 1.F && s.maxScale >= 1.F && s.maxScale <= kMaxScale &&
          s.blendRate >= 0.F && s.blendRate <= kMaxRate)) return false;
    const std::array names{s.legs[0][0],s.legs[0][1],s.legs[0][2],s.legs[1][0],s.legs[1][1],s.legs[1][2]};
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i].empty() || std::find(names.begin(), names.begin()+i, names[i]) != names.begin()+i) return false;
    }
    return true;
}

StrideStatus ApplyStrideWarp(AeGraphPose& pose, const StrideSettings& s, const StrideInput& input,
                             StrideState& state, const float dt) noexcept {
    if (!(ValidStrideSettings(s) && std::isfinite(input.scale) && input.scale >= 0.F &&
          std::isfinite(input.heading) && input.weight >= 0.F && input.weight <= 1.F &&
          std::isfinite(dt) && dt >= 0.F)) return StrideStatus::InvalidInput;
    const float target = std::clamp(input.scale, s.minScale, s.maxScale);
    const float current = std::isfinite(state.scale) ? std::clamp(state.scale, s.minScale, s.maxScale) : 1.F;
    const float scale = dt == 0.F || s.blendRate == 0.F ? target :
                        current + std::clamp(target-current, -s.blendRate*dt, s.blendRate*dt);
    const float factor = 1.F + (scale-1.F)*input.weight;
    if (std::abs(factor-1.F) <= kEpsilon) {
        state.scale = scale;
        return StrideStatus::Disabled;
    }
    if (pose.structSize < offsetof(AeGraphPose, restLocal) || !pose.bones || !pose.local ||
        pose.boneCount == 0 || pose.boneCount > kMaxBones) return StrideStatus::InvalidRig;
    std::array<Leg, 2> legs{};
    Frames frames{};
    for (std::size_t i = 0; i < legs.size(); ++i) {
        auto& [thigh, shin, foot] = legs[i];
        thigh = FindUniqueBone(pose, s.legs[i][0]);
        shin = FindUniqueBone(pose, s.legs[i][1]);
        foot = FindUniqueBone(pose, s.legs[i][2]);
        if (thigh < 0 || shin < 0 || foot < 0 || pose.bones[thigh].parent < 0 ||
            pose.bones[shin].parent != thigh || pose.bones[foot].parent != shin ||
            !ResolveFrame(pose, frames, foot)) return StrideStatus::InvalidRig;
    }
    for (std::size_t i = 0; i < legs.size(); ++i) {
        const auto& other = legs[1-i];
        for (int bone = pose.bones[legs[i][0]].parent; bone >= 0; bone = pose.bones[bone].parent) {
            if (std::find(other.begin(), other.end(), bone) != other.end()) return StrideStatus::InvalidRig;
        }
    }
    const float angle = std::remainder(input.heading, 360.F)*kDegToRad;
    const Vector forward{std::sin(angle), 0.F, std::cos(angle)};
    bool limited = target != input.scale;
    std::array<LegWrite, 2> writes{};
    for (std::size_t i = 0; i < legs.size(); ++i) {
        if (!SolveLeg(pose, legs[i], frames, forward, factor, writes[i], limited))
            return StrideStatus::InvalidRig;
    }
    // Commit both legs atomically after every chain, transform and result is known valid.
    for (std::size_t i = 0; i < legs.size(); ++i) {
        if (!writes[i].changed) continue;
        for (std::size_t j = 0; j < legs[i].size(); ++j) {
            const auto q = writes[i].rotations[j];
            auto& r = pose.local[legs[i][j]].rotation;
            r[0] = q.x; r[1] = q.y; r[2] = q.z; r[3] = q.w;
        }
    }
    state.scale = scale;
    return limited ? StrideStatus::Limited : StrideStatus::Applied;
}

} // namespace AE::PoseWarping
