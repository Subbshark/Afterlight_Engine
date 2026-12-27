// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "player_camera_gimbal.h"

#include <cmath>

#include "animation_graph.h"
#include "bone_attachment_3d.h"
#include "hierarchy_component.h"
#include "i_scene_graph.h"
#include "player_3d.h"
#include "scene_world_frame.h"
#include "world_transform_component.h"

namespace AE::Scene {
namespace {
template<class T> bool Has(IEntityManager& entities, Entity entity) {
    return entities.IsAlive(entity) && entities.HasComponent<T>(entity);
}

Entity Parent(IEntityManager& entities, Entity entity) {
    return Has<HierarchyComponent>(entities, entity)
        ? entities.GetComponent<HierarchyComponent>(entity).parent : kInvalidEntity;
}

bool IndependentOf(IEntityManager& entities, Entity child, Entity forbidden) {
    for (int n = 0; n < 1024 && child != kInvalidEntity; ++n) {
        if (child == forbidden) return false;
        child = Parent(entities, child);
    }
    return child == kInvalidEntity;
}

bool ToLocalPoint(IEntityManager& entities, Entity parent, const Math::Vector3& world,
                  Math::Vector3& point) {
    if (parent == kInvalidEntity || !Has<TransformComponent>(entities, parent)) {
        point = world;
        return Math::IsFinite(point);
    }
    const auto frame = ComposeSceneObjectWorldFrame(entities, parent);
    WorldTransformComponent transform;
    transform.worldPosition = frame.position;
    transform.worldRotation = frame.rotation;
    transform.worldScale = frame.scale;
    return TryInverseTransformWorldPoint(transform, world, point);
}
bool CameraViewPoint(IEntityManager& entities, const Entity pivot, const float distance,
                     Math::Vector3& point) {
    const auto view = ComposeSceneObjectWorldFrame(entities, pivot);
    Math::Quaternion rotation{};
    if (!Math::TryNormalize(view.rotation, rotation)) return false;
    point = view.position + Math::RotateVector(rotation, Math::Vector3{0.0F, 0.0F, -1.0F}) * distance;
    return Math::IsFinite(point);
}
} // namespace

void ResolveAnimationGraphObjectTargets(IEntityManager& entities, const Entity skeleton,
                                       AnimationGraphComponent& graph) {
    graph.resolvedObjectTargets.clear();
    graph.resolvedPoseFrames.clear();
    if (!Has<TransformComponent>(entities, skeleton)) return;
    for (const auto& node : graph.nodes) {
        if ((node.kind != AnimationGraphNodeKind::LookAt && node.kind != AnimationGraphNodeKind::TwoBoneIK &&
             node.kind != AnimationGraphNodeKind::AdaptiveBodyStabilizer) ||
            node.targetSource != AnimationGraphTargetSource::Object) continue;
        const Entity object = node.externalSceneTarget;
        if (!Has<TransformComponent>(entities, object) || object == skeleton) continue;
        // A target directly driven by the same skeleton would make the solve chase itself.
        bool safe = true;
        Entity parent = object;
        for (int depth = 0; depth < 1024 && parent != kInvalidEntity; ++depth) {
            if (Has<BoneAttachment3DComponent>(entities, parent) &&
                entities.GetComponent<BoneAttachment3DComponent>(parent).skeleton == skeleton) {
                safe = false;
                break;
            }
            parent = Parent(entities, parent);
        }
        if (!safe || parent != kInvalidEntity) continue;
        const auto target = ComposeSceneObjectWorldFrame(entities, object);
        Math::Vector3 local{};
        if (!ToLocalPoint(entities, skeleton, target.position, local)) continue;
        if (node.kind == AnimationGraphNodeKind::AdaptiveBodyStabilizer) {
            // Only independent rigid reference frames, never an object attached to this rig.
            const auto rig = ComposeSceneObjectWorldFrame(entities, skeleton);
            Math::Quaternion inverse{}, localRotation{};
            if (Math::TryInverse(rig.rotation, inverse) &&
                Math::TryNormalize(Math::Multiply(inverse, target.rotation), localRotation))
                graph.resolvedPoseFrames.push_back({node.id,local,localRotation});
        } else {
            graph.resolvedObjectTargets.emplace_back(node.id, local);
        }
    }
}

void BindPlayerCameraLookParameter(IEntityManager& entities, const Entity player, const Entity skeleton,
                                  AnimationGraphComponent& graph) {
    if (!Has<PlayerComponent>(entities, player)) return;
    const auto& state = entities.GetComponent<PlayerComponent>(player);
    if (!Has<TransformComponent>(entities, state.cameraLookTarget) ||
        !Has<BoneAttachment3DComponent>(entities, state.cameraGimbalAnchor) ||
        entities.GetComponent<BoneAttachment3DComponent>(state.cameraGimbalAnchor).skeleton != skeleton ||
        !IsPlayer3DObjectComponentValid(state)) return;
    const Entity pivot = FindPlayerLookTarget(entities, player);
    if (!Has<TransformComponent>(entities, pivot) || Has<BoneAttachment3DComponent>(entities, pivot)) return;
    Math::Vector3 worldPoint{};
    Math::Vector3 skeletonPoint{};
    if (CameraViewPoint(entities, pivot, state.cameraLookDistance, worldPoint) &&
        ToLocalPoint(entities, skeleton, worldPoint, skeletonPoint)) {
        static_cast<void>(SetAnimationGraphVectorParameter(graph, "CameraLookTarget", skeletonPoint));
    }
}

void UpdatePlayerCameraGimbal(IEntityManager& entities, ISceneGraph& scene, const Entity player,
                              const float dt) {
    if (!Has<PlayerComponent>(entities, player)) return;
    auto& state = entities.GetComponent<PlayerComponent>(player);
    if (state.cameraLookTarget == kInvalidEntity && state.cameraGimbalAnchor == kInvalidEntity) return;
    const Entity pivot = FindPlayerLookTarget(entities, player);
    if (!Has<TransformComponent>(entities, pivot) || !IsPlayer3DObjectComponentValid(state)) return;

    const Entity anchor = state.cameraGimbalAnchor;
    if (pivot != player && Parent(entities, pivot) == player &&
        Has<TransformComponent>(entities, anchor) && Has<BoneAttachment3DComponent>(entities, anchor) &&
        entities.GetComponent<BoneAttachment3DComponent>(anchor).bound &&
        IndependentOf(entities, anchor, pivot) && !Has<BoneAttachment3DComponent>(entities, pivot)) {
        auto pose = entities.GetComponent<TransformComponent>(pivot);
        Math::Vector3 desired;
        const auto worldAnchor = ComposeSceneObjectWorldFrame(entities, anchor);
        if (!pose.topLevel && ToLocalPoint(entities, player, worldAnchor.position, desired)) {
            const auto displacement = desired - pose.localPosition;
            // Body motion is inherited immediately. Only the bone's local displacement is filtered.
            const bool snap = !state.cameraGimbalSeeded || state.cameraGimbalHalfLife == 0.0F ||
                Math::LengthSquared(displacement) > 1.0F;
            const float alpha = snap ? 1.0F :
                (std::isfinite(dt) && dt > 0.0F ? 1.0F - std::exp2(-dt / state.cameraGimbalHalfLife) : 0.0F);
            pose.localPosition = pose.localPosition + displacement * alpha;
            if (IsTransformComponentValid(pose)) {
                scene.SetLocalTransform(entities, pivot, pose);
                state.cameraGimbalSeeded = true;
            }
        }
    } else {
        state.cameraGimbalSeeded = false;
    }

    const Entity marker = state.cameraLookTarget;
    if (marker == anchor || !Has<TransformComponent>(entities, marker) ||
        !IndependentOf(entities, pivot, marker) || !IndependentOf(entities, player, marker) ||
        Has<BoneAttachment3DComponent>(entities, marker)) return;
    Math::Vector3 worldPoint{};
    if (!CameraViewPoint(entities, pivot, state.cameraLookDistance, worldPoint)) return;
    auto pose = entities.GetComponent<TransformComponent>(marker);
    const Entity parent = pose.topLevel ? kInvalidEntity : Parent(entities, marker);
    if (ToLocalPoint(entities, parent, worldPoint, pose.localPosition) &&
        IsTransformComponentValid(pose)) {
        scene.SetLocalTransform(entities, marker, pose);
    }
}
} // namespace AE::Scene
