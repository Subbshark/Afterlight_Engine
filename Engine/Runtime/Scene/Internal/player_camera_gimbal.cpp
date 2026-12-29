// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "player_camera_gimbal.h"

#include <cmath>

#include "animation_graph.h"
#include "bone_attachment_3d.h"
#include "camera_component.h"
#include "scalar.h"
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

bool UpdateBoneChildCameraGimbals(IEntityManager& entities, const float dt, const Entity inputPlayer) {
    bool changed = false;
    const Entity controlledCamera = inputPlayer == kInvalidEntity
        ? kInvalidEntity : FindPlayerLookTarget(entities, inputPlayer);
    entities.ForEach<CameraComponent>([&](const Entity cameraEntity, CameraComponent& camera) {
        const bool wasActive = camera.boneGimbalActive;
        camera.boneGimbalActive = false;
        auto invalidate = [&] {
            camera.boneGimbalOwner = kInvalidEntity;
            camera.boneGimbalAnchor = kInvalidEntity;
            if (wasActive && Has<WorldTransformComponent>(entities, cameraEntity)) {
                entities.GetComponent<WorldTransformComponent>(cameraEntity).dirty = true;
                changed = true;
            }
        };
        const Entity owner = FindBoneGimbalOwner(entities, cameraEntity);
        const Entity anchor = Parent(entities, cameraEntity);
        if (owner == kInvalidEntity || !Has<TransformComponent>(entities, anchor) ||
            !entities.GetComponent<BoneAttachment3DComponent>(anchor).bound ||
            !Has<WorldTransformComponent>(entities, cameraEntity)) { invalidate(); return; }
        const auto& player = entities.GetComponent<PlayerComponent>(owner);
        const auto& authored = entities.GetComponent<TransformComponent>(cameraEntity);
        if (!IsPlayer3DObjectComponentValid(player) || !IsTransformComponentValid(authored) ||
            !IsCameraComponentValid(camera)) {
            invalidate(); return;
        }
        const auto anchorFrame = ComposeSceneObjectWorldFrame(entities, anchor);
        const auto bodyFrame = ComposeSceneObjectWorldFrame(entities, owner);
        WorldTransformComponent anchorWorld;
        anchorWorld.worldPosition = anchorFrame.position;
        anchorWorld.worldRotation = anchorFrame.rotation;
        anchorWorld.worldScale = anchorFrame.scale;
        WorldTransformComponent bodyWorld;
        bodyWorld.worldPosition = bodyFrame.position;
        bodyWorld.worldRotation = bodyFrame.rotation;
        bodyWorld.worldScale = bodyFrame.scale;

        Math::Vector3 desiredBodyPosition{};
        Math::Quaternion inverseAnchor{}, bodyRotation{};
        if (!TryInverseTransformWorldPoint(bodyWorld, TransformWorldPoint(anchorWorld, authored.localPosition),
                                           desiredBodyPosition) ||
            !Math::TryInverse(anchorFrame.rotation, inverseAnchor) ||
            !Math::TryNormalize(bodyFrame.rotation, bodyRotation)) { invalidate(); return; }
        const auto delta = desiredBodyPosition - camera.boneGimbalBodyPosition;
        const bool snap = !wasActive || camera.boneGimbalOwner != owner ||
            camera.boneGimbalAnchor != anchor || camera.boneGimbalHalfLife == 0.F ||
            !Math::IsFinite(camera.boneGimbalBodyPosition) || Math::LengthSquared(delta) > 1.F;
        const float alpha = snap ? 1.F : (std::isfinite(dt) && dt > 0.F
            ? 1.F - std::exp2(-dt / camera.boneGimbalHalfLife) : 0.F);
        const auto filtered = snap ? desiredBodyPosition : camera.boneGimbalBodyPosition + delta * alpha;
        Math::Vector3 localPosition{};
        if (!TryInverseTransformWorldPoint(anchorWorld, TransformWorldPoint(bodyWorld, filtered), localPosition)) {
            invalidate(); return;
        }
        // Input pitch belongs to the player, not to the animated bone. Keep the authored camera
        // offset and orientation untouched; counter the inherited rotation in evaluated space.
        Math::Quaternion pitch{}, localRotation{};
        if (owner == inputPlayer && cameraEntity == controlledCamera && player.lookEnabled &&
            !Math::TryMakeAxisAngle({1.F, 0.F, 0.F}, Math::DegToRad(player.pitchDegrees), pitch)) {
            invalidate(); return;
        }
        const auto view = Math::Multiply(bodyRotation, Math::Multiply(pitch, authored.localRotation));
        if (!Math::TryNormalize(Math::Multiply(inverseAnchor, view), localRotation)) {
            invalidate(); return;
        }
        camera.boneGimbalOwner = owner;
        camera.boneGimbalAnchor = anchor;
        camera.boneGimbalBodyPosition = filtered;
        camera.boneGimbalLocalPosition = localPosition;
        camera.boneGimbalLocalRotation = localRotation;
        camera.boneGimbalActive = true;
        entities.GetComponent<WorldTransformComponent>(cameraEntity).dirty = true;
        changed = true;
    });
    return changed;
}

void BindPlayerCameraLookParameter(IEntityManager& entities, const Entity player, const Entity skeleton,
                                  AnimationGraphComponent& graph, ISceneGraph* scene) {
    if (!Has<PlayerComponent>(entities, player)) return;
    const auto& state = entities.GetComponent<PlayerComponent>(player);
    const Entity pivot = FindPlayerLookTarget(entities, player);
    const Entity anchor = FindBoneGimbalOwner(entities, pivot) == player
        ? Parent(entities, pivot) : state.cameraGimbalAnchor;
    if (!Has<TransformComponent>(entities, state.cameraLookTarget) ||
        !Has<BoneAttachment3DComponent>(entities, anchor) ||
        entities.GetComponent<BoneAttachment3DComponent>(anchor).skeleton != skeleton ||
        !IsPlayer3DObjectComponentValid(state)) return;
    if (!Has<TransformComponent>(entities, pivot) || Has<BoneAttachment3DComponent>(entities, pivot)) return;
    Math::Vector3 worldPoint{};
    Math::Vector3 skeletonPoint{};
    bool valid = false;
    if (FindBoneGimbalOwner(entities, pivot) == player) {
        const auto view = ComposeSceneObjectWorldFrame(entities, pivot);
        const auto body = ComposeSceneObjectWorldFrame(entities, player);
        const auto& authored = entities.GetComponent<TransformComponent>(pivot);
        Math::Quaternion pitch{}, rotation{};
        if ((!state.lookEnabled || Math::TryMakeAxisAngle({1.F, 0.F, 0.F},
                Math::DegToRad(state.pitchDegrees), pitch)) &&
            Math::TryNormalize(Math::Multiply(body.rotation, Math::Multiply(pitch, authored.localRotation)),
                               rotation)) {
            worldPoint = view.position + Math::RotateVector(rotation, {0.F, 0.F, -1.F}) * state.cameraLookDistance;
            valid = Math::IsFinite(worldPoint);
            // A separate marker can also be resolved as an Object target before the graph steps.
            // Do not move a marker beneath this attachment or a parent of the view/player.
            const Entity marker = state.cameraLookTarget;
            if (valid && scene && IndependentOf(entities, marker, anchor) &&
                IndependentOf(entities, pivot, marker) && IndependentOf(entities, player, marker) &&
                !Has<BoneAttachment3DComponent>(entities, marker)) {
                auto markerPose = entities.GetComponent<TransformComponent>(marker);
                const Entity parent = !markerPose.InheritsLocation() ? kInvalidEntity : Parent(entities, marker);
                if (ToLocalPoint(entities, parent, worldPoint, markerPose.localPosition) &&
                    IsTransformComponentValid(markerPose)) {
                    scene->SetLocalTransform(entities, marker, markerPose);
                }
            }
        }
    } else {
        valid = CameraViewPoint(entities, pivot, state.cameraLookDistance, worldPoint);
    }
    if (valid && ToLocalPoint(entities, skeleton, worldPoint, skeletonPoint)) {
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
        if (pose.InheritsLocation() && ToLocalPoint(entities, player, worldAnchor.position, desired)) {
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
    const Entity parent = !pose.InheritsLocation() ? kInvalidEntity : Parent(entities, marker);
    if (ToLocalPoint(entities, parent, worldPoint, pose.localPosition) &&
        IsTransformComponentValid(pose)) {
        scene.SetLocalTransform(entities, marker, pose);
    }
}
} // namespace AE::Scene
