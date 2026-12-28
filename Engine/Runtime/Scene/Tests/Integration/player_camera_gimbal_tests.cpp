// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "player_camera_gimbal.h"

#include <gtest/gtest.h>

#include "animation_graph_component.h"
#include "animation_graph.h"
#include "bone_attachment_3d.h"
#include "bone_attachment_pass.h"
#include "camera_component.h"
#include "hierarchy_component.h"
#include "world_transform_component.h"
#include "entity_manager.h"
#include "event_system.h"
#include "memory_manager.h"
#include "player_3d.h"
#include "scene_graph.h"
#include "scene_world_frame.h"

namespace AE::Scene::Tests {
namespace {
TEST(PlayerCameraGimbalTest, MarkerTracksMovingPlayerAndInputWithoutInheritingSocketRoll) {
    Memory::MemoryManager memory;
    Events::EventSystem events;
    EntityManager entities(memory.GetDefaultAllocator(), events);
    SceneGraph scene;
    const auto create = [&](const Entity parent = kInvalidEntity) {
        const Entity e = entities.CreateEntity();
        scene.AttachTransform(entities, e, {});
        if (parent != kInvalidEntity) scene.SetParent(entities, e, parent);
        return e;
    };
    const Entity player = create();
    const Entity pivot = create(player);
    const Entity anchor = create(player);
    const Entity marker = create();
    const Entity skeleton = create(player);
    PlayerComponent settings;
    settings.cameraRoot = pivot;
    settings.cameraGimbalAnchor = anchor;
    settings.cameraLookTarget = marker;
    settings.cameraLookDistance = 10.0F;
    entities.AddComponent<PlayerComponent>(player, settings);
    BoneAttachment3DComponent attachment;
    attachment.skeleton = skeleton;
    attachment.bound = true;
    entities.AddComponent<BoneAttachment3DComponent>(anchor, attachment);

    TransformComponent anchorPose{};
    anchorPose.localPosition.y = 1.6F;
    ASSERT_TRUE(Math::TryMakeAxisAngle({0.F, 0.F, 1.F}, 0.6F, anchorPose.localRotation));
    scene.SetLocalTransform(entities, anchor, anchorPose);
    UpdatePlayerCameraGimbal(entities, scene, player, 0.10F);
    EXPECT_NEAR(ComposeSceneObjectWorldFrame(entities, marker).position.z, -10.F, 0.001F);
    EXPECT_NEAR(ComposeSceneObjectWorldFrame(entities, pivot).rotation.z, 0.F, 0.001F);

    TransformComponent body{};
    TransformComponent view = entities.GetComponent<TransformComponent>(pivot);
    body.localPosition.x = 10.F;
    auto& runtime = entities.GetComponent<PlayerComponent>(player);
    ApplyPlayerLook(runtime, body, &view, {-375.F, -125.F}, {}, 0.10F);
    scene.SetLocalTransform(entities, player, body);
    scene.SetLocalTransform(entities, pivot, view);
    anchorPose.localPosition.y = 1.8F;
    scene.SetLocalTransform(entities, anchor, anchorPose);
    UpdatePlayerCameraGimbal(entities, scene, player, 0.10F);
    const auto camera = ComposeSceneObjectWorldFrame(entities, pivot);
    const auto point = ComposeSceneObjectWorldFrame(entities, marker).position;
    EXPECT_NEAR(camera.position.x, 10.F, 0.001F);
    EXPECT_NEAR(camera.position.y, 1.7F, 0.001F);
    EXPECT_GT(point.y, camera.position.y);
    EXPECT_LT(point.x, camera.position.x);
    EXPECT_NEAR(Math::Length(point - camera.position), 10.F, 0.001F);

    AnimationGraphComponent graph;
    AnimationParameter parameter;
    parameter.name = "CameraLookTarget";
    parameter.type = AnimationParameterType::Vector3;
    graph.parameters.push_back(parameter);
    BindPlayerCameraLookParameter(entities, player, skeleton, graph);
    EXPECT_NEAR(Math::Length(graph.parameters[0].vector - Math::Vector3{0.F, 1.7F, 0.F}), 10.F, 0.001F);
}
TEST(PlayerCameraGimbalTest, DirectBoneChildPreviewsAndPlaysWithoutChangingAuthoredCamera) {
    Memory::MemoryManager memory;
    Events::EventSystem events;
    EntityManager entities(memory.GetDefaultAllocator(), events);
    SceneGraph scene;
    const auto create = [&](const Entity parent = kInvalidEntity) {
        const Entity e = entities.CreateEntity();
        scene.AttachTransform(entities, e, {});
        if (parent != kInvalidEntity) scene.SetParent(entities, e, parent);
        return e;
    };
    const Entity player = create(), rig = create(player), anchor = create(player), camera = create(anchor);
    const Entity marker = create(camera);
    const Entity rigidMarker = create(player);
    const Entity separateAnchor = create(player);
    PlayerComponent settings{};
    settings.cameraLookTarget = rigidMarker;
    settings.cameraLookDistance = 10.F;
    entities.AddComponent<PlayerComponent>(player, settings);
    entities.AddComponent<CameraComponent>(camera, CameraComponent{});
    Skeleton3DComponent skeleton;
    SkeletonBone head{};
    head.name = "camera_bone";
    head.localPosition = {0.F, 1.6F, 0.F};
    ASSERT_TRUE(Math::TryMakeAxisAngle({0.F, 0.F, 1.F}, .4F, head.localRotation));
    skeleton.bones = {head};
    entities.AddComponent<Skeleton3DComponent>(rig, skeleton);
    BoneAttachment3DComponent attachment;
    attachment.skeleton = rig;
    attachment.boneName = "camera_bone";
    entities.AddComponent<BoneAttachment3DComponent>(anchor, attachment);
    TransformComponent cameraAuthored{};
    cameraAuthored.localPosition = {0.F, 0.F, -.1F};
    scene.SetLocalTransform(entities, camera, cameraAuthored);
    TransformComponent markerAuthored{};
    markerAuthored.localPosition = {0.F, 0.F, -3.F};
    scene.SetLocalTransform(entities, marker, markerAuthored);

    EXPECT_EQ(FindPlayerLookTarget(entities, player), camera);
    EXPECT_EQ(FindPlayerCamera(entities, player), camera);
    entities.GetComponent<PlayerComponent>(player).cameraRoot = anchor;
    EXPECT_EQ(FindPlayerLookTarget(entities, player), camera);
    ASSERT_EQ(SyncBoneAttachment3DObjects(entities, scene).bound, 1U);
    UpdateBoneChildCameraGimbals(entities, 0.F); // authoring/first frame, no Play
    scene.Update(entities);
    ASSERT_TRUE(entities.GetComponent<CameraComponent>(camera).boneGimbalActive);
    const auto preview = entities.GetComponent<WorldTransformComponent>(camera);
    EXPECT_NEAR(preview.worldPosition.y, 1.6F, .001F);
    EXPECT_NEAR(preview.worldRotation.z, 0.F, .001F);
    EXPECT_NEAR(entities.GetComponent<WorldTransformComponent>(marker).worldPosition.z, -3.1F, .001F);

    auto& runtime = entities.GetComponent<PlayerComponent>(player);
    TransformComponent body{};
    body.localPosition.x = 10.F;
    ApplyPlayerLook(runtime, body, nullptr, {-375.F, -125.F}, {}, .1F);
    scene.SetLocalTransform(entities, player, body);

    // The old Player anchor can coexist without applying a second compensation to a nested camera.
    auto separate = attachment;
    separate.bound = true;
    AnimationGraphComponent graph;
    AnimationParameter parameter;
    parameter.name = "CameraLookTarget";
    parameter.type = AnimationParameterType::Vector3;
    graph.parameters.push_back(parameter);
    BindPlayerCameraLookParameter(entities, player, rig, graph, &scene);
    EXPECT_GT(graph.parameters[0].vector.y, 3.F); // current look pitch, before next gimbal pass
    EXPECT_NEAR(ComposeSceneObjectWorldFrame(entities, rigidMarker).position.y,
        graph.parameters[0].vector.y, .001F);
    const auto noLegacyTarget = graph.parameters[0].vector;
    entities.AddComponent<BoneAttachment3DComponent>(separateAnchor, separate);
    entities.GetComponent<PlayerComponent>(player).cameraGimbalAnchor = separateAnchor;
    BindPlayerCameraLookParameter(entities, player, rig, graph, &scene);
    EXPECT_NEAR(Math::Length(graph.parameters[0].vector - noLegacyTarget), 0.F, .001F);
    entities.RemoveComponent<BoneAttachment3DComponent>(separateAnchor);
    auto& posed = entities.GetComponent<Skeleton3DComponent>(rig);
    posed.pose = {{{0.F, 1.8F, 0.F}, head.localRotation, {1.F,1.F,1.F}}};
    ASSERT_EQ(SyncBoneAttachment3DObjects(entities, scene).bound, 1U);
    UpdateBoneChildCameraGimbals(entities, .1F, player);
    entities.AddComponent<BoneAttachment3DComponent>(separateAnchor, separate);
    UpdatePlayerCameraGimbal(entities, scene, player, .1F);
    entities.RemoveComponent<BoneAttachment3DComponent>(separateAnchor);
    EXPECT_FALSE(entities.GetComponent<PlayerComponent>(player).cameraGimbalSeeded);
    scene.Update(entities);
    const auto actual = entities.GetComponent<WorldTransformComponent>(camera);
    EXPECT_NEAR(actual.worldPosition.y, 1.7F, .001F);
    EXPECT_GT(actual.worldPosition.x, 9.8F);
    EXPECT_LT(actual.worldPosition.x, 10.1F);
    EXPECT_GT(Math::RotateVector(actual.worldRotation, {0.F,0.F,-1.F}).y, .2F);
    const auto evaluated = ComposeSceneObjectWorldFrame(entities, camera);
    EXPECT_NEAR(evaluated.position.y, actual.worldPosition.y, .001F);
    EXPECT_NEAR(evaluated.rotation.x, actual.worldRotation.x, .001F);
    EXPECT_EQ(entities.GetComponent<TransformComponent>(camera).localPosition, cameraAuthored.localPosition);
    EXPECT_EQ(entities.GetComponent<TransformComponent>(camera).localRotation, cameraAuthored.localRotation);
    EXPECT_EQ(entities.GetComponent<HierarchyComponent>(camera).parent, anchor);
    const auto expected = actual.worldPosition + Math::RotateVector(actual.worldRotation,
        {0.F, 0.F, -1.F}) * 10.F;
    const auto actualMarker = ComposeSceneObjectWorldFrame(entities, rigidMarker).position;
    EXPECT_NEAR(Math::Length(actualMarker - expected), 0.F, .001F);
    AnimationGraphNode look;
    look.id = 2U;
    look.kind = AnimationGraphNodeKind::LookAt;
    look.targetSource = AnimationGraphTargetSource::Object;
    look.externalSceneTarget = rigidMarker;
    graph.nodes[1] = look;
    ResolveAnimationGraphObjectTargets(entities, rig, graph);
    ASSERT_EQ(graph.resolvedObjectTargets.size(), 1U);
    graph.nodes[1].externalSceneTarget = marker;
    ResolveAnimationGraphObjectTargets(entities, rig, graph);
    EXPECT_TRUE(graph.resolvedObjectTargets.empty()); // cannot chase the same rig's evaluated bones

    entities.GetComponent<CameraComponent>(camera).boneGimbalHalfLife = 0.F;
    UpdateBoneChildCameraGimbals(entities, .1F, player);
    scene.Update(entities);
    EXPECT_NEAR(entities.GetComponent<WorldTransformComponent>(camera).worldPosition.y, 1.8F, .001F);

    entities.GetComponent<CameraComponent>(camera).boneMotionGimbal = false;
    UpdateBoneChildCameraGimbals(entities, 0.F);
    scene.Update(entities);
    EXPECT_FALSE(entities.GetComponent<CameraComponent>(camera).boneGimbalActive);
    EXPECT_EQ(FindPlayerLookTarget(entities, player), camera);
    EXPECT_GT(std::fabs(entities.GetComponent<WorldTransformComponent>(camera).worldRotation.z), .1F);
    entities.GetComponent<CameraComponent>(camera).boneMotionGimbal = true;
    UpdateBoneChildCameraGimbals(entities, 0.F);
    ASSERT_TRUE(entities.GetComponent<CameraComponent>(camera).boneGimbalActive);
    entities.GetComponent<BoneAttachment3DComponent>(anchor).boneName = "missing";
    ASSERT_EQ(SyncBoneAttachment3DObjects(entities, scene).bound, 0U);
    UpdateBoneChildCameraGimbals(entities, .1F);
    scene.Update(entities);
    EXPECT_FALSE(entities.GetComponent<CameraComponent>(camera).boneGimbalActive);
    entities.GetComponent<BoneAttachment3DComponent>(anchor).boneName = "camera_bone";
    ASSERT_EQ(SyncBoneAttachment3DObjects(entities, scene).bound, 1U);
    UpdateBoneChildCameraGimbals(entities, 0.F);
    ASSERT_TRUE(entities.GetComponent<CameraComponent>(camera).boneGimbalActive);
    scene.SetParent(entities, camera, player);
    UpdateBoneChildCameraGimbals(entities, 0.F);
    scene.Update(entities);
    EXPECT_FALSE(entities.GetComponent<CameraComponent>(camera).boneGimbalActive);
    EXPECT_EQ(entities.GetComponent<TransformComponent>(camera).localPosition, cameraAuthored.localPosition);
}

TEST(PlayerCameraGimbalTest, ObjectSourceFollowsChildOfCameraAndClearsOnDeletion) {
    Memory::MemoryManager memory;
    Events::EventSystem events;
    EntityManager entities(memory.GetDefaultAllocator(), events);
    SceneGraph scene;
    const auto body = entities.CreateEntity();
    const auto skeleton = entities.CreateEntity();
    const auto camera = entities.CreateEntity();
    const auto marker = entities.CreateEntity();
    for (const auto e : {body, skeleton, camera, marker}) scene.AttachTransform(entities, e, {});
    scene.SetParent(entities, skeleton, body);
    scene.SetParent(entities, camera, body);
    scene.SetParent(entities, marker, camera);
    TransformComponent target{};
    target.localPosition.z = -8.F;
    scene.SetLocalTransform(entities, marker, target);
    TransformComponent root{};
    root.localPosition.x = 5.F;
    scene.SetLocalTransform(entities, body, root);

    AnimationGraphNode look;
    look.id = 2U;
    look.kind = AnimationGraphNodeKind::LookAt;
    look.inputs = {0U};
    look.bones = {"head"};
    look.pole = {0.F, 0.F, -1.F};
    look.value = 1.F;
    look.targetSource = AnimationGraphTargetSource::Object;
    look.externalSceneTarget = marker;
    AnimationGraphComponent graph;
    graph.nodes[1] = look;
    Skeleton3DComponent rig;
    SkeletonBone head{};
    head.name = "head";
    rig.bones = {head};

    ResolveAnimationGraphObjectTargets(entities, skeleton, graph);
    ASSERT_EQ(graph.resolvedObjectTargets.size(), 1U);
    EXPECT_NEAR(graph.resolvedObjectTargets[0].second.z, -8.F, .001F);
    ASSERT_TRUE(StepSkeletalAnimationGraphPreview(graph, {}, 0.F, rig));
    const auto first = Math::RotateVector(rig.pose[0].rotation, {0.F, 0.F, -1.F});
    EXPECT_NEAR(first.z, -1.F, .001F);

    TransformComponent turn{};
    ASSERT_TRUE(Math::TryMakeAxisAngle({0.F, 1.F, 0.F}, 1.5707963F, turn.localRotation));
    scene.SetLocalTransform(entities, camera, turn);
    root.localPosition.x = 12.F;
    scene.SetLocalTransform(entities, body, root);
    ResolveAnimationGraphObjectTargets(entities, skeleton, graph);
    ASSERT_EQ(graph.resolvedObjectTargets.size(), 1U);
    EXPECT_NEAR(graph.resolvedObjectTargets[0].second.x, -8.F, .001F);
    ASSERT_TRUE(StepSkeletalAnimationGraphPreview(graph, {}, 0.F, rig));
    const auto second = Math::RotateVector(rig.pose[0].rotation, {0.F, 0.F, -1.F});
    EXPECT_NEAR(second.x, -1.F, .001F);

    entities.DestroyEntity(marker);
    ResolveAnimationGraphObjectTargets(entities, skeleton, graph);
    EXPECT_TRUE(graph.resolvedObjectTargets.empty());
}

} // namespace
} // namespace AE::Scene::Tests
