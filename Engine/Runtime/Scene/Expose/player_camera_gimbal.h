// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include "entity.h"

namespace AE::Scene {
class IEntityManager;
class ISceneGraph;
struct AnimationGraphComponent;

/// Sample Outliner targets in current skeleton coordinates, before evaluating bones.
void ResolveAnimationGraphObjectTargets(IEntityManager& entities, Entity skeleton,
                                       AnimationGraphComponent& graph);

/// Supplies the optional CameraLookTarget Vector3 parameter to a graph driving the anchor rig.
void BindPlayerCameraLookParameter(IEntityManager& entities, Entity player, Entity skeleton,
                                   AnimationGraphComponent& graph, ISceneGraph* scene = nullptr);

/// After bone attachments and before world propagation. The input-driven pivot supplies rotation;
/// a separate attachment may supply a smoothed eye position. Never reads the target as input.
void UpdatePlayerCameraGimbal(IEntityManager& entities, ISceneGraph& scene, Entity player, float dt);

/// Resolve the evaluated camera pose after the attachment pass, including editor preview.
bool UpdateBoneChildCameraGimbals(IEntityManager& entities, float dt, Entity inputPlayer = kInvalidEntity);
} // namespace AE::Scene
