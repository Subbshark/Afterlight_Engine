// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "low_vault.h"
#include "pose_contact.h"

namespace AE::Core::MantleContact {
struct Window {
    float start{}, end{}, blend{}; // normalized clip time
    [[nodiscard]] float Weight(float t) const noexcept {
        return LowVault::Ease((t - start + blend) / blend) *
               LowVault::Ease((end + blend - t) / blend);
    }
};

using PoseContact::Uniform;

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

// Adapter from the route's contact window to the host's generic pose solver.
[[nodiscard]] inline bool Apply(Scene::Skeleton3DComponent& skeleton, const Scene::ObjectWorldFrame& frame,
    const Scene::AnimationLowVault& traversal, float t, float* maxError = nullptr) {
    if (traversal.gripStart<=0.F) return true;
    const float alpha=Window{traversal.gripStart,traversal.gripEnd,traversal.gripBlend}.Weight(t);
    std::array<PoseContact::Lock,2> locks;
    for (std::size_t i=0;i<locks.size();++i) {
        const auto& hand=traversal.gripHands[i];
        locks[i]={hand.shoulder,hand.elbow,hand.wrist,hand.position,hand.rotation};
    }
    return PoseContact::Apply(skeleton,frame,locks,alpha,maxError);
}
} // namespace AE::Core::MantleContact
