// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include <gtest/gtest.h>
#include "editor_transform_fields.h"

namespace AE::Editor::Tests {
namespace {
using namespace TransformFields;
void ExpectVector(Math::Vector3 actual, Math::Vector3 expected) {
    EXPECT_NEAR(actual.x,expected.x,1e-4F);EXPECT_NEAR(actual.y,expected.y,1e-4F);EXPECT_NEAR(actual.z,expected.z,1e-4F);
}
TEST(InspectorTransformFieldsTest, RelativePreservesAuthoredTurnsAndOrder) {
    Scene::TransformComponent t;
    t.eulerOrder=Math::EulerOrder::ZYX;
    t.topLevel=true;
    const Math::Vector3 rotation{6.4F,.2F,.1F};
    ASSERT_TRUE(Write(t,Channel::Rotation,nullptr,rotation));
    Math::Vector3 actual{};
    ASSERT_TRUE(Read(t,Channel::Rotation,nullptr,actual)); ExpectVector(actual,rotation);
    EXPECT_TRUE(t.topLevel);EXPECT_EQ(t.eulerOrder,Math::EulerOrder::ZYX);
}
TEST(InspectorTransformFieldsTest, WorldLocationEditsOnlyLocation) {
    Math::Trs parent{{12.F,-3.F,4.F},{},{2.F,3.F,4.F}};
    ASSERT_TRUE(Math::TryMakeEuler({.3F,.5F,-.1F},parent.rotation));
    Scene::TransformComponent t;
    t.localScale={3.F,2.F,1.F};t.localPosition={1.F,2.F,3.F};
    const auto before=t;
    const Math::Vector3 target{20.F,10.F,-2.F};
    ASSERT_TRUE(Write(t,Channel::Location,&parent,target));
    Math::Vector3 read{};ASSERT_TRUE(Read(t,Channel::Location,&parent,read));ExpectVector(read,target);
    EXPECT_EQ(t.localScale,before.localScale);EXPECT_EQ(t.localRotation,before.localRotation);
    EXPECT_EQ(t.localEulerRadians,before.localEulerRadians);
}
TEST(InspectorTransformFieldsTest, WorldRotationAndScalePreserveOtherChannels) {
    Math::Trs parent{{1.F,2.F,3.F},{},{2.F,3.F,4.F}};
    ASSERT_TRUE(Math::TryMakeEuler({.2F,-.7F,.3F},parent.rotation));
    Scene::TransformComponent t;t.eulerOrder=Math::EulerOrder::ZYX;t.localPosition={1.F,2.F,3.F};
    const auto before=t;
    const Math::Vector3 angles{.1F,.2F,.3F};
    ASSERT_TRUE(Write(t,Channel::Rotation,&parent,angles));
    Math::Vector3 result{};ASSERT_TRUE(Read(t,Channel::Rotation,&parent,result));ExpectVector(result,angles);
    EXPECT_EQ(t.localScale,before.localScale);EXPECT_EQ(t.localPosition,before.localPosition);
    const auto rotation=t.localRotation;
    ASSERT_TRUE(Write(t,Channel::Scale,&parent,{4.F,9.F,2.F}));
    ASSERT_TRUE(Read(t,Channel::Scale,&parent,result));ExpectVector(result,{4.F,9.F,2.F});
    EXPECT_EQ(t.localPosition,before.localPosition);EXPECT_EQ(t.localRotation,rotation);
}
TEST(InspectorTransformFieldsTest, RotationOrderAndModeDoNotChangeOrientation) {
    Scene::TransformComponent t;
    ASSERT_TRUE(Write(t,Channel::Rotation,nullptr,{.3F,.4F,.5F}));const auto q=t.localRotation;
    for(int i=0;i<6;++i){ASSERT_TRUE(SetRotationOrder(t,static_cast<Math::EulerOrder>(i)));EXPECT_EQ(t.localRotation,q);}
    ASSERT_TRUE(SetRotationMode(t,Scene::RotationEditMode::Quaternion));EXPECT_EQ(t.localRotation,q);
    ASSERT_TRUE(Write(t,Channel::Rotation,nullptr,{.4F,.5F,.6F}));EXPECT_EQ(t.rotationEditMode,Scene::RotationEditMode::Quaternion);
    const auto q2=t.localRotation;ASSERT_TRUE(SetRotationMode(t,Scene::RotationEditMode::Euler));EXPECT_EQ(t.localRotation,q2);
}
TEST(InspectorTransformFieldsTest, LocalAxisLocksFreezeOnlySelectedChannels) {
    Scene::TransformComponent before,edited;
    before.localPosition={1.F,2.F,3.F};before.localScale={1.F,2.F,3.F};before.editorLocationLocks=1U;before.editorRotationLocks=2U;before.editorScaleLocks=4U;
    ASSERT_TRUE(Write(before,Channel::Rotation,nullptr,{.1F,.2F,.3F}));edited=before;
    edited.localPosition={4.F,5.F,6.F};edited.localScale={4.F,5.F,6.F};ASSERT_TRUE(Write(edited,Channel::Rotation,nullptr,{.4F,.5F,.6F}));
    ASSERT_TRUE(ApplyAxisLocks(before,edited));ExpectVector(edited.localPosition,{1.F,5.F,6.F});ExpectVector(edited.localScale,{4.F,5.F,3.F});
    ExpectVector(edited.localEulerRadians,{.4F,.2F,.6F});
}
TEST(InspectorTransformFieldsTest, PivotStaysFixedDuringRotateAndScaleUnderParent) {
    Scene::WorldTransformComponent parent{{3.F,4.F,5.F},{},{2.F,3.F,4.F},false};
    ASSERT_TRUE(Math::TryMakeEuler({.2F,.3F,.4F},parent.worldRotation));
    Scene::TransformComponent before;before.localPosition={4.F,5.F,6.F};before.editorPivotOffset={1.F,-2.F,3.F};
    auto edited=before;
    ASSERT_TRUE(Write(edited,Channel::Rotation,nullptr,{.5F,.6F,.3F}));edited.localScale={2.F,1.5F,3.F};
    const auto expected=Scene::TransformWorldPoint(Scene::ComposeWorldTransform(parent,before),before.editorPivotOffset);
    ASSERT_TRUE(PreservePivot(parent,before,edited));
    ExpectVector(Scene::TransformWorldPoint(Scene::ComposeWorldTransform(parent,edited),edited.editorPivotOffset),expected);
    before.absoluteLocation=true;edited=before;edited.localScale={2.F,3.F,1.F};
    const auto absolutePivot=Scene::TransformWorldPoint(Scene::ComposeWorldTransform(parent,before),before.editorPivotOffset);
    ASSERT_TRUE(PreservePivot(parent,before,edited));ExpectVector(Scene::TransformWorldPoint(Scene::ComposeWorldTransform(parent,edited),edited.editorPivotOffset),absolutePivot);
}
TEST(InspectorTransformFieldsTest, RebaseRejectsSingularInheritedChannelWithoutMutating) {
    Scene::WorldTransformComponent parent{{},{},{1.F,0.F,1.F},false};
    Scene::WorldTransformComponent target{{1.F,2.F,3.F},{},{1.F,1.F,1.F},false};
    Scene::TransformComponent t;auto before=t;
    EXPECT_FALSE(Scene::TryResolveLocalFromWorld(parent,target,t));EXPECT_EQ(t,before);
    t.absoluteLocation=true;t.absoluteScale=true;
    EXPECT_TRUE(Scene::TryResolveLocalFromWorld(parent,target,t));ExpectVector(t.localPosition,target.worldPosition);ExpectVector(t.localScale,target.worldScale);
}
TEST(InspectorTransformFieldsTest, InvalidWorldInverseLeavesAuthoredPoseUnchanged) {
    Scene::TransformComponent t;t.localPosition={1.F,2.F,3.F};t.localScale={1.F,3.F,2.F};
    const auto before=t;
    Math::Trs singular{{},{},{1.F,0.F,1.F}};
    EXPECT_FALSE(Write(t,Channel::Location,&singular,{1.F,2.F,3.F}));
    EXPECT_FALSE(Write(t,Channel::Scale,&singular,{1.F,2.F,3.F}));
    EXPECT_EQ(t.localPosition,before.localPosition);EXPECT_EQ(t.localScale,before.localScale);
    EXPECT_EQ(t.localRotation,before.localRotation);
}
}
} // namespace AE::Editor::Tests
