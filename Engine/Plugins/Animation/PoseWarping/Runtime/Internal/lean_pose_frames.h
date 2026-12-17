// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "ae_graph.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace AE::PoseWarping::LeanPoseFrames {

constexpr int kMaxBones = 256;
constexpr float kEpsilon = 1.e-6F;
constexpr float kUniformTolerance = 1.e-4F;

struct Vector {
    float x{}, y{}, z{};
};
inline Vector operator+(Vector a, Vector b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vector operator*(Vector v, float s) noexcept { return {v.x * s, v.y * s, v.z * s}; }
inline Vector Cross(Vector a, Vector b) noexcept { return {a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x}; }
inline bool Finite(Vector v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
struct Quaternion { float x{}, y{}, z{}, w = 1.F; };
inline Quaternion Multiply(Quaternion a, Quaternion b) noexcept {
    return {a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y, a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
            a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w, a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z};
}
inline Quaternion Conjugate(Quaternion q) noexcept { return {-q.x, -q.y, -q.z, q.w}; }
inline bool Normalize(Quaternion& q) noexcept {
    const float n = std::sqrt(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
    if (!std::isfinite(n) || n <= kEpsilon) return false;
    q = {q.x/n, q.y/n, q.z/n, q.w/n};
    return true;
}
inline Vector Rotate(Quaternion q, Vector v) noexcept {
    const Vector u{q.x, q.y, q.z};
    const Vector t = Cross(u, v) * 2.F;
    return v + t*q.w + Cross(u, t);
}

struct Frame { Vector position; Quaternion rotation; float scale = 1.F; bool ready = false; };
using Frames = std::array<Frame, kMaxBones>;
inline bool ResolveFrame(const AeGraphPose& pose, Frames& frames, int bone,
                         const AeBoneTransform* transforms = nullptr) noexcept {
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
        const auto& local = (transforms ? transforms : pose.local)[i];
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

inline int FindUniqueBone(const AeGraphPose& pose, const std::string_view name) noexcept {
    int result = -1;
    for (std::uint32_t i = 0; i < pose.boneCount; ++i) {
        if (!pose.bones[i].name || name != pose.bones[i].name) continue;
        if (result >= 0) return -1;
        result = static_cast<int>(i);
    }
    return result;
}

} // namespace AE::PoseWarping::LeanPoseFrames
