// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_graph.h"
#include "animation_clip_asset.h"
#include "animation_external_node.h"
#include "animation_graph.h"
#include "native_plugin_host.h"
#include "plugin_service_registry.h"
#include "retarget_humanoid.h"
#include "scalar.h"
#include "skeleton_3d.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <gtest/gtest.h>

namespace AE::PluginRuntime {
const AeGraphService* GraphServiceTable() noexcept;
namespace Tests {
#ifdef AE_POSEWARPING_LIBRARY_PATH
namespace {

constexpr const char* kNode = "posewarping.orientation";
constexpr Asset::AssetGuid kClip{42};

Math::Quaternion GlobalRotation(const Scene::Skeleton3DComponent& s, int bone) {
    Math::Quaternion value{};
    for (; bone >= 0; bone = s.bones[bone].parentIndex) {
        value = Math::Multiply(s.pose[bone].rotation, value);
    }
    return value;
}

class PoseWarpingGraphTest : public ::testing::Test {
protected:
    Plugins::PluginServiceRegistry services;
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host{registry, &services};
    Scene::AnimationGraphComponent graph, control;
    Scene::Skeleton3DComponent skeleton, unwarped;
    Scene::AnimationDriverComponent mixer;
    Asset::AnimationClipAsset clip;
    int hips{}, chest{}, thigh{};

    void SetUp() override {
        ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
        const auto loaded = host.Load(AE_POSEWARPING_LIBRARY_PATH);
        ASSERT_TRUE(loaded.IsLoaded()) << loaded.message;
        const auto& reference = Retarget::GetHumanoidReference().skeleton;
        hips = Retarget::FindBone(reference, "AE_Hips_CE");
        chest = Retarget::FindBone(reference, "AE_Spine5_CE");
        thigh = Retarget::FindBone(reference, "AE_Thigh_LE");
        ASSERT_GE(hips, 0);
        ASSERT_GE(chest, 0);
        ASSERT_GE(thigh, 0);
        clip.durationSeconds = 2.0;
        for (const auto& r : reference.bones) {
            auto& b = skeleton.bones.emplace_back();
            b.name = r.name;
            b.parentIndex = r.parent;
            b.localPosition = r.position;
            b.localRotation = r.rotation;
            b.localScale = {r.scale, r.scale, r.scale};
            Asset::AnimationAssetSample first;
            first.pose.position = b.localPosition;
            first.pose.rotation = b.localRotation;
            first.pose.scale = b.localScale;
            auto last = first;
            last.timeSeconds = clip.durationSeconds;
            if (b.name == "AE_Root_CE") last.pose.position.z += 2.0F;
            if (b.name == "AE_Thigh_LE" || b.name == "AE_Thigh_RE") {
                Math::Quaternion swing;
                ASSERT_TRUE(Math::TryMakeAxisAngle({1, 0, 0}, b.name == "AE_Thigh_LE" ? 0.45F : -0.45F, swing));
                last.pose.rotation = Math::Multiply(first.pose.rotation, swing);
            }
            clip.bones.push_back({b.name, {first, last}});
        }
        unwarped = skeleton;
        mixer.rootMotion = Scene::AnimationRootMotionMode::ApplyToTarget;
        mixer.rootMotionBone = "AE_Root_CE";

        graph.nodes.resize(3);
        graph.nodes[0].id = 1;
        graph.nodes[0].kind = Scene::AnimationGraphNodeKind::Output;
        graph.nodes[0].inputs = {3};
        graph.nodes[1].id = 2;
        graph.nodes[1].kind = Scene::AnimationGraphNodeKind::Clip;
        graph.nodes[1].clip = kClip;
        graph.nodes[1].loop = false;
        graph.nodes[2].id = 3;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(graph.nodes[2], kNode));
        ASSERT_EQ(graph.nodes[2].inputs.size(), 1U);
        graph.nodes[2].inputs = {2};
        ASSERT_TRUE(Scene::ValidateAnimationExternalNode(graph.nodes[2]).empty());
        control = graph;
        control.nodes.pop_back();
        control.nodes[0].inputs = {2};
    }
    void Set(const char* name, float number, const std::string& text = {}) {
        auto& node = graph.nodes[2];
        const auto fields = Scene::DescribeAnimationExternalNode(node);
        const auto field = std::ranges::find(fields, name, &Scene::AnimationExternalField::name);
        ASSERT_NE(field, fields.end()) << name;
        ASSERT_TRUE(Scene::SetAnimationExternalSetting(node, *field, number, text)) << name;
    }
    void Step(const float dt) {
        const auto resolve = [this](Asset::AssetGuid id) { return id == kClip ? &clip : nullptr; };
        ASSERT_TRUE(Scene::StepSkeletalAnimationGraph(graph, resolve, dt, skeleton, mixer));
        ASSERT_TRUE(Scene::StepSkeletalAnimationGraph(control, resolve, dt, unwarped, mixer));
    }
    bool SamePose() const {
        return std::ranges::equal(skeleton.pose, unwarped.pose, [](const auto& a, const auto& b) {
            return a.position == b.position && a.rotation == b.rotation && a.scale == b.scale;
        });
    }
    void ExpectYaw(int bone, float degrees) {
        Math::Quaternion yaw;
        ASSERT_TRUE(Math::TryMakeAxisAngle({0, 1, 0}, Math::DegToRad(degrees), yaw));
        const auto actual = GlobalRotation(skeleton, bone);
        const auto expected = Math::Multiply(yaw, GlobalRotation(unwarped, bone));
        for (const auto& axis : {Math::Vector3{0,0,1}, Math::Vector3{0,1,0}, Math::Vector3{1,0,0}})
            EXPECT_LT(Math::Length(Math::RotateVector(actual, axis) - Math::RotateVector(expected, axis)), 1.e-4F);
    }
};

TEST_F(PoseWarpingGraphTest, NativeNodeTurnsLowerBodyAndPreservesChestAndRootMotion) {
    const auto type = Scene::AnimationExternalNodes().Find(kNode);
    ASSERT_NE(type, nullptr);
    EXPECT_EQ(type->Presentation().displayName, "Orientation Warp");
    EXPECT_TRUE(type->IsPoseModifier());
    EXPECT_FALSE(type->IsRootWarp());

    Set("target_heading", -38.F);
    Set("yaw_rate", 0.F);
    Step(0.2F);
    Step(0.2F);
    ExpectYaw(hips, -38.F);
    ExpectYaw(thigh, -38.F);
    ExpectYaw(chest, 0.F);
    ASSERT_EQ(skeleton.pose.size(), unwarped.pose.size());
    for (std::size_t i = 0; i < skeleton.pose.size(); ++i) {
        EXPECT_EQ(skeleton.pose[i].position, unwarped.pose[i].position);
        EXPECT_EQ(skeleton.pose[i].scale, unwarped.pose[i].scale);
    }
    EXPECT_EQ(skeleton.pose[0].rotation, unwarped.pose[0].rotation);
    EXPECT_EQ(graph.nodeStates[1].timeSeconds, control.nodeStates[1].timeSeconds);
    EXPECT_NEAR(graph.rootMotionDelta.z, 0.2F, 1.e-5F);
    EXPECT_EQ(graph.rootMotionDelta, control.rootMotionDelta);
    EXPECT_FALSE(graph.rootWarp.valid);

    Set("target_heading", 38.F);
    Set("chest_follow", 0.25F);
    Step(0.F);
    ExpectYaw(hips, 38.F);
    ExpectYaw(chest, 9.5F);
    Set("weight", 0.F);
    const double time = graph.nodeStates[1].timeSeconds;
    Step(0.1F);
    EXPECT_GT(graph.nodeStates[1].timeSeconds, time);
    EXPECT_TRUE(SamePose());
}

TEST_F(PoseWarpingGraphTest, CharacterParametersDriveYawAndIdleWithoutScripts) {
    graph.parameters = {
        {"Direction", Scene::AnimationParameterType::Float, 0.F, {}, Scene::AnimationParameterSource::CharacterDirection},
        {"Speed", Scene::AnimationParameterType::Float, 0.F, {}, Scene::AnimationParameterSource::CharacterSpeed}
    };
    Set("character_direction", 0.F, "Direction");
    Set("character_speed", 0.F, "Speed");
    Set("yaw_rate", 100.F);
    const auto speed = [&](const Math::Vector3& velocity) {
        EXPECT_EQ(Scene::WriteCharacterAnimationParameters(graph, velocity, {0,1,0}, {}, true), 2U);
    };
    speed({1.F, 0.F, -1.F}); // controller's +45 degrees right
    Step(0.1F);
    ExpectYaw(hips, -10.F); // rate-limited pose in skeleton coordinates
    Step(0.1F);
    ExpectYaw(hips, -20.F);
    speed({});
    Step(0.1F);
    ExpectYaw(hips, -10.F);
    Step(0.1F);
    EXPECT_TRUE(SamePose());
}

TEST_F(PoseWarpingGraphTest, VectorDirectionClampsAndFadesSmoothlyAtTheRearSeam) {
    graph.parameters = {{"Move", Scene::AnimationParameterType::Vector3, 0.F, {1,0,0}}};
    Set("direction_parameter", 0.F, "Move");
    Set("max_yaw", 45.F);
    Set("yaw_rate", 0.F);
    Step(0.1F);
    ExpectYaw(hips, 45.F);
    graph.parameters[0].vector = {-1,0,0};
    Step(0.1F);
    ExpectYaw(hips, -45.F);
    graph.parameters[0].vector = {0.001F,0,-1.F};
    Step(0.1F);
    ExpectYaw(hips, 0.F);
    graph.parameters[0].vector.x = -0.001F;
    Step(0.1F);
    ExpectYaw(hips, 0.F);
    graph.parameters.clear(); // missing binding should not move any bone
    Step(0.1F);
    EXPECT_TRUE(SamePose());
}

TEST_F(PoseWarpingGraphTest, ExplicitNamesWorkAndNonuniformScaleDoesNotPartiallyWrite) {
    skeleton.bones[hips].name = unwarped.bones[hips].name = clip.bones[hips].bone = "ArtistPelvis";
    skeleton.bones[chest].name = unwarped.bones[chest].name = clip.bones[chest].bone = "ArtistChest";
    Set("pelvis", 0.F, "ArtistPelvis");
    Set("chest", 0.F, "ArtistChest");
    Set("source_heading", 30.F);
    Set("target_heading", 50.F);
    Set("yaw_rate", 0.F);
    Step(0.1F);
    ExpectYaw(hips, 20.F);
    ExpectYaw(chest, 0.F);

    // The invalid chest is found after the pelvis was evaluated, so any early
    // write at the hips would make the two poses differ.
    for (auto& key : clip.bones[chest].samples) key.pose.scale.x = 1.4F;
    Step(0.1F);
    EXPECT_TRUE(SamePose());
}

TEST_F(PoseWarpingGraphTest, BadMappingsPassThroughAndRetargetedRolesMapWithQuickSetup) {
    const auto type = Scene::AnimationExternalNodes().Find(kNode);
    ASSERT_NE(type, nullptr);
    std::vector<Scene::AnimationSetupBone> setupBones;
    for (const auto& b : skeleton.bones) setupBones.push_back({b.name, b.parentIndex, {}, {}});
    const Scene::AnimationSetupRig rig{setupBones, {}};
    const auto plan = type->QuickSetup(rig, Scene::AnimationSetupAction::Stance);
    ASSERT_EQ(plan.values.size(), 2U);
    EXPECT_EQ(plan.values[0].text, "AE_Hips_CE");
    EXPECT_EQ(plan.values[1].text, "AE_Spine5_CE");
    Set("target_heading", 40.F);
    Set("pelvis", 0.F, "AE_Root_CE");
    Step(0.1F);
    EXPECT_TRUE(SamePose());
    Set("pelvis", 0.F, "AE_Hips_CE");
    Set("chest", 0.F, "missing");
    Step(0.1F);
    EXPECT_TRUE(SamePose());

    Set("chest", 0.F, "AE_Spine5_CE");
    Step(0.1F);
    EXPECT_FALSE(SamePose());
    EXPECT_TRUE(host.Unload("ae.posewarping"));
    Step(0.1F);
    EXPECT_TRUE(SamePose());
}

} // namespace
#endif
} // namespace Tests
} // namespace AE::PluginRuntime
