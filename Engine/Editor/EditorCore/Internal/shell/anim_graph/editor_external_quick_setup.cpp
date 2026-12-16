// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_external_quick_setup.h"
#include "retarget_match.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace AE::Editor {
Scene::AnimationSetupPlan PlanExternalQuickSetup(const Scene::Skeleton3DComponent& source,
        const Scene::IAnimationExternalNodeType& type, Scene::AnimationSetupAction action) {
    if (source.bones.empty() || source.bones.size() > Scene::kMaximumSkeletonBones)
        return {{}, "Select a valid humanoid skeleton first."};
    Retarget::RetargetSkeleton rig;
    rig.bones.reserve(source.bones.size());
    for (const auto& b : source.bones) {
        if (!Math::IsFinite(b.localScale)) return {{}, "The skeleton has invalid rest scales."};
        const auto [small, large] = std::minmax({b.localScale.x,b.localScale.y,b.localScale.z});
        if (small<=0.F || large-small>1.e-5F*large) return {{}, "Quick Setup needs positive uniform bone scale."};
        rig.bones.push_back({b.name,b.parentIndex,b.localPosition,b.localRotation,b.localScale.x});
    }
    if (!Retarget::IsRetargetSkeletonValid(rig)) return {{}, "Select a valid humanoid skeleton first."};
    const auto& ref=Retarget::GetHumanoidReference();
    const auto match=Retarget::MatchHumanoid(rig,ref);
    const auto world=Retarget::ComputeWorldTransforms(rig);
    std::vector<Scene::AnimationSetupBone> bones;
    bones.reserve(rig.bones.size());
    for (std::size_t i=0;i<rig.bones.size();++i)
        bones.push_back({rig.bones[i].name,rig.bones[i].parent,world[i].position,world[i].rotation});
    return type.QuickSetup({bones,[&](std::string_view role)->int32_t {
        const auto i=Retarget::FindBone(ref.skeleton,std::string{role});
        if (i<0 || static_cast<std::size_t>(i)>=match.joints.size()) return -1;
        const auto& joint=match.joints[i];
        return joint.status==Retarget::JointStatus::Good || joint.status==Retarget::JointStatus::Warning ? joint.bone : -1;
    }},action);
}
} // namespace AE::Editor
