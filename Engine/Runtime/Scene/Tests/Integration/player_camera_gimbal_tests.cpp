// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "player_camera_gimbal.h"

#include <gtest/gtest.h>

#include "animation_graph_component.h"
#include "animation_graph.h"
#include "bone_attachment_3d.h"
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
