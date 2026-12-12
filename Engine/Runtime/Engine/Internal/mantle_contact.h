// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "animation_clip_asset.h"
#include "low_vault.h"
#include "skeleton_3d.h"
#include "two_bone_ik_3d.h"

namespace AE::Core::MantleContact {
struct Window {
    float start{}, end{}, blend{}; // normalized clip time
    [[nodiscard]] float Weight(float t) const noexcept {
        return LowVault::Ease((t - start + blend) / blend) *
               LowVault::Ease((end + blend - t) / blend);
    }
};

[[nodiscard]] inline std::optional<Window> ReadWindow(const Asset::AnimationClipAsset& clip, float blendSeconds) {
    if (!std::isfinite(clip.durationSeconds) || clip.durationSeconds <= 0 ||
        !std::isfinite(blendSeconds) || blendSeconds <= 0) return std::nullopt;
    double start = -1, end = -1;
    bool hasStart = false, hasEnd = false;
    for (const auto& event : clip.events) {
        if (event.eventId == "Grip Start" || event.eventId == "Grip End") {
            const bool first = event.eventId == "Grip Start";
            auto& found = first ? hasStart : hasEnd;
            if (found || !std::isfinite(event.timeSeconds)) return std::nullopt;
            found = true;
            (first ? start : end) = event.timeSeconds;
        }
    }
    const auto duration = clip.durationSeconds;
    if (start < blendSeconds || end <= start || end + blendSeconds > duration) return std::nullopt;
    return Window{static_cast<float>(start/duration),static_cast<float>(end/duration),
                  static_cast<float>(blendSeconds/duration)};
}

[[nodiscard]] inline bool Uniform(Math::Vector3 s) noexcept {
    return Math::IsFinite(s) && s.x > 1.e-6F && std::abs(s.x-s.y) <= s.x*1.e-4F &&
           std::abs(s.x-s.z) <= s.x*1.e-4F;
}

[[nodiscard]] inline std::optional<Scene::MantleHand> ResolveHand(
    const Scene::Skeleton3DComponent& skeleton, std::string_view name) {
    Scene::MantleHand hand;
    if (name.empty() || !Scene::TryFindSkeletonBoneIndex(skeleton,name,hand.wrist)) return std::nullopt;
    const auto elbow = skeleton.bones[hand.wrist].parentIndex;
    if (elbow < 0 || static_cast<std::size_t>(elbow) >= skeleton.bones.size()) return std::nullopt;
    const auto shoulder = skeleton.bones[elbow].parentIndex;
    if (shoulder < 0 || static_cast<std::size_t>(shoulder) >= skeleton.bones.size() ||
        shoulder == elbow || static_cast<std::uint32_t>(shoulder) == hand.wrist ||
        static_cast<std::uint32_t>(elbow) == hand.wrist) return std::nullopt;
    hand.elbow = static_cast<std::uint32_t>(elbow);
    hand.shoulder = static_cast<std::uint32_t>(shoulder);
    return hand;
}

// Both arms are staged together. If either can't reach, neither writes to the clip pose.
// Solve to a blended wrist position, not blended shoulder/elbow angles, to keep the hand's
// approach on the intended path while preserving bone lengths and the clip's bend side.
[[nodiscard]] inline bool Apply(Scene::Skeleton3DComponent& skeleton, const Scene::ObjectWorldFrame& frame,
    const Scene::AnimationLowVault& traversal, float t, float* maxError = nullptr) {
    if (traversal.gripStart <= 0) return true;
    const float alpha = Window{traversal.gripStart,traversal.gripEnd,traversal.gripBlend}.Weight(t);
    if (alpha <= 0) return true;
    if (skeleton.pose.size() != skeleton.bones.size()) return false;
    struct Edit { Scene::TwoBoneIKSolution solution; Math::Quaternion palm; };
    std::array<Edit,2> edits;
    for (std::size_t i = 0; i < edits.size(); ++i) {
        const auto& hand = traversal.gripHands[i];
        if (hand.shoulder >= skeleton.bones.size() || hand.elbow >= skeleton.bones.size() ||
            hand.wrist >= skeleton.bones.size()) return false;
        if (skeleton.bones[hand.wrist].parentIndex != static_cast<int>(hand.elbow) ||
            skeleton.bones[hand.elbow].parentIndex != static_cast<int>(hand.shoulder)) return false;
        Scene::ObjectWorldFrame shoulder, elbow, wrist, parent = frame;
        const auto p = skeleton.bones[hand.shoulder].parentIndex;
        if ((p >= 0 && !Scene::TryResolveSkeletonBoneWorldFrame(skeleton,p,frame,parent)) ||
            !Scene::TryResolveSkeletonBoneWorldFrame(skeleton,hand.shoulder,frame,shoulder) ||
            !Scene::TryResolveSkeletonBoneWorldFrame(skeleton,hand.elbow,frame,elbow) ||
            !Scene::TryResolveSkeletonBoneWorldFrame(skeleton,hand.wrist,frame,wrist) ||
            !Uniform(frame.scale) || !Uniform(shoulder.scale) || !Uniform(elbow.scale)) return false;
        const auto target = wrist.position + (hand.position-wrist.position)*alpha;
        const Scene::TwoBoneIKChain chain{shoulder.position,elbow.position,wrist.position,
            parent.rotation,shoulder.rotation,elbow.rotation};
        const auto pole = elbow.position - (shoulder.position+wrist.position)*.5F;
        const auto solved = Scene::SolveTwoBoneIK(chain,target,pole);
        if (!solved || !solved->reached) return false;
        const auto elbowRotation = Math::Multiply(Math::Multiply(parent.rotation,solved->rootLocalRotation),
                                                   solved->middleLocalRotation);
        Math::Quaternion desired{}, inverse{}, local{};
        if (!Math::TrySlerp(wrist.rotation,hand.rotation,alpha,desired) ||
            !Math::TryInverse(elbowRotation,inverse) ||
            !Math::TryNormalize(Math::Multiply(inverse,desired),local)) return false;
        edits[i] = {*solved,local};
        if (maxError) *maxError = std::max(*maxError,solved->endToTargetDistanceMetres);
    }
    for (std::size_t i = 0; i < edits.size(); ++i) {
        const auto& hand = traversal.gripHands[i];
        skeleton.pose[hand.shoulder].rotation = edits[i].solution.rootLocalRotation;
        skeleton.pose[hand.elbow].rotation = edits[i].solution.middleLocalRotation;
        skeleton.pose[hand.wrist].rotation = edits[i].palm;
    }
    return true;
}
} // namespace AE::Core::MantleContact
