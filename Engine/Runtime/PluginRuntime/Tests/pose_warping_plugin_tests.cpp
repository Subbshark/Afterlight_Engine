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
#include "time_pose_contract.h"

#include <limits>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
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

constexpr const char* kLean = "posewarping.lean";

class LeanGraphTest : public PoseWarpingGraphTest {
protected:
    int spine{};
    void SetUp() override {
        PoseWarpingGraphTest::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        spine = Retarget::FindBone(Retarget::GetHumanoidReference().skeleton, "AE_Spine1_CE");
        ASSERT_GT(spine, hips);
        graph.nodes[2] = {};
        graph.nodes[2].id = 3;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(graph.nodes[2], kLean));
        graph.nodes[2].inputs = {2};
        ASSERT_TRUE(Scene::ValidateAnimationExternalNode(graph.nodes[2]).empty());
        graph.parameters = {{"Acceleration", Scene::AnimationParameterType::Vector3, 0.F, {8,0,0}}};
    }
    Math::Vector3 Tilt(int i) const {
        // Isolate the additive swing from arbitrary incoming joint axes.
        const auto delta = Math::Multiply(GlobalRotation(skeleton,i), Math::Conjugate(GlobalRotation(unwarped,i)));
        return Math::RotateVector(delta, {0,1,0});
    }
    void CheckUnchangedChannels() const {
        ASSERT_EQ(skeleton.pose.size(), unwarped.pose.size());
        for (int i = 0; i < static_cast<int>(skeleton.pose.size()); ++i) {
            EXPECT_EQ(skeleton.pose[i].position, unwarped.pose[i].position);
            EXPECT_EQ(skeleton.pose[i].scale, unwarped.pose[i].scale);
            if (i != spine && i != chest) EXPECT_EQ(skeleton.pose[i].rotation, unwarped.pose[i].rotation);
        }
        EXPECT_EQ(graph.nodeStates[1].timeSeconds, control.nodeStates[1].timeSeconds);
        EXPECT_EQ(graph.rootMotionDelta, control.rootMotionDelta);
        EXPECT_EQ(graph.firedEvents, control.firedEvents);
        EXPECT_FALSE(graph.rootWarp.valid);
    }
};

TEST_F(LeanGraphTest, RigSpaceSwingIsAdditiveAndBoundedAcrossRotatedParents) {
    const auto type = Scene::AnimationExternalNodes().Find(kLean);
    ASSERT_TRUE(type && type->OfferedInPalette() && type->IsPoseModifier() && type->AcceptsRestPose());
    EXPECT_FALSE(type->WantsFootContact() || type->IsRootWarp());
    EXPECT_EQ(type->Presentation().displayName, "Procedural Lean");
    Math::Quaternion yaw;
    ASSERT_TRUE(Math::TryMakeAxisAngle({0,1,0}, 1.1F, yaw));
    for (const int joint : {hips, spine+1})
        for (auto& sample : clip.bones[joint].samples)
            sample.pose.rotation = Math::Multiply(yaw, sample.pose.rotation);
    clip.events = {{.15,"beat"}};
    Set("response",0);
    for (const float sign : {1.F,-1.F}) {
        graph.parameters[0].vector = {8.F*sign,30.F,0.F};
        Step(.1F);
        EXPECT_NEAR(Tilt(chest).x, sign*std::sin(Math::DegToRad(14.F)), 1.e-5F);
        EXPECT_NEAR(Tilt(spine).x, sign*std::sin(Math::DegToRad(5.6F)), 1.e-5F);
        EXPECT_NEAR(Tilt(chest).z, 0.F, 1.e-5F);
        CheckUnchangedChannels();
        graph.parameters[0].vector = {0.F,0.F,15.F*sign};
        Step(.1F);
        EXPECT_NEAR(Tilt(chest).z, std::sin(Math::DegToRad(sign > 0.F ? 10.F : -8.F)), 1.e-5F);
        CheckUnchangedChannels();
    }
    Set("spine_share", 0.F);
    Set("weight", .5F);
    Step(.1F);
    EXPECT_EQ(skeleton.pose[spine].rotation, unwarped.pose[spine].rotation);
    EXPECT_NEAR(Tilt(chest).z, std::sin(Math::DegToRad(-4.F)), 1.e-5F);
    Set("spine_share", 1.F);
    Step(.1F);
    EXPECT_EQ(skeleton.pose[chest].rotation, unwarped.pose[chest].rotation);
    EXPECT_NEAR(Tilt(chest).z, std::sin(Math::DegToRad(-4.F)), 1.e-5F);
}

TEST_F(LeanGraphTest, LiveTuningDoesNotRestartClipAndDiagonalLeanHasATotalLimit) {
    Set("response",0);
    Set("strength",2);
    Set("side_limit",35);
    Set("forward_limit",35);
    graph.parameters[0].vector = {10,0,10};
    Step(.1F);
    EXPECT_NEAR(Tilt(chest).y,std::cos(Math::DegToRad(35.F)),1.e-5F);
    EXPECT_NEAR(Tilt(chest).x,Tilt(chest).z,1.e-5F);
    Set("manual_preview",1);
    Set("preview_x",-6);
    Step(.1F);
    EXPECT_LT(Tilt(chest).x,-.5F);
    CheckUnchangedChannels();
    Set("weight",0);
    Step(.1F);
    EXPECT_TRUE(SamePose());
    CheckUnchangedChannels();
    EXPECT_NEAR(graph.nodeStates[1].timeSeconds,.3,1.e-5);
}


TEST_F(LeanGraphTest, TurnAccelerationAndBrakeGainsCanBeTunedIndependently) {
    Set("response", 0.F);
    Set("recovery", 0.F);
    graph.parameters[0].vector = {2.F, 0.F, 2.F};
    Step(.1F);
    const auto original = Tilt(chest);
    EXPECT_GT(original.x, .05F);
    EXPECT_GT(original.z, .05F);
    Set("turn_gain", 0.F);
    Step(.1F);
    EXPECT_NEAR(Tilt(chest).x, 0.F, 1.e-5F);
    EXPECT_NEAR(Tilt(chest).z, std::sin(.6F * std::atan2(1.85F, 9.81F)), 1.e-5F);
    Set("accel_gain", 0.F);
    Step(.1F);
    EXPECT_TRUE(SamePose());
    graph.parameters[0].vector = {0.F, 0.F, -2.F};
    Step(.1F);
    EXPECT_LT(Tilt(chest).z, -.05F);
    Set("brake_gain", 0.F);
    Step(.1F);
    EXPECT_TRUE(SamePose());
    CheckUnchangedChannels();
}

TEST_F(LeanGraphTest, ManualPreviewRebuildsTheAuthoredRestPoseWithoutAnInputClip) {
    graph.nodes[2].inputs = {0};
    graph.parameters.clear();
    Set("manual_preview",1);
    Set("preview_x",9);
    ASSERT_TRUE(Scene::StepSkeletalAnimationGraphPreview(control, {}, 0.F, unwarped));
    for (int i = 0; i < 20; ++i) {
        ASSERT_TRUE(Scene::StepSkeletalAnimationGraphPreview(graph, {}, 0.F, skeleton));
        EXPECT_NEAR(Tilt(chest).x, std::sin(Math::DegToRad(14.F)), 1.e-5F);
    }
    Set("preview_x",-9);
    ASSERT_TRUE(Scene::StepSkeletalAnimationGraphPreview(graph, {}, 0.F, skeleton));
    EXPECT_NEAR(Tilt(chest).x, -std::sin(Math::DegToRad(14.F)), 1.e-5F);
    Set("weight",0);
    ASSERT_TRUE(Scene::StepSkeletalAnimationGraphPreview(graph, {}, 0.F, skeleton));
    EXPECT_TRUE(SamePose());
    EXPECT_EQ(graph.rootMotionDelta,Math::Vector3{});
    EXPECT_TRUE(graph.firedEvents.empty());
}

TEST_F(LeanGraphTest, InvalidBindingsResetZeroWeightAndGapsDiscardPreviousImpulse) {
    graph.parameters.push_back({"Amount",Scene::AnimationParameterType::Float,1.F});
    graph.parameters.push_back({"Reset",Scene::AnimationParameterType::Bool,0.F});
    Set("weight_parameter",0,"Amount");
    Set("reset_parameter",0,"Reset");
    const auto warm = [&] {
        graph.parameters[0].vector = {8,0,0};
        Step(.1F);
        EXPECT_GT(Tilt(chest).x,.12F);
    };
    const auto neutral = [&] {
        graph.parameters[0].vector = {.1F,20,-.1F};
        Step(.01F);
        EXPECT_TRUE(SamePose());
    };
    for (int i = 0; i < 7; ++i) {
        warm();
        const auto good = graph.parameters;
        switch (i) {
        case 0: graph.parameters[0].vector.y = std::numeric_limits<float>::infinity(); break;
        case 1: graph.parameters[0].vector.x = std::numeric_limits<float>::quiet_NaN(); break;
        case 2: graph.parameters[0].type = Scene::AnimationParameterType::Float; break;
        case 3: graph.parameters[0].name = "Other"; break;
        case 4: graph.parameters[1].value = 0.F; break;
        case 5: graph.parameters[1].value = 2.F; break;
        case 6: graph.parameters[2].value = 1.F; break;
        }
        Step(.01F);
        EXPECT_TRUE(SamePose()) << i;
        graph.parameters = good;
        neutral();
    }
    warm();
    Step(.3F);
    EXPECT_TRUE(SamePose());
    neutral();
    warm();
    const auto held = Tilt(chest);
    graph.parameters[0].vector = {};
    Step(0.F);
    EXPECT_LT(Math::Length(Tilt(chest)-held),1.e-5F);
    auto other = graph;
    ASSERT_TRUE(Scene::StepSkeletalAnimationGraph(other,[&](Asset::AssetGuid){return &clip;},.01F,skeleton,mixer));
    EXPECT_EQ(skeleton.pose[chest].rotation, unwarped.pose[chest].rotation);
    Step(.01F);
    EXPECT_GT(Tilt(chest).x,.1F);
}

TEST_F(LeanGraphTest, RetargetedStanceAndBadHierarchyAreAllOrNothing) {
    const auto type = Scene::AnimationExternalNodes().Find(kLean);
    ASSERT_TRUE(type);
    std::vector<Scene::AnimationSetupBone> bones;
    for (std::size_t i = 0; i < skeleton.bones.size(); ++i) {
        auto& bone = skeleton.bones[i];
        bone.name = clip.bones[i].bone = "custom_" + std::to_string(i);
        bones.push_back({bone.name, bone.parentIndex, {}, {}});
    }
    unwarped = skeleton;
    const auto plan = type->QuickSetup({bones,[](std::string_view role) {
        return Retarget::FindBone(Retarget::GetHumanoidReference().skeleton,std::string(role));
    }}, Scene::AnimationSetupAction::Stance);
    ASSERT_EQ(plan.values.size(),3U);
    for (const auto& v : plan.values) Set(v.name.c_str(),0.F,v.text);
    Step(.1F);
    EXPECT_GT(Tilt(chest).x,.12F);
    CheckUnchangedChannels();
    Set("spine",0.F,bones[thigh].name);
    Step(.1F);
    EXPECT_TRUE(SamePose());
    EXPECT_NE(Scene::ExplainAnimationExternalNode(graph,3).find("Bypassed"),std::string::npos);
    const int shin = Retarget::FindBone(Retarget::GetHumanoidReference().skeleton, "AE_Shin_LE");
    ASSERT_GT(shin,thigh);
    Set("chest",0.F,bones[shin].name); // a connected leg chain is still not a torso
    Step(.1F);
    EXPECT_TRUE(SamePose());
    Set("chest",0.F,bones[chest].name);
    Set("spine",0.F,bones[spine].name);
    for (auto& sample : clip.bones[spine].samples) sample.pose.scale.y *= 1.3F;
    Step(.1F);
    EXPECT_TRUE(SamePose());
}

TEST_F(LeanGraphTest, TurnReversalBrakeAndRecoveryAgreeAtCommonSampleTimes) {
    const auto initial = graph;
    std::array<Math::Vector3,60> reference{};
    float maxDifference = 0.F;
    for (const int hz : {30,60,120}) {
        graph = initial;
        for (int frame = 0; frame < 60; ++frame) {
            const Math::Vector3 acceleration = frame < 10 ? Math::Vector3{6,0,0} :
                frame < 20 ? Math::Vector3{-6,0,0} : frame < 30 ? Math::Vector3{0,0,-8} : Math::Vector3{};
            ASSERT_TRUE(Scene::SetAnimationGraphVectorParameter(graph,"Acceleration",acceleration));
            for (int i = 0; i < hz/30; ++i) Step(1.F/hz);
            const auto up = Tilt(chest);
            if (hz == 30) reference[frame] = up;
            else {
                const float chord = Math::Length(up-reference[frame]);
                maxDifference = std::max(maxDifference, 2.F*std::asin(.5F*chord)*57.29578F);
            }
            if (frame == 9) EXPECT_GT(up.x,.2F);
            if (frame == 19) EXPECT_LT(up.x,-.2F);
            if (frame == 29) EXPECT_LT(up.z,-.12F);
            if (frame == 59) EXPECT_LT(std::abs(up.z),.001F);
        }
    }
    EXPECT_LT(maxDifference,1.F);
    RecordProperty("max_tilt_delta_degrees",std::to_string(maxDifference));
}

constexpr const char* kStrideNode = "posewarping.stride";

Math::Vector3 GlobalPosition(const Scene::Skeleton3DComponent& s, int bone) {
    auto position = s.pose[bone].position;
    for (bone = s.bones[bone].parentIndex; bone >= 0; bone = s.bones[bone].parentIndex) {
        const auto& local = s.pose[bone];
        position = local.position + Math::RotateVector(local.rotation, position * local.scale.x);
    }
    return position;
}

class StrideWarpGraphTest : public PoseWarpingGraphTest {
protected:
    static constexpr std::array<std::array<int,3>,2> legs{{{2,3,4},{5,6,7}}};
    void SetUp() override {
        PoseWarpingGraphTest::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        graph.nodes[2] = {};
        graph.nodes[2].id = 3;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(graph.nodes[2], kStrideNode));
        ASSERT_EQ(graph.nodes[2].inputs.size(), 1U);
        graph.nodes[2].inputs = {2};
        ASSERT_TRUE(Scene::ValidateAnimationExternalNode(graph.nodes[2]).empty());
    }
    void MakeWalkFixture() {
        // Both knees have an animated bend, opposite stride phases and a turned ankle.
        // Real graph + native plugin; fixture intentionally makes stride reach measurable.
        constexpr std::array<const char*,9> names{"root","pelvis","AE_Thigh_LE","AE_Shin_LE","AE_Foot_LE",
                                                  "AE_Thigh_RE","AE_Shin_RE","AE_Foot_RE","chest"};
        constexpr std::array parents{-1,0,1,2,3,1,5,6,1};
        const std::array<Math::Vector3,9> offsets{{
            {},{0,0.9F,0},{.17F,0,0},{0,-.37F,.27F},{0,-.27F,-.11F},
            {-.17F,0,0},{0,-.32F,.27F},{0,-.33F,-.45F},{0,.37F,0}
        }};
        skeleton.bones.clear();
        clip.bones.clear();
        for (std::size_t i = 0; i < names.size(); ++i) {
            auto& bone = skeleton.bones.emplace_back();
            bone.name = names[i];
            bone.parentIndex = parents[i];
            bone.localPosition = offsets[i];
            Asset::AnimationAssetSample first;
            first.pose.position = offsets[i];
            auto last = first;
            last.timeSeconds = clip.durationSeconds;
            if (i == 0) last.pose.position.z += 2.F;
            if (i == 2 || i == 5)
                ASSERT_TRUE(Math::TryMakeAxisAngle({1,0,0}, i == 2 ? -.15F : .15F, last.pose.rotation));
            if (i == 4 || i == 7) {
                ASSERT_TRUE(Math::TryMakeAxisAngle({0,1,0}, i == 4 ? .22F : -.14F, first.pose.rotation));
                last.pose.rotation = first.pose.rotation;
            }
            clip.bones.push_back({bone.name, {first,last}});
        }
        mixer.rootMotionBone = "root";
        unwarped = skeleton;
    }

    void ExpectLegScale(const float factor, const Math::Vector3 axis = {0,0,1}) {
        ASSERT_EQ(skeleton.pose.size(), unwarped.pose.size());
        for (const auto& [thigh,shin,foot] : legs) {
            const auto hip = GlobalPosition(unwarped, thigh);
            const auto old = GlobalPosition(unwarped, foot);
            const auto expected = old + axis*(Math::Dot(old-hip,axis)*(factor-1.F));
            const auto actual = GlobalPosition(skeleton, foot);
            EXPECT_LT(Math::Length(actual-expected), 1.e-4F);
            EXPECT_LT(Math::Length(GlobalPosition(skeleton, thigh)-hip), 1.e-4F);
            EXPECT_NEAR(Math::Length(GlobalPosition(skeleton, shin)-hip),
                        Math::Length(GlobalPosition(unwarped, shin)-hip), 1.e-4F);
            EXPECT_NEAR(Math::Length(GlobalPosition(skeleton, shin)-actual),
                        Math::Length(GlobalPosition(unwarped, shin)-old), 1.e-4F);
            ExpectYaw(foot, 0.F); // all three ankle axes remain at the input facing
        }
        for (std::size_t i = 0; i < skeleton.pose.size(); ++i) {
            EXPECT_EQ(skeleton.pose[i].position, unwarped.pose[i].position);
            EXPECT_EQ(skeleton.pose[i].scale, unwarped.pose[i].scale);
        }
        EXPECT_EQ(skeleton.pose[0].rotation, unwarped.pose[0].rotation);
        EXPECT_EQ(skeleton.pose[1].rotation, unwarped.pose[1].rotation);
        EXPECT_EQ(graph.rootMotionDelta, control.rootMotionDelta);
        EXPECT_EQ(graph.nodeStates[1].timeSeconds, control.nodeStates[1].timeSeconds);
        EXPECT_FALSE(graph.rootWarp.valid);
    }
};

TEST_F(StrideWarpGraphTest, SameClipCanShortenAndLengthenItsStepsWithoutChangingMotion) {
    MakeWalkFixture();
    const auto type = Scene::AnimationExternalNodes().Find(kStrideNode);
    ASSERT_NE(type, nullptr);
    EXPECT_EQ(type->Presentation().displayName, "Stride Warp");
    EXPECT_TRUE(type->IsPoseModifier());
    EXPECT_FALSE(type->IsRootWarp());
    Set("stride_scale", .65F);
    Set("blend_rate", 0.F);
    Step(.2F);
    ExpectLegScale(.65F);
    Set("stride_scale", 1.4F);
    Step(.2F);
    ExpectLegScale(1.4F);
    EXPECT_NEAR(graph.rootMotionDelta.z, .2F, 1.e-5F);
    Set("weight", .5F);
    Step(0.F);
    ExpectLegScale(1.2F);
    Set("weight", 0.F);
    Step(.1F);
    EXPECT_TRUE(SamePose());
}

TEST_F(StrideWarpGraphTest, CharacterSpeedUsesAuthoredSpeedAndReturnsToNeutralOnIdle) {
    MakeWalkFixture();
    graph.parameters = {
        {"Speed", Scene::AnimationParameterType::Float, 0.F, {}, Scene::AnimationParameterSource::CharacterSpeed}
    };
    Set("character_speed", 0.F, "Speed");
    Set("clip_speed", 2.F);
    Set("blend_rate", 1.F);
    const auto speed = [&](const float value) {
        EXPECT_EQ(Scene::WriteCharacterAnimationParameters(graph,{0,0,-value},{0,1,0},{},true),1U);
    };
    speed(1.2F);
    Step(.2F);
    ExpectLegScale(.8F);
    Step(.2F);
    ExpectLegScale(.6F);
    speed(2.6F);
    Step(.1F);
    ExpectLegScale(.7F);
    speed(0.F);
    Step(.2F);
    ExpectLegScale(.9F);
    Step(.1F);
    EXPECT_TRUE(SamePose());
    graph.parameters.clear();
    Step(.1F);
    EXPECT_TRUE(SamePose());
}

TEST_F(StrideWarpGraphTest, RotatedStrideAxisPreservesOffAxisOffsets) {
    MakeWalkFixture();
    Set("heading", 35.F);
    Set("stride_scale", 1.3F);
    Set("blend_rate", 0.F);
    Step(.1F);
    const auto radians = Math::DegToRad(35.F);
    ExpectLegScale(1.3F,{std::sin(radians),0,std::cos(radians)});
}

TEST_F(StrideWarpGraphTest, ComposesAfterOrientationWithoutChangingItsHipsOrChest) {
    MakeWalkFixture();
    Scene::AnimationGraphNode orientation;
    orientation.id = 4;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(orientation, kNode));
    orientation.inputs = {2};
    const auto fields = Scene::DescribeAnimationExternalNode(orientation);
    const auto configure = [&](const char* name, float value, const char* text) {
        const auto field = std::ranges::find(fields, name, &Scene::AnimationExternalField::name);
        ASSERT_NE(field, fields.end());
        ASSERT_TRUE(Scene::SetAnimationExternalSetting(orientation,*field,value,text));
    };
    configure("pelvis",0.F,"pelvis");
    configure("chest",0.F,"chest");
    configure("target_heading",25.F,"");
    configure("yaw_rate",0.F,"");
    graph.nodes.push_back(orientation);
    graph.nodes[2].inputs = {4};
    control.nodes.push_back(orientation);
    control.nodes[0].inputs = {4};
    Set("heading",25.F);
    Set("stride_scale",.75F);
    Set("blend_rate",0.F);
    Step(.1F);
    const auto angle = Math::DegToRad(25.F);
    ExpectLegScale(.75F,{std::sin(angle),0,std::cos(angle)});
    ExpectYaw(8,0.F);
}

TEST_F(StrideWarpGraphTest, ReachLimitDoesNotLiftFootAndAnInvalidChainDoesNotChangeTheOtherLeg) {
    MakeWalkFixture();
    // An almost straight left leg cannot match the doubled target without stretching.
    clip.bones[3].samples[0].pose.position = {0,-.4F,.2F};
    clip.bones[4].samples[0].pose.position = {0,-.399F,.198F};
    Set("stride_scale", 2.5F);
    Set("max_stride", 2.5F);
    Set("blend_rate", 0.F);
    Step(0.F);
    const auto before = GlobalPosition(unwarped,4);
    const auto after = GlobalPosition(skeleton,4);
    EXPECT_NEAR(after.y, before.y, 1.e-4F);
    EXPECT_NEAR(after.x, before.x, 1.e-4F);
    EXPECT_NEAR(after.z, before.z, .006F);
    ExpectYaw(4,0.F);
    EXPECT_NEAR(Math::Length(GlobalPosition(skeleton,3)-GlobalPosition(skeleton,2)),
                Math::Length(GlobalPosition(unwarped,3)-GlobalPosition(unwarped,2)), 1.e-4F);
    Set("foot_right", 0.F, "missing");
    Step(.1F);
    EXPECT_TRUE(SamePose());
}

TEST_F(StrideWarpGraphTest, QuickSetupBindsTheWeightedFeetOnTheShippedHumanoid) {
    const auto type = Scene::AnimationExternalNodes().Find(kStrideNode);
    ASSERT_NE(type,nullptr);
    std::vector<Scene::AnimationSetupBone> bones;
    for (const auto& bone : skeleton.bones) bones.push_back({bone.name,bone.parentIndex,{},{}});
    const Scene::AnimationSetupRig rig{bones,{}};
    const auto plan = type->QuickSetup(rig, Scene::AnimationSetupAction::Stance);
    ASSERT_EQ(plan.values.size(),6U) << plan.message;
    EXPECT_EQ(plan.values[2].text,"AE_Foot_LE");
    EXPECT_EQ(plan.values[5].text,"AE_Foot_RE");
    Set("stride_scale",.65F);
    Set("blend_rate",0.F);
    Step(.6F);
    EXPECT_FALSE(SamePose());
    EXPECT_EQ(graph.rootMotionDelta,control.rootMotionDelta);
    EXPECT_TRUE(host.Unload("ae.posewarping"));
    Step(.1F);
    EXPECT_TRUE(SamePose());
}

constexpr const char* kPlant = "posewarping.footplant";

class FootPlantGraphTest : public StrideWarpGraphTest {
protected:
    Scene::AnimationGroundFrame ground{{9,1},{12,1},{3,1,-4},{},1.F,1.26F,{-20,-20},{20,20},.01F};
    Scene::Entity owner{2,1};

    void SetUp() override {
        StrideWarpGraphTest::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        MakeWalkFixture();
        // Constant bent legs, nonzero root travel and a deliberately sliding input.
        for (auto& track : clip.bones)
            if (track.bone != "root") track.samples.back().pose = track.samples.front().pose;
        clip.events = {{.02,"FootPlant_L"},{.15,"beat"},{.36,"FootRelease_L"},
                       {.5,"FootPlant_R"},{.86,"FootRelease_R"}};
        mixer.processCallback = Scene::AnimationProcessCallback::Physics;
        Set("stride_scale",.96F);
        Set("blend_rate",0.F);
        auto stride = graph.nodes[2];
        stride.id = 4;
        Scene::AnimationGraphNode orientation;
        orientation.id = 5;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(orientation,kNode));
        orientation.inputs = {2};
        graph.nodes[2] = orientation;
        Set("pelvis",0.F,"pelvis");
        Set("chest",0.F,"chest");
        Set("target_heading",12.F);
        Set("yaw_rate",0.F);
        stride.inputs = {5};
        graph.nodes.push_back(stride);
        control = graph;
        control.nodes[0].inputs = {4};
        const auto configuredOrientation = graph.nodes[2];
        graph.nodes.push_back(configuredOrientation);
        graph.nodes[2] = {};
        graph.nodes[2].id = 3;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(graph.nodes[2], kPlant));
        graph.nodes[2].inputs = {4};
        ASSERT_TRUE(Scene::ValidateAnimationExternalNode(graph.nodes[2]).empty());
    }

    void Advance(bool supported = true, bool preserveFlatFacing = true) {
        const auto clips = [this](Asset::AssetGuid) { return &clip; };
        ASSERT_TRUE(Scene::StepGroundedAnimationGraph(graph, clips, ground.stepSeconds, skeleton, mixer, owner,
                                                      {}, supported ? &ground : nullptr));
        ASSERT_TRUE(Scene::StepSkeletalAnimationGraph(control, clips, ground.stepSeconds, unwarped, mixer, owner));
        EXPECT_EQ(graph.rootMotionDelta, control.rootMotionDelta);
        EXPECT_EQ(graph.firedEvents, control.firedEvents);
        EXPECT_EQ(graph.nodeStates[1].timeSeconds, control.nodeStates[1].timeSeconds);
        for (std::size_t i = 0; i < skeleton.pose.size(); ++i) {
            EXPECT_EQ(skeleton.pose[i].position, unwarped.pose[i].position);
            EXPECT_EQ(skeleton.pose[i].scale, unwarped.pose[i].scale);
            if (i < 2 || i == 8) EXPECT_EQ(skeleton.pose[i].rotation, unwarped.pose[i].rotation);
        }
        for (const auto& leg : legs) {
            for (int i = 0; i < 2; ++i) {
                const auto length = [&](const auto& s) {
                    return Math::Length(GlobalPosition(s,leg[i+1])-GlobalPosition(s,leg[i]));
                };
                EXPECT_NEAR(length(skeleton), length(unwarped), 1.e-5F);
            }
            if (preserveFlatFacing) ExpectYaw(leg[2],0.F);
        }
    }
    Math::Vector3 World(const Scene::Skeleton3DComponent& s, int index) const {
        return ground.position + Math::RotateVector(ground.rotation, GlobalPosition(s,index)*ground.scale);
    }
    std::string Status() const { return Scene::ExplainAnimationExternalNode(graph,3); }

    void Measure() {
        Math::Vector3 anchor{}, baseline{}, lastCorrection{};
        float drift = 0, slip = 0, releaseJump = 0;
        for (int frame = 1; frame <= 50; ++frame) {
            ground.position.x += .002F * ground.scale;
            ASSERT_NO_FATAL_FAILURE(Advance());
            const auto raw = World(unwarped,4), solved = World(skeleton,4);
            const auto correction = solved-raw;
            if (frame == 9) { anchor = solved; baseline = raw; }
            if (frame >= 9 && frame <= 35) {
                drift = std::max(drift,Math::Length(solved-anchor));
                slip = std::max(slip,Math::Length(raw-baseline));
                EXPECT_NEAR(solved.y,ground.groundY,.0001F);
            }
            if (frame >= 36) releaseJump = std::max(releaseJump,Math::Length(correction-lastCorrection));
            if (frame >= 47) EXPECT_LT(Math::Length(correction),.00001F);
            lastCorrection = correction;
        }
        EXPECT_GT(slip, .05F * ground.scale);
        EXPECT_LT(drift,.0001F);
        EXPECT_LT(releaseJump,.014F * ground.scale);
        RecordProperty("raw_um", static_cast<int>(slip * 1.e6F));
        RecordProperty("drift_um", static_cast<int>(drift * 1.e6F));
        RecordProperty("max_release_step_um", static_cast<int>(releaseJump * 1.e6F));
    }
};

TEST_F(FootPlantGraphTest, LeanBeforeLookAtKeepsBothWorldFeetAndGazeThroughPlantAndRelease) {
    // One graph, replayed with Lean at zero and full weight. The original chest
    // is the Orientation Warp counter-rotation joint on this short fixture.
    for (const auto* name : {"upper", "head"}) {
        const auto parent = static_cast<int>(skeleton.bones.size())-1;
        auto& bone = skeleton.bones.emplace_back();
        bone.name = name;
        bone.parentIndex = parent;
        bone.localPosition = {0,.22F,0};
        Asset::AnimationAssetSample sample;
        sample.pose.position = bone.localPosition;
        clip.bones.push_back({name,{sample}});
    }
    unwarped = skeleton;
    const auto plant = graph.nodes[2];
    graph.nodes[2] = {};
    graph.nodes[2].id = 6;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(graph.nodes[2],kLean));
    graph.nodes[2].inputs = {4};
    Set("hips",0,"pelvis");
    Set("spine",0,"chest");
    Set("chest",0,"upper");
    Set("weight_parameter",0,"Amount");
    graph.parameters = {{"Acceleration",Scene::AnimationParameterType::Vector3,0.F,{-8,0,0}},
                        {"Amount",Scene::AnimationParameterType::Float,1.F}};
    auto& look = graph.nodes.emplace_back();
    look.id = 7;
    look.kind = Scene::AnimationGraphNodeKind::LookAt;
    look.bones = {"head"};
    look.target = {1.3F,1.7F,2.F};
    look.pole = {0,0,1};
    look.value = 1.F;
    look.clampDegrees = 80.F;
    look.inputs = {6};
    const auto target = look.target;
    graph.nodes.push_back(plant);
    graph.nodes.back().inputs = {7};
    control = graph;
    control.parameters[1].value = 0.F;
    const auto clips = [this](Asset::AssetGuid) { return &clip; };
    float difference = 0.F, drift = 0.F, peak = 0.F;
    Math::Vector3 anchor{};
    for (int frame = 1; frame <= 96; ++frame) {
        ground.position.x += .002F;
        if (frame == 22) graph.parameters[0].vector = {8,0,0};
        if (frame == 50) graph.parameters[0].vector = {0,0,-10};
        if (frame == 70) graph.parameters[0].vector = {};
        control.parameters[0].vector = graph.parameters[0].vector;
        ASSERT_TRUE(Scene::StepGroundedAnimationGraph(graph,clips,ground.stepSeconds,skeleton,mixer,owner,{},&ground));
        ASSERT_TRUE(Scene::StepGroundedAnimationGraph(control,clips,ground.stepSeconds,unwarped,mixer,owner,{},&ground));
        for (int foot : {4,7})
            difference = std::max(difference, Math::Length(World(skeleton,foot)-World(unwarped,foot)));
        if (frame == 10 || frame == 60) anchor = World(skeleton,frame == 10 ? 4 : 7);
        if ((frame >= 10 && frame < 36) || (frame >= 60 && frame < 86))
            drift = std::max(drift, Math::Length(World(skeleton,frame < 36 ? 4 : 7)-anchor));
        const auto gaze = Math::RotateVector(GlobalRotation(skeleton,10),{0,0,1});
        EXPECT_GT(Math::Dot(gaze,Math::Normalize(target-GlobalPosition(skeleton,10))),.9999F);
        peak = std::max(peak, Math::Length(GlobalPosition(skeleton,10)-GlobalPosition(unwarped,10)));
        EXPECT_EQ(graph.rootMotionDelta, control.rootMotionDelta);
        EXPECT_EQ(graph.firedEvents, control.firedEvents);
        EXPECT_EQ(graph.nodeStates[1].timeSeconds, control.nodeStates[1].timeSeconds);
        for (int i = 0; i < 8; ++i) EXPECT_EQ(skeleton.pose[i].rotation, unwarped.pose[i].rotation);
    }
    EXPECT_GT(peak,.04F); // A passing comparison must actually exercise Lean.
    EXPECT_LT(drift,.0002F);
    EXPECT_LE(difference,.001F);
    RecordProperty("max_foot_difference_um",std::to_string(difference*1.e6F));
    RecordProperty("max_stance_drift_um",std::to_string(drift*1.e6F));
    RecordProperty("max_head_difference_mm",std::to_string(peak*1000.F));
}

TEST_F(FootPlantGraphTest, TerrainFeetPlantIndependentlyAcrossLowStep) {
    Set("terrain",1.F);
    Set("max_correction",.26F);
    ground.levelBox = false;
    clip.events = {{.02,"FootPlant_L"},{.02,"FootPlant_R"},{.36,"FootRelease_L"},{.36,"FootRelease_R"}};
    ASSERT_NO_FATAL_FAILURE(Advance(false,false)); // seed the evaluated fixture pose before reading its bones
    const float dividingLine = (World(skeleton,4).x + World(skeleton,7).x)*.5F;
    const bool leftPositive = World(skeleton,4).x > dividingLine;
    auto height = [&](float x) { return ((x>dividingLine)==leftPositive) ? 1.29F : 1.245F; };
    ground.terrainDown = [&](Math::Vector3 from,float d)->std::optional<Scene::AnimationTerrainHit> {
        const float y = height(from.x);
        if (from.y < y || from.y-d > y) return {};
        return Scene::AnimationTerrainHit{{from.x>dividingLine ? 20U : 21U,1},{from.x,y,from.z},{0,1,0}};
    };
    Math::Vector3 a{}, b{};
    for (int frame=0; frame<30; ++frame) {
        ground.position.z += .001F;
        ASSERT_NO_FATAL_FAILURE(Advance(true,false));
        if (frame == 10) { a=World(skeleton,4); b=World(skeleton,7); }
        if (frame > 10) {
            EXPECT_LT(Math::Length(World(skeleton,4)-a),.0002F);
            EXPECT_LT(Math::Length(World(skeleton,7)-b),.0002F);
            EXPECT_NEAR(a.y,height(a.x),.0002F);
            EXPECT_NEAR(b.y,height(b.x),.0002F);
            EXPECT_GT(std::abs(a.y-b.y),.04F);
        }
    }
}

TEST_F(FootPlantGraphTest, TerrainRampTiltsAndReleasesOnLostSupport) {
    Set("terrain",1.F);
    Set("max_correction",.25F);
    ground.levelBox = false;
    bool available = true;
    ground.terrainDown = [&](Math::Vector3 from,float d)->std::optional<Scene::AnimationTerrainHit> {
        const float y = ground.groundY + .20F*(from.z+4.F);
        if (!available || from.y < y || from.y-d > y) return {};
        return Scene::AnimationTerrainHit{{10,1},{from.x,y,from.z},{0,.980581F,-.196116F}};
    };
    for (int f=0; f<10; ++f) ASSERT_NO_FATAL_FAILURE(Advance(true,false));
    EXPECT_NE(Status().find("holding"),std::string::npos);
    EXPECT_GT(std::abs(skeleton.pose[4].rotation.x-unwarped.pose[4].rotation.x),.015F);
    available = false;
    ASSERT_NO_FATAL_FAILURE(Advance(true,false));
    EXPECT_FALSE(SamePose());
    for (int f=0; f<14; ++f) ASSERT_NO_FATAL_FAILURE(Advance(true,false));
    EXPECT_TRUE(SamePose());
}

TEST_F(FootPlantGraphTest, TerrainRejectsUnsupportedEdgeAndPreservesLegacyOff) {
    Set("terrain",1.F);
    Set("max_correction",.25F);
    ground.levelBox = false;
    ASSERT_NO_FATAL_FAILURE(Advance(false,false));
    const auto left = World(skeleton,4);
    ground.terrainDown = [&](Math::Vector3 from,float d)->std::optional<Scene::AnimationTerrainHit> {
        if (std::abs(from.x-left.x)>.025F || std::abs(from.z-left.z)>.025F ||
            from.y < ground.groundY || from.y-d > ground.groundY) return {};
        return Scene::AnimationTerrainHit{{10,1},{from.x,ground.groundY,from.z},{0,1,0}};
    };
    for (int f=0; f<15; ++f) ASSERT_NO_FATAL_FAILURE(Advance(true,false));
    EXPECT_TRUE(SamePose());
    Set("terrain",0.F);
    ASSERT_NO_FATAL_FAILURE(Advance(true,false));
    EXPECT_TRUE(SamePose());
    EXPECT_NE(Status().find("bypassed"),std::string::npos);
}

TEST_F(FootPlantGraphTest, WorldLockAndSmoothReleaseAfterBothWarps) {
    ASSERT_TRUE(Math::TryMakeAxisAngle({0,1,0},1.1F,ground.rotation));
    Measure();
}

TEST_F(FootPlantGraphTest, RetargetedChainsWithDifferentProportionsAndScale) {
    const auto type = Scene::AnimationExternalNodes().Find(kPlant);
    ASSERT_TRUE(type && type->WantsFootContact());
    std::vector<Scene::AnimationSetupBone> bones;
    std::vector<std::string> roles;
    for (std::size_t i = 0; i < skeleton.bones.size(); ++i) {
        auto& b = skeleton.bones[i];
        roles.push_back(b.name);
        if (i >= 2 && i <= 7) {
            b.name = clip.bones[i].bone = "custom_" + std::to_string(i);
            if (i == 3 || i == 6) b.localPosition.y -= .06F;
            if (i == 4 || i == 7) b.localPosition.y += .02F;
            for (auto& sample : clip.bones[i].samples) sample.pose.position = b.localPosition;
        }
        bones.push_back({b.name,b.parentIndex,{},{}});
    }
    unwarped = skeleton;
    const auto plan = type->QuickSetup({bones,[&](std::string_view role) -> int {
        const auto found = std::ranges::find(roles,role);
        return found == roles.end() ? -1 : static_cast<int>(found - roles.begin());
    }}, Scene::AnimationSetupAction::Stance);
    ASSERT_EQ(plan.values.size(),6U);
    for (const auto& value : plan.values) {
        Set(value.name.c_str(),0.F,value.text.c_str());
        for (auto* n : {&graph.nodes[3],&control.nodes[3]}) {
            const auto fields = Scene::DescribeAnimationExternalNode(*n);
            const auto it = std::ranges::find(fields,value.name,&Scene::AnimationExternalField::name);
            ASSERT_NE(it,fields.end());
            ASSERT_TRUE(Scene::SetAnimationExternalSetting(*n,*it,0.F,value.text));
        }
    }
    const auto guide = type->TargetGuide(graph.nodes[2]);
    ASSERT_TRUE(guide);
    EXPECT_EQ(guide->frameBone,"custom_4");
    EXPECT_EQ(guide->lines.size(),3U);
    ground.scale = 1.4F;
    ground.groundY = 1.F + .22F * ground.scale;
    Measure();
}

TEST_F(FootPlantGraphTest, AirborneMissingTimingAndPreviewBypass) {
    for (int i=0;i<14;++i) { ground.position.x += .002F; ASSERT_NO_FATAL_FAILURE(Advance()); }
    ASSERT_FALSE(SamePose());
    ASSERT_NO_FATAL_FAILURE(Advance(false));
    EXPECT_TRUE(SamePose());
    EXPECT_NE(Status().find("bypassed"),std::string::npos);
    ground.position.x += 2.F;
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_LT(Math::Length(GlobalPosition(skeleton,4)-GlobalPosition(unwarped,4)),.0001F);
    clip.events.erase(clip.events.begin());
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_TRUE(SamePose());
    EXPECT_NE(Status().find("markers"),std::string::npos);
    owner = Scene::kInvalidEntity;
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_TRUE(SamePose());
    EXPECT_NE(Status().find("Physics"),std::string::npos);
}

TEST_F(FootPlantGraphTest, OffAndInvalidLegPreserveBothLegsAndPlayback) {
    Set("weight",0.F);
    for (int i=0;i<12;++i) { ground.position.z += .004F; ASSERT_NO_FATAL_FAILURE(Advance()); EXPECT_TRUE(SamePose()); }
    Set("weight",1.F);
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_GT(graph.nodeStates[1].timeSeconds,.12);
    Set("shin_right",0.F,"missing");
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_TRUE(SamePose());
    EXPECT_NE(Status().find("Map Stance"),std::string::npos);
}

TEST_F(FootPlantGraphTest, WrappedRightContactAndIndependentSwing) {
    graph.nodes[1].loop = control.nodes[1].loop = true;
    graph.nodes[1].startSeconds = control.nodes[1].startSeconds = 1.9F;
    clip.events = {{.2,"FootRelease_R"},{.35,"FootPlant_L"},{.65,"FootRelease_L"},{1.8,"FootPlant_R"}};
    Math::Vector3 anchor{};
    for (int i=0;i<23;++i) {
        ground.position.x += .002F;
        ASSERT_NO_FATAL_FAILURE(Advance());
        if (i == 6) anchor = World(skeleton,7);
        if (i > 6) EXPECT_LT(Math::Length(World(skeleton,7)-anchor),.0001F);
        EXPECT_EQ(skeleton.pose[2].rotation,unwarped.pose[2].rotation);
    }
    EXPECT_GT(Math::Length(World(unwarped,7)-anchor),.025F);
}

TEST_F(FootPlantGraphTest, RejectsMovingSupportAndReacquiresAfterTeleport) {
    for (int i = 0; i < 10; ++i) {
        ground.position.x += .002F;
        ASSERT_NO_FATAL_FAILURE(Advance());
    }
    ASSERT_FALSE(SamePose());
    ground.position.x += 2.F;
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_LT(Math::Length(World(skeleton,4) - World(unwarped,4)), .0001F);
    for (int i = 0; i < 6; ++i) {
        ground.position.x += .002F;
        ground.minXZ.x += .001F;
        ground.maxXZ.x += .001F;
        ASSERT_NO_FATAL_FAILURE(Advance());
        EXPECT_TRUE(SamePose());
        EXPECT_NE(Status().find("bypassed"), std::string::npos);
    }
}

TEST_F(FootPlantGraphTest, BlendUsesClipTimesAndHysteresisBeforeFinalWarpChain) {
    // Same asset, opposite phases. Only the dominant clip emits events.
    for (auto* tree : {&graph, &control}) {
        auto other = tree->nodes[1];
        other.id = 6;
        other.startSeconds = 1.F;
        tree->nodes.push_back(other);
        Scene::AnimationGraphNode blend;
        blend.id = 7;
        blend.kind = Scene::AnimationGraphNodeKind::Blend2;
        blend.inputs = {2,6};
        blend.sync = false;
        tree->nodes.push_back(blend);
        const auto turn = std::ranges::find(tree->nodes, 5U, &Scene::AnimationGraphNode::id);
        ASSERT_NE(turn,tree->nodes.end());
        turn->inputs = {7};
    }
    const auto step = [&](float mix) {
        graph.nodes.back().value = control.nodes.back().value = mix;
        ground.position.x += .002F;
        ASSERT_NO_FATAL_FAILURE(Advance());
    };
    for (int i = 0; i < 6; ++i) { ASSERT_NO_FATAL_FAILURE(step(.4F)); EXPECT_TRUE(SamePose()); }
    for (int i = 0; i < 6; ++i) { ASSERT_NO_FATAL_FAILURE(step(.2F)); }
    const auto anchor = World(skeleton,4);
    ASSERT_NO_FATAL_FAILURE(step(.55F));
    EXPECT_LT(Math::Length(World(skeleton,4) - anchor), .0001F);
    EXPECT_NE(Status().find("holding"), std::string::npos);
    ASSERT_NO_FATAL_FAILURE(step(.7F));
    EXPECT_NE(Status().find("releasing"), std::string::npos);
    for (int i = 0; i < 10; ++i) { ASSERT_NO_FATAL_FAILURE(step(.8F)); }
    EXPECT_TRUE(SamePose());
}

TEST_F(FootPlantGraphTest, AuthoredLiftOffWinsOverSimultaneousReachLimit) {
    clip.events[2].timeSeconds = .155;
    for (int i = 0; i < 15; ++i) {
        ground.position.x += .002F;
        ASSERT_NO_FATAL_FAILURE(Advance());
    }
    EXPECT_NE(Status().find("holding"),std::string::npos);
    ground.position.x += .15F;
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_NE(Status().find("releasing"),std::string::npos);
}

TEST_F(FootPlantGraphTest, AClonedGraphCannotInheritAnotherScenesAnchor) {
    for (int i = 0; i < 10; ++i) {
        ground.position.x += .002F;
        ASSERT_NO_FATAL_FAILURE(Advance());
    }
    ASSERT_FALSE(SamePose());
    auto copy = graph;
    ground.position.x += .05F; // Below the teleport threshold. Entity tokens are identical.
    const auto clips = [this](Asset::AssetGuid) { return &clip; };
    auto other = skeleton;
    ASSERT_TRUE(Scene::StepGroundedAnimationGraph(copy, clips, ground.stepSeconds, other, mixer, owner, {}, &ground));
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_LT(Math::Length(World(other,4) - World(unwarped,4)),.0001F);
    EXPECT_GT(Math::Length(World(other,4) - World(skeleton,4)),.05F);
}

TEST_F(FootPlantGraphTest, BypassesWhenPlacedBeforeStride) {
    graph.nodes[0].inputs = {4};
    graph.nodes[3].inputs = {3};
    graph.nodes[2].inputs = {5};
    for (int i = 0; i < 12; ++i) {
        ground.position.x += .002F;
        ASSERT_NO_FATAL_FAILURE(Advance());
        EXPECT_TRUE(SamePose());
    }
    EXPECT_NE(Status().find("Output"),std::string::npos);
}

TEST_F(FootPlantGraphTest, FastTurnReleasesOnceAndWaitsForSwing) {
    for (int i = 0; i < 10; ++i) {
        ground.position.x += .002F;
        ASSERT_NO_FATAL_FAILURE(Advance());
    }
    ASSERT_TRUE(Math::TryMakeAxisAngle({0,1,0},1.F,ground.rotation));
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_NE(Status().find("limited"),std::string::npos);
    for (int i = 0; i < 12; ++i) {
        ground.position.x += .002F;
        ASSERT_NO_FATAL_FAILURE(Advance());
    }
    EXPECT_TRUE(SamePose());
}

TEST_F(FootPlantGraphTest, PivotKeepsReachableSupportAcrossLargeYawAndEasesThroughUnmarkedIdle) {
    Set("pivot_lock",1.F);
    for (int i=0; i<9; ++i) ASSERT_NO_FATAL_FAILURE(Advance());
    const auto left = World(skeleton,4);
    const auto base = ground.position;
    for (int i=1; i<=12; ++i) {
        ASSERT_TRUE(Math::TryMakeAxisAngle({0,1,0},.1F*static_cast<float>(i),ground.rotation));
        // Turn around the marked point rather than teleporting the controller.
        ground.position = left + Math::RotateVector(ground.rotation,base-left);
        ground.position.z += .005F * i;
        ASSERT_NO_FATAL_FAILURE(Advance());
        EXPECT_LT(Math::Length(World(skeleton,4)-left),.0002F);
        EXPECT_NE(Status().find("holding"),std::string::npos);
    }
    const auto correction = World(skeleton,4)-World(unwarped,4);
    ASSERT_GT(Math::Length(correction),.055F);
    clip.events.clear();
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_NE(Status().find("releasing"),std::string::npos);
    EXPECT_LT(Math::Length(World(skeleton,4)-left),.02F);
    for (int i=0; i<12; ++i) ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_TRUE(SamePose());
}

TEST_F(FootPlantGraphTest, ReleasingPivotCannotIncreaseTheLastAcceptedFootCorrection) {
    Set("pivot_lock",1.F);
    Set("release",.14F);
    for (int i=0;i<10;++i) {
        ground.position.x+=.002F;
        ASSERT_NO_FATAL_FAILURE(Advance());
    }
    const float accepted=Math::Length(World(skeleton,4)-World(unwarped,4));
    ASSERT_GT(accepted,.008F);
    clip.events.clear();
    for (int i=0;i<5;++i) {
        ground.position.x+=.04F; // the incoming pose moves away from the old support
        ASSERT_NO_FATAL_FAILURE(Advance());
        EXPECT_LE(Math::Length(World(skeleton,4)-World(unwarped,4)),accepted+.002F);
    }
    for (int i=0;i<12;++i) ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_TRUE(SamePose());
}

TEST_F(FootPlantGraphTest, PivotDoesNotStretchAnUnreachableLegOrReplantMidStance) {
    Set("pivot_lock",1.F);
    ground.position.z += .002F;
    for (int i=0; i<10; ++i) ASSERT_NO_FATAL_FAILURE(Advance());
    bool limited = false;
    for (int i=0;i<4;++i) {
        ground.position.x += .16F; // continuous, but eventually outside the physical envelope
        ASSERT_NO_FATAL_FAILURE(Advance()); // also checks bone lengths and root travel
        limited |= Status().find("limited") != std::string::npos;
    }
    EXPECT_TRUE(limited);
    for (int i=0; i<13; ++i) ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_TRUE(SamePose());
}

TEST_F(FootPlantGraphTest, PausedReversedAndBrokenMarkerPairsBypass) {
    graph.nodes[1].speed = control.nodes[1].speed = 0.F;
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_TRUE(SamePose());
    EXPECT_NE(Status().find("markers"),std::string::npos);
    graph.nodes[1].speed = control.nodes[1].speed = -1.F;
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_TRUE(SamePose());
    EXPECT_NE(Status().find("markers"),std::string::npos);
    graph.nodes[1].speed = control.nodes[1].speed = 1.F;
    clip.events[1].eventId = "FootPlant_L";
    ASSERT_NO_FATAL_FAILURE(Advance());
    EXPECT_TRUE(SamePose());
    EXPECT_NE(Status().find("markers"),std::string::npos);
}

TEST(FootPlantCompatibility, LegacyV3ServiceHidesPlantButKeepsExistingWarps) {
    auto legacy = *GraphServiceTable();
    legacy.header.version = AE_GRAPH_POSE_MODIFIER_VERSION;
    Plugins::PluginServiceRegistry services;
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host{registry,&services};
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH,&legacy,AE_CAPABILITY_RUNTIME_GRAPH));
    ASSERT_TRUE(host.Load(AE_POSEWARPING_LIBRARY_PATH).IsLoaded());
    for (const auto* name : {kStrideNode,kNode,kPlant,kLean}) {
        const auto type = Scene::AnimationExternalNodes().Find(name);
        ASSERT_TRUE(type);
        EXPECT_EQ(type->OfferedInPalette(), name != kPlant);
        if (name == kLean) EXPECT_FALSE(type->AcceptsRestPose());
    }
    Scene::AnimationGraphNode node;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node,kPlant));
    auto instance = Scene::AnimationExternalNodes().Find(kPlant)->Create(node);
    ASSERT_NE(instance,nullptr);
    const std::vector<Scene::AnimationParameter> params;
    Scene::AnimationExternalContext context{node,params};
    std::vector<Scene::SkeletonBone> bones(1);
    std::vector<Core::TransformPose> pose(1);
    const auto rotation = pose[0].rotation;
    instance->ModifyPose(context,bones,pose);
    EXPECT_EQ(pose[0].rotation,rotation);
    EXPECT_NE(instance->Explain().find("bypassed"),std::string::npos);
    EXPECT_TRUE(host.Unload("ae.posewarping"));
}

} // namespace
#endif
} // namespace Tests
} // namespace AE::PluginRuntime
