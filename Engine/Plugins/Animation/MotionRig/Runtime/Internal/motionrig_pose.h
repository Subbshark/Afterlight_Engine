// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "motionrig.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace AE::MotionRig::detail {
inline constexpr float epsilon = 1.0e-6F;

struct V {
    float x{}, y{}, z{};
};
struct Q {
    float x{}, y{}, z{}, w{1};
};
struct Global {
    V position;
    Q rotation;
    float scale{1};
};
using Frames = std::array<Global, 256>;

inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V operator*(V a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V Cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Length(V a) { return std::sqrt(Dot(a, a)); }
inline V Unit(V a) {
    const float n = Length(a);
    return n > epsilon ? a * (1 / n) : V{};
}
inline V ReadV(const float *a) { return {a[0], a[1], a[2]}; }
inline Q ReadQ(const float *a) { return {a[0], a[1], a[2], a[3]}; }
inline float Dot(Q a, Q b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline Q Normalize(Q a) {
    const float s = 1 / std::sqrt(Dot(a, a));
    return {a.x * s, a.y * s, a.z * s, a.w * s};
}
inline Q Inverse(Q a) { return {-a.x, -a.y, -a.z, a.w}; }
inline Q Mul(Q a, Q b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline V Rotate(Q q, V v) {
    const V t = Cross({q.x, q.y, q.z}, v) * 2;
    return v + t * q.w + Cross({q.x, q.y, q.z}, t);
}
inline V Perpendicular(V v) {
    const V axis = std::abs(v.x) < 0.7F ? V{1, 0, 0} : V{0, 1, 0};
    return Unit(Cross(v, axis));
}
inline Q Between(V a, V b) {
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
inline Q Blend(Q a, Q b, float t) {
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
inline void Write(float *out, Q q) {
    out[0] = q.x;
    out[1] = q.y;
    out[2] = q.z;
    out[3] = q.w;
}
inline bool Finite(const float *a, int count) {
    for (int i = 0; i < count; ++i)
        if (!std::isfinite(a[i]))
            return false;
    return true;
}
inline float SquaredDistanceToSegment(V at, V from, V to) {
    const V segment = to - from;
    const float size = Dot(segment, segment);
    const float t = size > epsilon * epsilon ? std::clamp(Dot(at - from, segment) / size, 0.0F, 1.0F) : 0.0F;
    const V offset = at - (from + segment * t);
    return Dot(offset, offset);
}

SolveStatus ReadFrames(const AeGraphPose &pose, Frames &global);
Q AxisTurn(V unitAxis, float radians);
int FindUnique(const AeGraphPose &pose, const std::string &name);
bool IsInChain(const AeGraphPose &pose, int index, int ancestor);
} // namespace AE::MotionRig::detail
