// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "animation_external_node.h"
#include "skeleton_3d.h"

namespace AE::Editor {
[[nodiscard]] Scene::AnimationSetupPlan PlanExternalQuickSetup(const Scene::Skeleton3DComponent&,
    const Scene::IAnimationExternalNodeType&, Scene::AnimationSetupAction);
}
