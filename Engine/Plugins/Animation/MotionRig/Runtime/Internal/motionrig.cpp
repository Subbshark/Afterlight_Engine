// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_pose.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace AE::MotionRig {
namespace detail {
namespace {
// Matrix decomposition during animation export can introduce a few ppm of
// axis drift even when the authored joint scale is uniform.
constexpr float uniformScaleTolerance = 1.0e-5F;
} // namespace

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
} // namespace detail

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
