// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "orientation_warp_solver.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace AE::PoseWarping {
namespace {

constexpr std::uint32_t kMaxBones = 256; // bounded scratch; matches the graph host's supported skeletons
constexpr float kFullTurn = 360.F;
constexpr float kHalfTurn = kFullTurn / 2;
constexpr float kMinLength = 1.e-8F;
constexpr float kScaleTolerance = 1.e-4F;

struct Quaternion {
    float x = 0, y = 0, z = 0, w = 1;
};

Quaternion Multiply(const Quaternion a, const Quaternion b) noexcept {
    return {a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y,
            a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
            a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w,
            a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z};
}
Quaternion Conjugate(const Quaternion q) noexcept { return {-q.x, -q.y, -q.z, q.w}; }
bool Normalize(Quaternion& q) noexcept {
    const float n = std::sqrt(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
    if (!std::isfinite(n) || n <= kMinLength) return false;
    q = {q.x/n, q.y/n, q.z/n, q.w/n};
    return true;
}
Quaternion Yaw(const float degrees) noexcept {
    const float half = degrees * (std::numbers::pi_v<float> / kFullTurn);
    return {0.F, std::sin(half), 0.F, std::cos(half)};
}
bool UniformPositiveScale(const float (&s)[3]) noexcept {
    return std::isfinite(s[0]) && std::isfinite(s[1]) && std::isfinite(s[2]) &&
           s[0] > kMinLength && s[1] > kMinLength && s[2] > kMinLength &&
           std::abs(s[1]-s[0]) <= kScaleTolerance*s[0] && std::abs(s[2]-s[0]) <= kScaleTolerance*s[0];
}
bool Within(const float value, const float min, const float max) noexcept {
    return value >= min && value <= max;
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

} // namespace

bool ValidOrientationSettings(const OrientationSettings& s) noexcept {
    return !s.pelvis.empty() && !s.chest.empty() && s.pelvis != s.chest &&
           Within(s.sourceHeading, -kHalfTurn, kHalfTurn) &&
           Within(s.maxYaw, 0.F, kHalfTurn) &&
           Within(s.reverseFadeStart, 0.F, kHalfTurn - 1.F) &&
           Within(s.speed, 0.F, 1440.F) && Within(s.chestFollow, 0.F, 1.F);
}

OrientationStatus ApplyOrientationWarp(AeGraphPose& pose, const OrientationSettings& s,
                                       const OrientationInput& input, OrientationState& state,
                                       const float dt) noexcept {
    if (!ValidOrientationSettings(s) || !std::isfinite(input.targetHeading) ||
        !Within(input.weight, 0.F, 1.F) || !std::isfinite(dt) || dt < 0.F)
        return OrientationStatus::InvalidInput;
    if (input.weight == 0.F || s.maxYaw == 0.F) {
        state = {};
        return OrientationStatus::Disabled;
    }
    const float requested = std::remainder(std::remainder(input.targetHeading, kFullTurn) - s.sourceHeading, kFullTurn);
    const float magnitude = std::abs(requested);
    const float reverseT = std::clamp((magnitude - s.reverseFadeStart) / (kHalfTurn - s.reverseFadeStart), 0.F, 1.F);
    const float fade = 1.F - reverseT * reverseT * (3.F - 2.F * reverseT);
    const float target = input.moving ? std::clamp(requested, -s.maxYaw, s.maxYaw) * fade : 0.F;
    const float oldYaw = std::isfinite(state.yaw) ? std::clamp(state.yaw, -s.maxYaw, s.maxYaw) : 0.F;
    // A zero-delta Editor preview is a pose sample: apply settings without waiting for time.
    const float yaw = dt == 0.F || s.speed == 0.F ? target :
                      oldYaw + std::clamp(target - oldYaw, -s.speed * dt, s.speed * dt);
    if (yaw == 0.F) {
        state.yaw = yaw;
        return OrientationStatus::Disabled;
    }

    if (pose.structSize < offsetof(AeGraphPose, restLocal) || !pose.bones || !pose.local ||
        pose.boneCount == 0 || pose.boneCount > kMaxBones)
        return OrientationStatus::InvalidRig;
    const int hips = FindUniqueBone(pose, s.pelvis);
    const int chest = FindUniqueBone(pose, s.chest);
    if (hips < 0 || chest <= hips || pose.bones[hips].parent < 0)
        return OrientationStatus::InvalidRig;

    // Walk only the selected ancestry; no heap allocation or writes before validation.
    // A strict decreasing index also rejects a cycle or a non-parent-ordered hierarchy.
    std::array<int, kMaxBones> chain{};
    std::size_t count = 0, hipsIndex = kMaxBones;
    for (int bone = chest; bone >= 0;) {
        if (bone == hips) hipsIndex = count;
        if (count == chain.size()) return OrientationStatus::InvalidRig;
        chain[count++] = bone;
        const int parent = pose.bones[bone].parent;
        if (parent < -1 || parent >= bone) return OrientationStatus::InvalidRig;
        bone = parent;
    }
    if (hipsIndex == kMaxBones) return OrientationStatus::InvalidRig;

    Quaternion inputGlobal, outputParent;
    std::array<Quaternion, kMaxBones> writes{};
    const float appliedYaw = yaw * input.weight;
    for (std::size_t i = count; i-- > 0;) {
        const auto& local = pose.local[chain[i]];
        const auto* r = local.rotation;
        Quaternion localRotation{r[0], r[1], r[2], r[3]};
        if (!UniformPositiveScale(local.scale) || !Normalize(localRotation)) return OrientationStatus::InvalidRig;
        inputGlobal = Multiply(inputGlobal, localRotation);
        if (!Normalize(inputGlobal)) return OrientationStatus::InvalidRig;
        if (i > hipsIndex) { // root and its motion remain exactly as the clip supplied them
            outputParent = inputGlobal;
            continue;
        }
        // At the hips use the full correction. Counter it progressively along the spine
        // so the checked chest ends at its original orientation when Chest Follow is zero.
        const float t = static_cast<float>(i) / static_cast<float>(hipsIndex);
        Quaternion desired = Multiply(Yaw(appliedYaw * (s.chestFollow + (1.F - s.chestFollow) * t)), inputGlobal);
        if (!Normalize(desired)) return OrientationStatus::InvalidRig;
        writes[i] = Multiply(Conjugate(outputParent), desired);
        if (!Normalize(writes[i])) return OrientationStatus::InvalidRig;
        outputParent = desired;
    }
    for (std::size_t i = 0; i <= hipsIndex; ++i) {
        const auto q = writes[i];
        auto& r = pose.local[chain[i]].rotation;
        r[0] = q.x; r[1] = q.y; r[2] = q.z; r[3] = q.w;
    }
    state.yaw = yaw;
    return magnitude > s.maxYaw || reverseT > 0.F ? OrientationStatus::Limited : OrientationStatus::Applied;
}

} // namespace AE::PoseWarping
