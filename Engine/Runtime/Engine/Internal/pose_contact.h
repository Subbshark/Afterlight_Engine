// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <algorithm>
#include <array>
#include <span>

#include "skeleton_3d.h"
#include "two_bone_ik_3d.h"

namespace AE::Core::PoseContact {
struct Lock final {
    std::uint32_t root{}, middle{}, end{};
    Math::Vector3 position{};
    Math::Quaternion rotation{};
};

[[nodiscard]] inline bool Uniform(Math::Vector3 s) noexcept {
    return Math::IsFinite(s) && s.x > 1.e-6F && std::abs(s.x-s.y) <= s.x*1.e-4F &&
           std::abs(s.x-s.z) <= s.x*1.e-4F;
}

// Apply independent two-joint world-space contacts in one transaction. Targets
// blend in world space, preserving each authored bend side and bone length.
[[nodiscard]] inline bool Apply(Scene::Skeleton3DComponent& skeleton, const Scene::ObjectWorldFrame& frame,
    std::span<const Lock> locks, float alpha, float* maxError = nullptr) {
    constexpr std::size_t maxLocks = 8;
    if (!(alpha >= 0.F && alpha <= 1.F) || locks.size()>maxLocks) return false;
    if (alpha == 0.F || locks.empty()) return true;
    if (!Uniform(frame.scale) || skeleton.pose.size()!=skeleton.bones.size()) return false;
    struct Edit { Scene::TwoBoneIKSolution solution; Math::Quaternion tip; };
    std::array<Edit,maxLocks> edits;
    float error=0.F;
    std::array<std::uint32_t,3*maxLocks> changed{};
    std::size_t count=0;
    for (const auto& lock:locks) {
        for (auto bone:{lock.root,lock.middle,lock.end}) {
            const auto used=std::span{changed}.first(count);
            if (bone>=skeleton.bones.size() || std::ranges::find(used,bone)!=used.end()) return false;
            changed[count++]=bone;
        }
    }
    // A lock's base frame must stay fixed while the other edits are committed.
    // An ancestor changed by another lock would invalidate the staged solutions.
    const auto edited=std::span{changed}.first(count);
    for (const auto& lock:locks) {
        auto ancestor=skeleton.bones[lock.root].parentIndex;
        auto child=lock.root;
        while (ancestor>=0) {
            const auto bone=static_cast<std::uint32_t>(ancestor);
            if (bone>=child || std::ranges::find(edited,bone)!=edited.end()) return false;
            child=bone;
            ancestor=skeleton.bones[bone].parentIndex;
        }
    }
    for (std::size_t i = 0; i < locks.size(); ++i) {
        const auto& lock = locks[i];
        if (skeleton.bones[lock.end].parentIndex != static_cast<int>(lock.middle) ||
            skeleton.bones[lock.middle].parentIndex != static_cast<int>(lock.root)) return false;
        Scene::ObjectWorldFrame rootFrame, middleFrame, endFrame, parent = frame;
        const auto p = skeleton.bones[lock.root].parentIndex;
        if ((p >= 0 && !Scene::TryResolveSkeletonBoneWorldFrame(skeleton,p,frame,parent)) ||
            !Scene::TryResolveSkeletonBoneWorldFrame(skeleton,lock.root,frame,rootFrame) ||
            !Scene::TryResolveSkeletonBoneWorldFrame(skeleton,lock.middle,frame,middleFrame) ||
            !Scene::TryResolveSkeletonBoneWorldFrame(skeleton,lock.end,frame,endFrame) ||
            !Uniform(rootFrame.scale) || !Uniform(middleFrame.scale)) return false;
        const auto target = endFrame.position + (lock.position-endFrame.position)*alpha;
        const Scene::TwoBoneIKChain chain{rootFrame.position,middleFrame.position,endFrame.position,
            parent.rotation,rootFrame.rotation,middleFrame.rotation};
        const auto pole = middleFrame.position - (rootFrame.position+endFrame.position)*.5F;
        const auto solved = Scene::SolveTwoBoneIK(chain,target,pole);
        if (!solved || !solved->reached) return false;
        const auto middleRotation = Math::Multiply(Math::Multiply(parent.rotation,solved->rootLocalRotation),
                                                   solved->middleLocalRotation);
        Math::Quaternion desired{}, inverse{}, local{};
        if (!Math::TrySlerp(endFrame.rotation,lock.rotation,alpha,desired) ||
            !Math::TryInverse(middleRotation,inverse) ||
            !Math::TryNormalize(Math::Multiply(inverse,desired),local)) return false;
        edits[i] = {*solved,local};
        error=std::max(error,solved->endToTargetDistanceMetres);
    }
    for (std::size_t i = 0; i < locks.size(); ++i) {
        const auto& lock = locks[i];
        skeleton.pose[lock.root].rotation = edits[i].solution.rootLocalRotation;
        skeleton.pose[lock.middle].rotation = edits[i].solution.middleLocalRotation;
        skeleton.pose[lock.end].rotation = edits[i].tip;
    }
    if (maxError) *maxError=std::max(*maxError,error);
    return true;
}
} // namespace AE::Core::PoseContact
