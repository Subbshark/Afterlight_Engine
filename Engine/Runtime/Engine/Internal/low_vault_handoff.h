// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <algorithm>
#include "animation_graph_component.h"

namespace AE::Core::LowVault {
// Direct traversal graphs keep their historical fixed pose clock. A graph
// with a locomotion branch gives it normal time except while the checked
// route owns the pose and on the final authored sample at touchdown.
struct GraphPoseStep {
    float deltaSeconds;
    bool takeTraversalPose;
};

[[nodiscard]] inline GraphPoseStep HandoffClock(Scene::LowVaultPhase phase, bool hasLocomotion,
                                               float previousTime, float nextTime, float graphDelta) noexcept {
    const bool takeTraversalPose = phase == Scene::LowVaultPhase::Flying ||
        (phase == Scene::LowVaultPhase::Landed && nextTime > previousTime);
    return {hasLocomotion && !takeTraversalPose ? graphDelta : std::max(0.F,nextTime-previousTime),
            takeTraversalPose};
}

} // namespace AE::Core::LowVault
