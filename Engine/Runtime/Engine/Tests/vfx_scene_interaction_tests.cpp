// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include <gtest/gtest.h>
#include "vfx_scene_interaction.h"
#include "entity_manager.h"
#include "event_system.h"
#include "memory_manager.h"
#include "scene_graph.h"
#include "collider_component.h"
#include "transform_component.h"

namespace AE::Core::Tests {
TEST(VfxSceneInteraction, UsesWorldPoseScaleMotionAndResetsStaleEntities) {
    Memory::MemoryManager memory;
    Events::EventSystem events;
    Scene::EntityManager em(memory.GetDefaultAllocator(), events);
    Scene::SceneGraph graph;
    const auto parent = em.CreateEntity();
    const auto child = em.CreateEntity();
    Scene::TransformComponent parentPose{};
    parentPose.localPosition = {2.0F,0.0F,0.0F};
    parentPose.localScale = {2.0F,2.0F,2.0F};
    graph.AttachTransform(em,parent,parentPose);
    Scene::TransformComponent childPose{};
    childPose.localPosition = {1.0F,0.0F,0.0F};
    graph.AttachTransform(em,child,childPose);
    graph.SetParent(em,child,parent);
    em.AddComponent<Scene::ColliderComponent>(child, Scene::ColliderComponent{});
    graph.Update(em);
    VfxSceneInteraction tracker;
    auto volumes = tracker.Collect(em,0.1F);
    ASSERT_EQ(volumes.size(),1U);
    EXPECT_FLOAT_EQ(volumes[0].center.x,4.0F);
    EXPECT_FLOAT_EQ(volumes[0].halfExtents.x,1.0F);
    EXPECT_FLOAT_EQ(volumes[0].velocity.x,0.0F);
    parentPose.localPosition.x += 0.5F;
    graph.SetLocalTransform(em,parent,parentPose);
    graph.Update(em);
    volumes = tracker.Collect(em,0.1F);
    ASSERT_EQ(volumes.size(),1U);
    EXPECT_FLOAT_EQ(volumes[0].velocity.x,5.0F);
    parentPose.localPosition.x += 100.0F;
    graph.SetLocalTransform(em,parent,parentPose);
    graph.Update(em);
    volumes = tracker.Collect(em,0.1F);
    ASSERT_EQ(volumes.size(),1U);
    EXPECT_FLOAT_EQ(volumes[0].velocity.x,0.0F);
    em.GetComponent<Scene::ColliderComponent>(child).disabled = true;
    EXPECT_TRUE(tracker.Collect(em,0.1F).empty());
    em.GetComponent<Scene::ColliderComponent>(child).disabled = false;
    EXPECT_FLOAT_EQ(tracker.Collect(em,0.1F).front().velocity.x,0.0F);
    tracker.Reset();
    EXPECT_FLOAT_EQ(tracker.Collect(em,0.1F).front().velocity.x,0.0F);
}
TEST(VfxSceneInteraction, AngularWakeUsesShortestWorldRotationAndRejectsTeleport) {
    Memory::MemoryManager memory;Events::EventSystem events;
    Scene::EntityManager em(memory.GetDefaultAllocator(),events);Scene::SceneGraph graph;
    auto entity=em.CreateEntity();Scene::TransformComponent pose{};
    graph.AttachTransform(em,entity,pose);
    em.AddComponent<Scene::ColliderComponent>(entity,Scene::ColliderComponent{});
    graph.Update(em);VfxSceneInteraction tracker;
    auto volumes=tracker.Collect(em,.1F);ASSERT_EQ(volumes.size(),1U);
    EXPECT_FALSE(VFX::IsVfxColliderMoving(volumes[0]));
    ASSERT_TRUE(Math::TryMakeAxisAngle({0,0,1},.2F,pose.localRotation));
    graph.SetLocalTransform(em,entity,pose);graph.Update(em);
    volumes=tracker.Collect(em,.1F);ASSERT_EQ(volumes.size(),1U);
    EXPECT_NEAR(volumes[0].angularVelocity.z,2.F,1e-5F);
    EXPECT_TRUE(VFX::IsVfxColliderMoving(volumes[0]));
    auto tangent=VFX::VfxColliderSurfaceVelocity(volumes[0],{1,0,0});
    EXPECT_NEAR(tangent.y,2.F,1e-5F);
    pose.localRotation={-pose.localRotation.x,-pose.localRotation.y,-pose.localRotation.z,-pose.localRotation.w};
    graph.SetLocalTransform(em,entity,pose);graph.Update(em);
    volumes=tracker.Collect(em,.1F);ASSERT_EQ(volumes.size(),1U);
    EXPECT_FALSE(VFX::IsVfxColliderMoving(volumes[0]));
    ASSERT_TRUE(Math::TryMakeAxisAngle({0,0,1},3.F,pose.localRotation));
    graph.SetLocalTransform(em,entity,pose);graph.Update(em);
    volumes=tracker.Collect(em,.1F);ASSERT_EQ(volumes.size(),1U);
    EXPECT_FALSE(VFX::IsVfxColliderMoving(volumes[0]));
    pose.localPosition.x=100.F;
    ASSERT_TRUE(Math::TryMakeAxisAngle({0,0,1},3.2F,pose.localRotation));
    graph.SetLocalTransform(em,entity,pose);graph.Update(em);
    volumes=tracker.Collect(em,.1F);ASSERT_EQ(volumes.size(),1U);
    EXPECT_FALSE(VFX::IsVfxColliderMoving(volumes[0]));
}
} // namespace AE::Core::Tests
