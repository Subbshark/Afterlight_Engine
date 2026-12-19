// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_graph.h"
#include "animation_clip_asset.h"
#include "animation_external_node.h"
#include "animation_graph.h"
#include "native_plugin_host.h"
#include "quaternion.h"
#include "retarget_humanoid.h"
#include "plugin_service_registry.h"
#include "skeleton_3d.h"
#include "time_pose_contract.h"
#include <gtest/gtest.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>

namespace AE::PluginRuntime {
const AeGraphService *GraphServiceTable() noexcept;
}
namespace AE::PluginRuntime::Tests {
#ifdef AE_MOTIONRIG_LIBRARY_PATH
TEST(MotionRigPlugin, LoadsRealLibraryRegistersNodesSolvesAndUnloads) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    const auto loaded = host.Load(AE_MOTIONRIG_LIBRARY_PATH);
    ASSERT_TRUE(loaded.IsLoaded()) << loaded.message;
    for (const char *name : {"motionrig.hand_anchor", "motionrig.two_bone_arm_ik"}) {
        Scene::AnimationGraphNode node;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, name));
        EXPECT_EQ(node.inputs.size(), 1U);
        EXPECT_TRUE(Scene::ValidateAnimationExternalNode(node).empty());
        const auto type = Scene::AnimationExternalNodes().Find(name);
        ASSERT_NE(type, nullptr);
        EXPECT_EQ(type->Fields(node).front().kind, Scene::AnimationExternalField::Kind::Bone);
        auto instance = type->Create(node);
        ASSERT_NE(instance, nullptr);
        std::vector<Scene::SkeletonBone> bones(4);
        bones[0].name = "upperarm_l";
        bones[1].name = "lowerarm_l";
        bones[2].name = "hand_l";
        bones[3].name = "head";
        bones[1].parentIndex = 0;
        bones[2].parentIndex = 1;
        std::vector<Core::TransformPose> pose(4);
        pose[1].position.x = 1;
        pose[2].position.x = 1;
        const std::vector<Scene::AnimationParameter> parameters;
        Scene::AnimationExternalContext context{node, parameters};
        instance->ModifyPose(context, bones, pose);
        EXPECT_EQ(instance->Explain(), "Arm solved.");
        EXPECT_NE(pose[0].rotation.w, 1.0F);
        EXPECT_EQ(pose[1].position.x, 1.0F);
        EXPECT_NE(instance->Clone(), nullptr);
    }
    EXPECT_TRUE(host.Unload("ae.motionrig"));
    EXPECT_EQ(Scene::AnimationExternalNodes().Find("motionrig.hand_anchor"), nullptr);
    EXPECT_EQ(Scene::AnimationExternalNodes().Find("motionrig.two_bone_arm_ik"), nullptr);
}

TEST(MotionRigPlugin, BothArmNodesUseRestPoseInRuntimeAndHeldEditorWithoutAClip) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
    for (const char* name : {"motionrig.hand_anchor", "motionrig.two_bone_arm_ik"}) {
        SCOPED_TRACE(name);
        Scene::Skeleton3DComponent rig;
        rig.bones.resize(4);
        rig.bones[0].name = "upperarm_l";
        rig.bones[1].name = "lowerarm_l";
        rig.bones[2].name = "hand_l";
        rig.bones[3].name = "head";
        for (int i = 1; i < 3; ++i) {
            rig.bones[i].parentIndex = i - 1;
            rig.bones[i].localPosition.x = 0.5F;
        }
        Scene::AnimationGraphNode arm;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(arm, name));
        arm.id = 2;
        ASSERT_EQ(arm.inputs, std::vector<std::uint32_t>{0});
        Scene::AnimationGraphNode output;
        output.id = 1;
        output.kind = Scene::AnimationGraphNodeKind::Output;
        output.inputs = {2};
        Scene::AnimationGraphComponent graph;
        graph.nodes = {output, arm};
        const auto step = [&] {
            return Scene::StepGroundedAnimationGraph(graph, {}, 1.0F / 60.0F, rig, {}, Scene::Entity{7U, 1U},
                                                      {}, nullptr);
        };
        ASSERT_TRUE(step());
        ASSERT_EQ(rig.pose.size(), rig.bones.size());
        const auto hand = [&] {
            const auto& p = rig.pose;
            return p[0].position + Math::RotateVector(p[0].rotation, p[1].position) +
                Math::RotateVector(Math::Multiply(p[0].rotation, p[1].rotation), p[2].position);
        };
        EXPECT_NEAR(hand().x, .25F, 1e-3F);
        const auto solved = rig.pose;
        EXPECT_LT(solved[0].rotation.w, .999F);
        EXPECT_FLOAT_EQ(solved[1].position.x, .5F);
        EXPECT_FLOAT_EQ(solved[2].position.x, .5F);
        EXPECT_TRUE(graph.firedEvents.empty());
        EXPECT_EQ(graph.rootMotionDelta, Math::Vector3{});
        for (int i = 0; i < 30; ++i) ASSERT_TRUE(step());
        EXPECT_NEAR(rig.pose[0].rotation.w, solved[0].rotation.w, 1e-5F);
        auto held = graph;
        const auto fields = Scene::DescribeAnimationExternalNode(held.nodes[1]);
        const auto x = std::ranges::find(fields, std::string{"target_x"}, &Scene::AnimationExternalField::name);
        ASSERT_NE(x, fields.end());
        ASSERT_TRUE(Scene::SetAnimationExternalSetting(held.nodes[1], *x, -.25F, {}));
        ASSERT_TRUE(Scene::StepSkeletalAnimationGraphPreview(held, {}, 0.F, rig));
        EXPECT_NEAR(hand().x, -.25F, 1e-3F);
        ASSERT_TRUE(step());
        EXPECT_NEAR(hand().x, .25F, 1e-3F);
    }
}

TEST(MotionRigPlugin, PlantedTurnUsesTheDirectLookAtTargetWithoutHelperBones) {
    Plugins::PluginServiceRegistry services;
    ASSERT_GE(GraphServiceTable()->header.version, AE_GRAPH_LOOK_TARGET_VERSION);
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
    Scene::Skeleton3DComponent rig;
    rig.bones.resize(9);
    const char* names[]{"root","hips","upperleg_l","lowerleg_l","foot_l",
                        "upperleg_r","lowerleg_r","foot_r","head"};
    const int parents[]{-1,0,1,2,3,1,5,6,1};
    const Math::Vector3 positions[]{{0,0,0},{0,.9F,0},{.19F,0,0},{0,-.42F,.15F},{0,-.39F,-.1F},
                                    {-.19F,0,0},{0,-.42F,.15F},{0,-.39F,-.1F},{0,.75F,0}};
    for (int i = 0; i < 9; ++i) {
        rig.bones[i].name = names[i];
        rig.bones[i].parentIndex = parents[i];
        rig.bones[i].localPosition = positions[i];
    }
    Scene::AnimationGraphNode output, turn, look;
    output.id = 1;
    output.kind = Scene::AnimationGraphNodeKind::Output;
    output.inputs = {2};
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(turn, "motionrig.planted_turn"));
    turn.id = 2;
    turn.inputs = {3};
    for (const auto& field : Scene::DescribeAnimationExternalNode(turn)) {
        EXPECT_NE(field.name, "target_bone");
        EXPECT_NE(field.name, "stabilize");
    }
    look.id = 3;
    look.kind = Scene::AnimationGraphNodeKind::LookAt;
    look.inputs = {0};
    look.bones = {"head"};
    look.value = 1.F;
    look.pole = {0,0,1};
    look.clampDegrees = 75.F;
    look.target = {2.F,1.65F,0.F};
    Scene::AnimationGraphComponent graph;
    graph.nodes = {output,turn,look};
    const auto step = [&](float dt = 1.F/60.F) {
        return Scene::StepGroundedAnimationGraph(graph, {}, dt, rig, {}, Scene::Entity{7U,1U}, {}, nullptr);
    };
    auto lookOnly = graph;
    lookOnly.nodes[0].inputs = {3};
    lookOnly.nodes[1].inputs = {0};
    auto world = [&](const auto& self, int i) -> Core::TransformPose {
        const auto& p = rig.pose[i];
        if (parents[i] < 0) return {p.position,p.rotation,p.scale};
        const auto parent = self(self, parents[i]);
        return {parent.position + Math::RotateVector(parent.rotation, p.position),
                Math::Multiply(parent.rotation, p.rotation), p.scale};
    };
    const auto forward = [&] (int bone) {
        return Math::RotateVector(world(world,bone).rotation, {0,0,1});
    };
    ASSERT_TRUE(Scene::StepSkeletalAnimationGraphPreview(lookOnly, {}, 0.F, rig));
    const auto desiredLook = forward(8);
    ASSERT_TRUE(Scene::StepSkeletalAnimationGraphPreview(graph, {}, 0.F, rig));
    EXPECT_GT(forward(1).x, .30F); // paused gizmo edits show the turn
    ASSERT_TRUE(step());
    EXPECT_GT(forward(1).x, .01F);
    EXPECT_LT(forward(1).x, .04F); // preview did not advance live speed limits
    for (int i=0; i < 30; ++i) ASSERT_TRUE(step());
    EXPECT_GT(forward(1).x, .30F);
    EXPECT_NEAR(Math::Length(forward(8)-desiredLook), 0.F, 1e-4F);
    for (const int foot : {4,7}) {
        const auto point = world(world,foot).position;
        EXPECT_NEAR(Math::Length(point-(positions[1]+positions[foot-2]+positions[foot-1]+positions[foot])),0.F,1e-4F);
        EXPECT_NEAR(Math::Length(forward(foot)-Math::Vector3{0,0,1}),0.F,1e-4F);
    }
    EXPECT_EQ(graph.rootMotionDelta, Math::Vector3{});
    graph.nodes[2].targetSource = Scene::AnimationGraphTargetSource::Parameter;
    graph.nodes[2].parameter = "LookDirectionPoint";
    ASSERT_TRUE(step()); // missing param does not reuse the previous fixed point
    EXPECT_NEAR(forward(1).x,0.F,1e-5F);
    EXPECT_NE(Scene::ExplainAnimationExternalNode(graph,2).find("active target"),std::string::npos);
    Scene::AnimationParameter parameter;
    parameter.name = graph.nodes[2].parameter;
    parameter.type = Scene::AnimationParameterType::Vector3;
    parameter.vector = {-2.F,1.65F,0.F};
    graph.parameters.push_back(parameter);
    for (int i=0; i < 30; ++i) ASSERT_TRUE(step());
    EXPECT_LT(forward(1).x,-.30F);
    graph.nodes[2].value = 0.F;
    ASSERT_TRUE(step());
    EXPECT_NEAR(forward(1).x,0.F,1e-5F);
    graph.nodes[2].value = 1.F;
    graph.nodes[1].inputs = {0};
    ASSERT_TRUE(step()); // unconnected Look At must not affect the pose
    EXPECT_NEAR(forward(1).x,0.F,1e-5F);

    // Existing explicit target is retained when there is no Look At pose wire.
    rig.bones.resize(10);
    rig.bones[9].name = "OldCustomTarget";
    rig.bones[9].parentIndex = 0;
    rig.bones[9].localPosition = {2.F,1.65F,0.F};
    Scene::AnimationExternalField legacy;
    legacy.name = "target_bone";
    legacy.kind = Scene::AnimationExternalField::Kind::Bone;
    ASSERT_TRUE(Scene::SetAnimationExternalSetting(graph.nodes[1], legacy, 0.F, "OldCustomTarget"));
    for (int i=0; i < 30; ++i) ASSERT_TRUE(step());
    EXPECT_GT(forward(1).x,.30F);
    graph.nodes[1].inputs = {3};
    graph.nodes[2].targetSource = Scene::AnimationGraphTargetSource::Bone;
    graph.nodes[2].targetBone = "OldCustomTarget";
    for (int i=0; i < 30; ++i) ASSERT_TRUE(step());
    EXPECT_GT(forward(1).x,.25F);
    graph.nodes[2].targetBone = "foot_l"; // descendant of the pelvis; not independent
    ASSERT_TRUE(step());
    EXPECT_NEAR(forward(1).x,0.F,1e-5F);
    graph.nodes[2].targetBone = "Missing";
    ASSERT_TRUE(step()); // must not fall back to the existing legacy target
    EXPECT_NEAR(forward(1).x,0.F,1e-5F);
}

TEST(MotionRigPlugin, JointHelpersMatchTheConfiguredArmAndMappedFingerChain) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
    std::array<Scene::SkeletonBone, 6> bones;
    constexpr std::array names{"upperarm_l", "lowerarm_l", "hand_l", "LeftIndex1", "LeftIndex2", "LeftIndex3"};
    for (int i = 0; i < 6; ++i) {
        bones[i].name = names[i];
        bones[i].parentIndex = i - 1;
    }
    for (const char* key : {"motionrig.hand_anchor", "motionrig.two_bone_arm_ik",
                            "motionrig.adaptive_grip", "motionrig.prop_grip"}) {
        SCOPED_TRACE(key);
        Scene::AnimationGraphNode node;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, key));
        const auto type = Scene::AnimationExternalNodes().Find(key);
        ASSERT_NE(type, nullptr);
        const auto guides = type->JointGuides(node, bones);
        const bool arm = key == std::string_view{"motionrig.hand_anchor"} ||
                         key == std::string_view{"motionrig.two_bone_arm_ik"};
        ASSERT_EQ(guides.size(), arm ? 2U : 3U);
        EXPECT_EQ(guides.front().from, arm ? 0U : 2U);
        EXPECT_EQ(guides.back().to, arm ? 2U : 5U);
    }
}
TEST(MotionRigPlugin, AllRegisteredNodesHaveReadableDisplayNames) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
    constexpr std::array types{"motionrig.hand_anchor", "motionrig.two_bone_arm_ik", "motionrig.planted_turn",
                               "motionrig.eye_focus", "motionrig.adaptive_grip", "motionrig.prop_grip"};
    constexpr std::array names{"Hand Anchor", "Two-Bone Arm IK", "Planted Turn", "Eye Focus", "Adaptive Grip", "Prop Grip"};
    for (std::size_t i = 0; i < types.size(); ++i) {
        const auto type = Scene::AnimationExternalNodes().Find(types[i]);
        ASSERT_NE(type, nullptr);
        EXPECT_TRUE(type->AcceptsRestPose());
        EXPECT_EQ(Scene::AnimationExternalDisplayName(types[i]), names[i]);
    }
}

TEST(MotionRigPlugin, HandAnchorElbowPoleUsesItsOwnEditableKeysAndJointHelpers) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
    Scene::AnimationGraphNode anchor;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(anchor, "motionrig.hand_anchor"));
    const auto type = Scene::AnimationExternalNodes().Find(anchor.externalType);
    ASSERT_NE(type, nullptr);
    const auto setting = [&](std::string_view id, float value, std::string_view text = {}) {
        const auto fields = type->Fields(anchor);
        const auto field = std::ranges::find(fields, id, &Scene::AnimationExternalField::name);
        return field != fields.end() && Scene::SetAnimationExternalSetting(anchor, *field, value, std::string{text});
    };
    ASSERT_TRUE(setting("pole_point", 1.0F));
    ASSERT_TRUE(setting("edit_pole", 1.0F));
    ASSERT_TRUE(setting("pole_frame", 0.0F, "torso"));
    ASSERT_TRUE(setting("target_parameter", 0.0F, "animated_wrist"));
    ASSERT_TRUE(setting("pole_point_x", 0.65F));
    const auto guide = type->TargetGuide(anchor);
    ASSERT_TRUE(guide);
    EXPECT_EQ(guide->frameBone, "torso");
    EXPECT_EQ(guide->offsetKeys[0], "pole_point_x");
    EXPECT_FLOAT_EQ(guide->offset.x, 0.65F);
    EXPECT_EQ(guide->measureBones[0], "upperarm_l");
    EXPECT_EQ(guide->measureBones[1], "lowerarm_l");
    EXPECT_EQ(guide->measureBones[2], "hand_l");
    ASSERT_EQ(guide->lines.size(), 3U);
    EXPECT_EQ(guide->lines[2].to, AE_GRAPH_GUIDE_TARGET);
    EXPECT_FALSE(guide->rotation); // The elbow pole moves independently of the wrist.
    ASSERT_TRUE(setting("edit_pole", 0.0F));
    const auto wrist = type->TargetGuide(anchor);
    ASSERT_TRUE(wrist);
    EXPECT_FALSE(wrist->canTranslate); // Wrist position still follows its parameter.
    EXPECT_TRUE(wrist->rotation);
    ASSERT_TRUE(setting("orient_hand", 0.0F));
    EXPECT_FALSE(type->TargetGuide(anchor));
}

TEST(MotionRigPlugin, AdaptiveGripUsesTheRestSkeletonAndOnlyNeedsTheHandBone) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
    Scene::AnimationGraphNode node;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, "motionrig.adaptive_grip"));
    node.externalParameters = {{"hand", Scene::AnimationExternalValueKind::Text, 0, "LeftHand"},
                               {"target_x", Scene::AnimationExternalValueKind::Float, 0.27F, {}},
                               {"target_y", Scene::AnimationExternalValueKind::Float, 0.06F, {}},
                               {"sphere_radius", Scene::AnimationExternalValueKind::Float, 0.04F, {}}};
    const auto type = Scene::AnimationExternalNodes().Find("motionrig.adaptive_grip");
    ASSERT_NE(type, nullptr);
    int boneFields = 0;
    for (const auto &field : type->Fields(node))
        boneFields += field.kind == Scene::AnimationExternalField::Kind::Bone;
    EXPECT_EQ(boneFields, 1);
    const auto instance = type->Create(node);
    ASSERT_NE(instance, nullptr);
    std::array<Scene::SkeletonBone, 4> bones;
    bones[0].name = "LeftHand";
    bones[1].name = "LeftIndex1";
    bones[2].name = "LeftIndex2";
    bones[3].name = "LeftIndex3";
    std::array<Core::TransformPose, 4> pose{};
    for (int i = 1; i < 4; ++i) {
        bones[i].parentIndex = i - 1;
        bones[i].localPosition.x = 0.04F;
        pose[i].position.x = 0.04F;
        pose[i].rotation.z = std::sin(0.5F);
        pose[i].rotation.w = std::cos(0.5F);
    }
    const std::vector<Scene::AnimationParameter> parameters;
    Scene::AnimationExternalContext context{node, parameters};
    instance->ModifyPose(context, bones, pose);
    EXPECT_LT(pose[1].rotation.z, 0.4F);
    EXPECT_EQ(pose[0].rotation.w, 1.0F);
    EXPECT_FLOAT_EQ(pose[1].position.x, 0.04F);
    EXPECT_NE(instance->Explain().find("Index (mapped)"), std::string::npos);
    EXPECT_NE(instance->Clone(), nullptr);
}

TEST(MotionRigPlugin, CliplessPropGripDoesNotBendFingersTowardABackOfHandTarget) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
    Scene::AnimationGraphNode grip, output;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(grip, "motionrig.prop_grip"));
    grip.id = 2;
    grip.externalSceneTarget = {8, 1};
    grip.externalParameters = {{"hand", Scene::AnimationExternalValueKind::Text, 0, "LeftHand"}};
    output.kind = Scene::AnimationGraphNodeKind::Output;
    output.id = 1;
    output.inputs = {2};
    Scene::AnimationGraphComponent graph;
    graph.nodes = {output, grip};
    Scene::Skeleton3DComponent skeleton;
    const char *names[]{"LeftHand", "LeftIndex1", "LeftIndex2", "LeftIndex3"};
    for (int i = 0; i < 4; ++i) {
        Scene::SkeletonBone bone;
        bone.name = names[i];
        bone.parentIndex = i - 1;
        bone.localPosition.x = i ? .036F : 0;
        skeleton.bones.push_back(bone);
    }
    float propY = .060F;
    bool present = true;
    const Scene::AnimationSceneGripTargetResolver scene = [&](Scene::Entity entity, bool preferMesh) {
        EXPECT_EQ(entity, grip.externalSceneTarget);
        EXPECT_FALSE(preferMesh);
        return present ? std::optional{Scene::AnimationSceneGripTarget{{.10F, propY, 0}, .028F}}
                       : std::nullopt;
    };
    const auto step = [&] {
        return Scene::StepSkeletalAnimationGraph(graph, {}, 1.F / 60, skeleton, {}, Scene::Entity{7, 1}, scene);
    };
    ASSERT_TRUE(step());
    EXPECT_GT(skeleton.pose[1].rotation.z, .01F);
    for (int i = 0; i < 60; ++i) {
        propY = std::lerp(.06F, -.030F, static_cast<float>(i) / 59);
        ASSERT_TRUE(step());
        for (unsigned j = 1; j < 4; ++j)
            EXPECT_GE(skeleton.pose[j].rotation.z, -1e-6F);
    }
    EXPECT_LT(skeleton.pose[1].rotation.z, .01F);
    present = false;
    ASSERT_TRUE(step());
    EXPECT_FLOAT_EQ(skeleton.pose[1].rotation.w, 1.F);
    EXPECT_FLOAT_EQ(skeleton.pose[0].rotation.w, 1.F);
    EXPECT_TRUE(graph.firedEvents.empty());
}

TEST(MotionRigPlugin, PropGripTracksAllScenePrimitivesAndReleasesWhenTheyDisappear) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
    Scene::AnimationGraphComponent graph;
    graph.nodes.resize(3);
    graph.nodes[0].id = 1;
    graph.nodes[0].kind = Scene::AnimationGraphNodeKind::Output;
    graph.nodes[0].inputs = {3};
    graph.nodes[1].id = 2;
    graph.nodes[1].kind = Scene::AnimationGraphNodeKind::Clip;
    graph.nodes[1].clip = Asset::AssetGuid{42};
    auto &propNode = graph.nodes[2];
    propNode.id = 3;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(propNode, "motionrig.prop_grip"));
    propNode.inputs = {2};
    propNode.externalSceneTarget = Scene::Entity{5, 7};
    const auto propType = Scene::AnimationExternalNodes().Find(propNode.externalType);
    ASSERT_NE(propType, nullptr);
    const auto propInstance = propType->Create(propNode);
    ASSERT_NE(propInstance, nullptr);
    EXPECT_TRUE(propInstance->WaitsForRootWarp());
    const auto armType = Scene::AnimationExternalNodes().Find("motionrig.two_bone_arm_ik");
    ASSERT_NE(armType, nullptr);
    EXPECT_EQ(armType->Presentation().displayName, "Two-Bone Arm IK");
    EXPECT_EQ(armType->Presentation().category, "MotionRig");
    using Presentation = Scene::AnimationExternalPresentation;
    EXPECT_EQ(armType->Presentation().icon, Presentation::Icon::TwoBoneIK);
    EXPECT_EQ(propType->Presentation().target, Presentation::Target::Surface);
    EXPECT_EQ(propType->Presentation().sceneTargetLabel, "Target Object");
    EXPECT_FALSE(propType->TargetGuide(propNode));
    Scene::AnimationGraphNode armNode;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(armNode,"motionrig.two_bone_arm_ik"));
    const auto armGuide = armType->TargetGuide(armNode);
    ASSERT_TRUE(armGuide);
    EXPECT_TRUE(armGuide->frameBone.empty());
    EXPECT_FALSE(armGuide->rotation);
    EXPECT_EQ(armGuide->offsetKeys[0],"target_x");
    EXPECT_EQ(armGuide->measureBones[0],"upperarm_l");
    ASSERT_EQ(armGuide->lines.size(),4U);
    EXPECT_EQ(armGuide->lines[1].label,"Head to hand");
    EXPECT_EQ(armGuide->lines[2].label,"Arm reach");
    EXPECT_EQ(armGuide->lines[3].tone,Scene::AnimationOverlayTone::Warn);
    const auto anchorType=Scene::AnimationExternalNodes().Find("motionrig.hand_anchor");
    ASSERT_NE(anchorType,nullptr);
    Scene::AnimationGraphNode anchorNode;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(anchorNode,"motionrig.hand_anchor"));
    const auto anchorTarget=anchorType->TargetGuide(anchorNode);
    ASSERT_TRUE(anchorTarget);
    EXPECT_EQ(anchorTarget->frameBone,"head");
    ASSERT_TRUE(anchorTarget->rotation);
    EXPECT_EQ(anchorTarget->rotation->frameBone, "head");
    EXPECT_EQ(anchorTarget->rotation->pivotBone, "hand_l");
    EXPECT_EQ(anchorTarget->rotation->keys[3], "rotation_w");
    const auto fields=Scene::DescribeAnimationExternalNode(anchorNode);
    const auto aim=std::ranges::find(fields,std::string{"head_aim"},&Scene::AnimationExternalField::name);
    ASSERT_NE(aim,fields.end());
    ASSERT_TRUE(Scene::SetAnimationExternalSetting(anchorNode,*aim,1.F,{}));
    const auto aiming=anchorType->TargetGuide(anchorNode);
    ASSERT_TRUE(aiming);
    EXPECT_EQ(aiming->distanceKey,"aim_distance");
    EXPECT_TRUE(aiming->rotation);
    ASSERT_EQ(aiming->lines.size(),4U);
    EXPECT_EQ(aiming->lines[1].to,3U);
    EXPECT_EQ(aiming->lines[1].measureTo,1U);


    Scene::Skeleton3DComponent rig;
    rig.bones.resize(4);
    const char *names[]{"hand_l", "LeftIndex1", "LeftIndex2", "LeftIndex3"};
    Asset::AnimationClipAsset clip;
    clip.durationSeconds = 10;
    for (int i = 0; i < 4; ++i) {
        auto &b = rig.bones[i];
        b.name = names[i];
        b.parentIndex = i - 1;
        b.localPosition.x = i ? 0.04F : 0;
        Asset::AnimationAssetSample start;
        start.pose.position = b.localPosition;
        if (i) {
            start.pose.rotation.z = std::sin(0.5F);
            start.pose.rotation.w = std::cos(0.5F);
        }
        auto end = start;
        end.timeSeconds = 10.0F;
        clip.bones.push_back({b.name, {start, end}});
    }
    std::optional<Scene::AnimationSceneGripTarget> target;
    const float closed = std::sin(0.5F);
    int reads = 0;
    bool wantMesh = false;
    const Scene::AnimationSceneGripTargetResolver scene = [&](Scene::Entity bound, bool preferMesh) {
        EXPECT_EQ(preferMesh,wantMesh);
        EXPECT_EQ(bound, propNode.externalSceneTarget);
        ++reads;
        return target;
    };
    const auto step = [&] {
        return Scene::StepSkeletalAnimationGraph(graph, [&](Asset::AssetGuid) { return &clip; },
                                                  1.0F / 60, rig, {}, Scene::kInvalidEntity, scene);
    };
    std::array<float, 4> opened{};
    for (uint32_t shape = 0; shape < opened.size(); ++shape) {
        SCOPED_TRACE(shape);
        target = Scene::AnimationSceneGripTarget{{0.7F, 0.06F, 0}, 0.04F,
                    {0, 0, 0.258819F, 0.965926F}, {0.025F, 0.065F, 0.04F}, 0.15F, shape};
        ASSERT_TRUE(step());
        EXPECT_NEAR(rig.pose[1].rotation.z, closed, 0.001F);
        target->center.x = 0.25F;
        for (int i = 0; i < 55; ++i) ASSERT_TRUE(step());
        opened[shape] = rig.pose[1].rotation.z;
        EXPECT_LT(opened[shape], closed - 0.08F);
        EXPECT_FLOAT_EQ(rig.pose[0].rotation.w, 1.0F);
        EXPECT_FLOAT_EQ(rig.pose[1].position.x, 0.04F);
        target->center.x = 0.7F;
        for (int i = 0; i < 55; ++i) ASSERT_TRUE(step());
        EXPECT_NEAR(rig.pose[1].rotation.z, closed, 0.001F);
        target->center.x = 0.25F;
        for (int i = 0; i < 28; ++i) ASSERT_TRUE(step());
        EXPECT_LT(rig.pose[1].rotation.z, closed - 0.08F);
        const double beforeRemoval = graph.nodeStates[1].timeSeconds;
        target.reset();
        ASSERT_TRUE(step());
        EXPECT_NEAR(rig.pose[1].rotation.z, closed, 0.001F);
        EXPECT_GT(graph.nodeStates[1].timeSeconds, beforeRemoval);
    }
    EXPECT_EQ(reads, 560);
    wantMesh = true;
    const auto meshSetting = std::find_if(propNode.externalParameters.begin(),propNode.externalParameters.end(),
        [](const auto& parameter) { return parameter.name == "mesh_surface"; });
    if (meshSetting != propNode.externalParameters.end())
        meshSetting->value = 1;
    else
        propNode.externalParameters.push_back({"mesh_surface",Scene::AnimationExternalValueKind::Bool,1,{}});
    target.emplace();
    Math::Vector3 center{.7F,.06F,0};
    unsigned meshCalls=0;
    target->sampleMesh = [&](Math::Vector3 a,Math::Vector3 b,Math::Vector3* nearest) {
        ++meshCalls;
        const auto delta=b-a;
        const float len2 = Math::LengthSquared(delta);
        const auto onSegment = len2 > 0 ?
            a + delta * std::clamp(Math::Dot(center-a,delta)/len2,0.F,1.F) : a;
        const float distance = Math::Length(onSegment-center);
        if (nearest)
            *nearest = distance > 0 ? center + (onSegment-center)*(.04F/distance) : center;
        return distance-.04F;
    };
    ASSERT_TRUE(step());
    EXPECT_NEAR(rig.pose[1].rotation.z,closed,.001F);
    center.x=.25F;
    for (int i=0;i<55;++i) ASSERT_TRUE(step());
    EXPECT_GT(meshCalls,100U);
    EXPECT_LT(rig.pose[1].rotation.z,closed-.08F);
    EXPECT_FLOAT_EQ(rig.pose[0].rotation.w,1.F);
}

TEST(MotionRigPlugin, PropGripUsesSceneMotionToKeepThePalmOnTheSameSide) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
    Scene::AnimationGraphNode node;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, "motionrig.prop_grip"));
    const auto type = Scene::AnimationExternalNodes().Find("motionrig.prop_grip");
    ASSERT_NE(type, nullptr);
    node.externalParameters = {{"hand", Scene::AnimationExternalValueKind::Text, 0, "hand_l"},
                               {"avoid_palm", Scene::AnimationExternalValueKind::Bool, 1, {}}};
    const auto instance = type->Create(node);
    ASSERT_NE(instance, nullptr);
    std::array<Scene::SkeletonBone, 5> bones;
    std::array<Core::TransformPose, 5> incoming{};
    constexpr std::array names{"upper", "forearm", "hand_l", "LeftIndex1", "LeftIndex2"};
    for (int i = 0; i < 5; ++i) {
        bones[i].name = names[i];
        bones[i].parentIndex = i - 1;
        incoming[i].position = i == 0 ? Math::Vector3{0, 0.05F, 0}
            : i == 1 ? Math::Vector3{0.23F, -0.08F, 0}
            : i == 2 ? Math::Vector3{0.23F, 0.03F, 0} : Math::Vector3{0.04F, 0, 0};
        bones[i].localPosition = incoming[i].position;
    }
    const std::vector<Scene::AnimationParameter> parameters;
    Scene::AnimationExternalContext context{node, parameters};
    context.deltaSeconds = 1.F / 60;
    const auto step = [&](float y) {
        auto pose = incoming;
        auto &target = context.targetPrimitive.emplace();
        target.center.y = y;
        target.sourceEntity = {5, 7};
        target.meshRevision = 2;
        target.meshBasis[0] = target.meshBasis[4] = target.meshBasis[8] = 1;
        target.sampleMesh = [y](Math::Vector3 a, Math::Vector3 b, Math::Vector3 *nearest) {
            if (nearest)
                *nearest = {a.x, y, a.z};
            return (a.y - y) * (b.y - y) <= 0 ? 0.F : std::min(std::abs(a.y - y), std::abs(b.y - y));
        };
        instance->ModifyPose(context, bones, pose);
        const auto forearm = Math::Multiply(pose[0].rotation, pose[1].rotation);
        return pose[0].position + Math::RotateVector(pose[0].rotation, pose[1].position) +
            Math::RotateVector(forearm, pose[2].position);
    };
    EXPECT_NEAR(step(-0.03F).y, 0.F, 1.e-6F);
    EXPECT_NEAR(step(0.03F).y, 0.04F, 0.00012F);
    EXPECT_NE(instance->Explain().find("Palm clearance corrected"), std::string::npos);
    EXPECT_LT(step(-0.06F).y, 0.039F);
}

class MotionRigGraphTest : public ::testing::Test {
  protected:
    Plugins::PluginServiceRegistry services;
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host{registry, &services};
    Scene::AnimationGraphComponent graph;
    Scene::Skeleton3DComponent skeleton;
    Asset::AnimationClipAsset clip;
    void SetUp() override {
        ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
        ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
        graph.nodes.resize(3);
        auto &output = graph.nodes[0];
        output.id = 1;
        output.kind = Scene::AnimationGraphNodeKind::Output;
        output.inputs = {3};
        auto &source = graph.nodes[1];
        source.id = 2;
        source.kind = Scene::AnimationGraphNodeKind::Clip;
        source.clip = Asset::AssetGuid{42};
        auto &modifier = graph.nodes[2];
        modifier.id = 3;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(modifier, "motionrig.hand_anchor"));
        modifier.inputs = {2};
        skeleton.bones.resize(4);
        const char *names[]{"upperarm_l", "lowerarm_l", "hand_l", "head"};
        clip.durationSeconds = 10;
        for (int i = 0; i < 4; ++i) {
            auto &bone = skeleton.bones[i];
            bone.name = names[i];
            if (i == 1 || i == 2) {
                bone.parentIndex = i - 1;
                bone.localPosition.x = 1;
            }
            Asset::AnimationAssetSample first;
            first.pose.position = bone.localPosition;
            auto last = first;
            last.timeSeconds = 10;
            clip.bones.push_back(Asset::AnimationAssetBoneTrack{bone.name, {first, last}});
        }
        ASSERT_TRUE(Scene::IsAnimationGraphComponentValid(graph));
    }
    void TearDown() override { static_cast<void>(host.Unload("ae.motionrig")); }
    void Set(const char *name, float number, const std::string &text = {}) {
        for (const auto &field : Scene::DescribeAnimationExternalNode(graph.nodes[2]))
            if (field.name == name) {
                ASSERT_TRUE(Scene::SetAnimationExternalSetting(graph.nodes[2], field, number, text));
                return;
            }
        FAIL() << "Missing field " << name;
    }
    void Step() {
        ASSERT_TRUE(Scene::StepSkeletalAnimationGraph(
            graph, [this](Asset::AssetGuid id) { return id.value == 42 ? &clip : nullptr; }, 1.0F / 60.0F, skeleton));
    }
    void ExpectInput() {
        ASSERT_EQ(skeleton.pose.size(), 4U);
        EXPECT_NEAR(skeleton.pose[0].rotation.w, 1, 1e-6);
    }
    void ExpectSolved() {
        ASSERT_EQ(skeleton.pose.size(), 4U);
        EXPECT_LT(std::abs(skeleton.pose[0].rotation.w), 0.99F);
    }
};

TEST_F(MotionRigGraphTest, HandAnchorInfersTheChainFromOneHandAndOptsInToBoundedShoulderAssist) {
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(graph.nodes[2], "motionrig.hand_anchor"));
    graph.nodes[2].inputs = {2};
    skeleton.bones.clear();
    clip.bones.clear();
    const char *names[]{"AE_Hips_CE", "AE_Spine5_CE", "AE_Neck2_CE", "AE_Head_CE",
                       "AE_Clavicle_LE", "AE_UpperArm_LE", "AE_ForeArm_LE", "AE_Hand_LE", "AE_Foot_LE"};
    constexpr int parents[]{-1, 0, 1, 2, 1, 4, 5, 6, 0};
    const Math::Vector3 positions[]{{0,1,0}, {0,.40F,0}, {0,.15F,0}, {0,.15F,0}, {.08F,.05F,0},
                                   {.15F,0,0}, {.29F,0,0}, {.27F,0,0}, {.14F,-1,0}};
    for (int i = 0; i < 9; ++i) {
        auto &b = skeleton.bones.emplace_back();
        b.name = names[i];
        b.parentIndex = parents[i];
        b.localPosition = positions[i];
        if (i == 3) ASSERT_TRUE(Math::TryMakeAxisAngle({0,1,0}, -1.309F, b.localRotation));
        Asset::AnimationAssetSample first;
        first.pose.position = b.localPosition;
        first.pose.rotation = b.localRotation;
        auto last = first;
        last.timeSeconds = 10;
        clip.bones.push_back(Asset::AnimationAssetBoneTrack{b.name, {first, last}});
    }
    Set("shoulder_assist", 1);
    Set("head_aim", 1);
    Set("hand", 0, "AE_Hand_LE");
    ASSERT_TRUE(Scene::ValidateAnimationExternalNode(graph.nodes[2]).empty());
    Step();
    ASSERT_EQ(skeleton.pose.size(), 9U);
    EXPECT_NE(skeleton.pose[4].rotation, skeleton.bones[4].localRotation);
    EXPECT_NE(skeleton.pose[1].rotation, skeleton.bones[1].localRotation);
    EXPECT_EQ(skeleton.pose[0].rotation, skeleton.bones[0].localRotation);
    EXPECT_EQ(skeleton.pose[8].rotation, skeleton.bones[8].localRotation);
    const auto* instance = dynamic_cast<const Scene::IAnimationExternalNodeInstance*>(graph.nodeStates[2].external.Get());
    ASSERT_NE(instance, nullptr);
    EXPECT_NE(instance->Explain().find("Arm chain detected from Hand"), std::string::npos);
    EXPECT_NE(instance->Explain().find("upper chest assist active"), std::string::npos);
}

TEST_F(MotionRigGraphTest, HandAnchorShoulderAssistUsesTheShippedHumanoidAxesAndNamedRig) {
    const auto &reference = Retarget::GetHumanoidReference().skeleton;
    const auto world = Retarget::ComputeWorldTransforms(reference);
    const int head = Retarget::FindBone(reference, "AE_Head_CE");
    const int collar = Retarget::FindBone(reference, "AE_Clavicle_LE");
    const int shoulder = Retarget::FindBone(reference, "AE_UpperArm_LE");
    const int elbow = Retarget::FindBone(reference, "AE_ForeArm_LE");
    const int hand = Retarget::FindBone(reference, "AE_Hand_LE");
    ASSERT_GE(head, 0); ASSERT_GE(collar, 0); ASSERT_GE(shoulder, 0); ASSERT_GE(elbow, 0); ASSERT_GE(hand, 0);
    Math::Quaternion yaw;
    ASSERT_TRUE(Math::TryMakeAxisAngle({0,1,0}, -1.309F, yaw));
    const auto desiredGaze = Math::Multiply(yaw, world[head].rotation);
    const auto desiredLocal = Math::Multiply(Math::Conjugate(world[reference.bones[head].parent].rotation), desiredGaze);
    skeleton.bones.clear();
    clip.bones.clear();
    for (std::size_t i = 0; i < reference.bones.size(); ++i) {
        const auto &r = reference.bones[i];
        auto &b = skeleton.bones.emplace_back();
        b.name = r.name;
        b.parentIndex = r.parent;
        b.localPosition = r.position;
        b.localRotation = static_cast<int>(i) == head ? desiredLocal : r.rotation;
        b.localScale = {r.scale,r.scale,r.scale};
        Asset::AnimationAssetSample at;
        at.pose.position = b.localPosition;
        at.pose.rotation = b.localRotation;
        at.pose.scale = b.localScale;
        clip.bones.push_back({b.name, {at}});
    }
    Set("shoulder_assist", 1);
    Set("head_aim", 1);
    Set("aim_y", -1);
    Set("aim_z", 0);
    Set("hand", 0, "AE_Hand_LE");
    Step();
    const auto* instance = dynamic_cast<const Scene::IAnimationExternalNodeInstance*>(graph.nodeStates[2].external.Get());
    ASSERT_NE(instance, nullptr);
    EXPECT_NE(instance->Explain().find("assist active"), std::string::npos) << instance->Explain();
    auto posed = reference;
    ASSERT_EQ(skeleton.pose.size(), posed.bones.size());
    for (std::size_t i = 0; i < posed.bones.size(); ++i) {
        posed.bones[i].position = skeleton.pose[i].position;
        posed.bones[i].rotation = skeleton.pose[i].rotation;
    }
    const auto solved = Retarget::ComputeWorldTransforms(posed);
    const auto direction = Math::RotateVector(solved[head].rotation, {0,-1,0});
    const auto expected = Math::RotateVector(desiredGaze, {0,-1,0});
    EXPECT_NEAR(Math::Length(direction - expected), 0.0F, 2e-5F);
    const auto offset = solved[hand].position - solved[head].position;
    EXPECT_GT(Math::Dot(offset, direction), 0.0F);
    EXPECT_NEAR(Math::Length(Math::Cross(offset, direction)), 0.0F, 2e-5F);
    EXPECT_NEAR(Math::Length(solved[elbow].position - solved[shoulder].position),
                Math::Length(world[elbow].position - world[shoulder].position), 2e-5F);
    EXPECT_NEAR(Math::Length(solved[hand].position - solved[elbow].position),
                Math::Length(world[hand].position - world[elbow].position), 2e-5F);
}

TEST_F(MotionRigGraphTest, EyeFocusTracksTheClipAndPassesThroughMissingEyes) {
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(graph.nodes[2], "motionrig.eye_focus"));
    graph.nodes[2].inputs = {2};
    skeleton.bones.clear();
    skeleton.bones.resize(5);
    clip.bones.clear();
    const char *names[]{"head", "eye_l", "eye_r", "LookAt_Target", "eyelid"};
    for (int i = 0; i < 5; ++i) {
        auto &bone = skeleton.bones[i];
        bone.name = names[i];
        bone.parentIndex = i == 0 || i == 3 ? -1 : 0;
        if (i == 1) bone.localPosition.x = -0.032F;
        if (i == 2) bone.localPosition.x = 0.032F;
        if (i == 3) {
            bone.localPosition.x = 0.4F;
            bone.localPosition.z = 2.0F;
        }
        Asset::AnimationAssetSample first;
        first.pose.position = bone.localPosition;
        auto last = first;
        last.timeSeconds = 10;
        clip.bones.push_back(Asset::AnimationAssetBoneTrack{bone.name, {first, last}});
    }
    ASSERT_TRUE(Scene::ValidateAnimationExternalNode(graph.nodes[2]).empty());
    Step();
    ASSERT_EQ(skeleton.pose.size(), 5U);
    EXPECT_GT(skeleton.pose[1].rotation.y, 0.08F);
    EXPECT_GT(skeleton.pose[2].rotation.y, 0.08F);
    EXPECT_FLOAT_EQ(skeleton.pose[0].rotation.w, 1.0F);
    EXPECT_FLOAT_EQ(skeleton.pose[4].rotation.w, 1.0F);

    Set("eye_r", 0, "not_present");
    Step();
    ASSERT_EQ(skeleton.pose.size(), 5U);
    for (const auto &bone : skeleton.pose)
        EXPECT_FLOAT_EQ(bone.rotation.w, 1.0F);
    EXPECT_TRUE(host.Unload("ae.motionrig"));
    EXPECT_EQ(Scene::AnimationExternalNodes().Find("motionrig.eye_focus"), nullptr);
}

TEST_F(MotionRigGraphTest, AnimatedCharacterKeepsHandAtHeadOffsetAcrossPlayback) {
    // A parented character rig with a moving torso, head, and animated shoulder.
    const char *names[]{"root", "chest", "upperarm_l", "lowerarm_l", "hand_l", "neck", "head"};
    const int parents[]{-1, 0, 1, 2, 3, 1, 5};
    skeleton.bones.clear();
    clip.bones.clear();
    skeleton.bones.resize(7);
    clip.durationSeconds = 2.0;
    graph.nodes[1].loop = false;
    for (int i = 0; i < 7; ++i) {
        auto &bone = skeleton.bones[i];
        bone.name = names[i];
        bone.parentIndex = parents[i];
        if (i == 3 || i == 4)
            bone.localPosition.x = 1;
        if (i == 5)
            bone.localPosition.y = 0.3F;
        Asset::AnimationAssetSample first;
        first.pose.position = bone.localPosition;
        auto last = first;
        last.timeSeconds = 2.0;
        if (i == 1) { // turn and raise the torso over two seconds
            last.pose.rotation.z = 0.17364818F;
            last.pose.rotation.w = 0.98480775F;
            last.pose.position.y = 0.12F;
        }
        if (i == 2) { // an independent shoulder animation is blended by the solver
            last.pose.rotation.z = -0.25881905F;
            last.pose.rotation.w = 0.96592583F;
        }
        if (i == 6) { // head pitches up as the character moves
            last.pose.rotation.x = 0.5F;
            last.pose.rotation.w = 0.8660254F;
        }
        clip.bones.push_back(Asset::AnimationAssetBoneTrack{bone.name, {first, last}});
    }
    Set("target_x", 1.0F);
    Set("target_y", 0.35F);
    Set("target_z", 0.1F);
    Set("pole_x", 0.0F);
    Set("pole_y", 1.0F);
    Set("pole_anchor", 1.0F);
    Set("orient_hand", 1.0F);
    ASSERT_TRUE(Scene::IsAnimationGraphComponentValid(graph));
    Math::Vector3 previousElbow{};
    for (int frame = 0; frame < 120; ++frame) {
        Step();
        ASSERT_EQ(skeleton.pose.size(), 7U);
        std::array<Math::Vector3, 7> positions{};
        std::array<Math::Quaternion, 7> rotations{};
        for (int i = 0; i < 7; ++i) {
            const auto &local = skeleton.pose[i];
            const int parent = parents[i];
            if (parent < 0) {
                positions[i] = local.position;
                rotations[i] = local.rotation;
            } else {
                positions[i] = positions[parent] + Math::RotateVector(rotations[parent], local.position);
                rotations[i] = Math::Multiply(rotations[parent], local.rotation);
            }
        }
        const Math::Vector3 expected =
            positions[6] + Math::RotateVector(rotations[6], Math::Vector3{1.0F, 0.35F, 0.1F});
        EXPECT_LT(Math::Length(positions[4] - expected), 0.002F) << "frame " << frame;
        EXPECT_LT(Math::Length(positions[3] - previousElbow), frame == 0 ? 3.0F : 0.08F)
            << "elbow jump at frame " << frame;
        previousElbow = positions[3];
    }
    EXPECT_GT(graph.nodeStates[1].timeSeconds, 1.9);
}

TEST_F(MotionRigGraphTest, RotatingHandAnchorChangesWristNotPositionOrClipTime) {
    Math::Quaternion headTurn;
    ASSERT_TRUE(Math::TryMakeAxisAngle({0, 0, 1}, 0.7F, headTurn));
    for (auto& key : clip.bones[3].samples) key.pose.rotation = headTurn;

    Step();
    const auto handFrame = [this]() {
        const auto& upper = skeleton.pose[0];
        const auto& lower = skeleton.pose[1];
        const auto& hand = skeleton.pose[2];
        const auto forearm = Math::Multiply(upper.rotation, lower.rotation);
        return std::pair{upper.position + Math::RotateVector(upper.rotation, lower.position) +
                         Math::RotateVector(forearm, hand.position), Math::Multiply(forearm, hand.rotation)};
    };
    const auto before = handFrame();
    const auto previousTime = graph.nodeStates[1].timeSeconds;
    Math::Quaternion rotation;
    ASSERT_TRUE(Math::TryMakeAxisAngle({1, 0, 0}, 0.8F, rotation));
    Set("rotation_x", rotation.x);
    Set("rotation_y", rotation.y);
    Set("rotation_z", rotation.z);
    Set("rotation_w", rotation.w);
    Step();
    const auto [position, orientation] = handFrame();
    EXPECT_LT(Math::Length(position - before.first), 0.0001F);
    const auto expected = Math::Multiply(headTurn, rotation);
    EXPECT_LT(Math::Length(Math::RotateVector(orientation, {0, 1, 0}) -
                          Math::RotateVector(expected, {0, 1, 0})), 0.0001F);
    EXPECT_GT(graph.nodeStates[1].timeSeconds, previousTime);
}

TEST_F(MotionRigGraphTest, ParameterDrivenHandAnchorOffersRotationWithoutPositionEditing) {
    auto& node = graph.nodes[2];
    const auto type = Scene::AnimationExternalNodes().Find(node.externalType);
    ASSERT_NE(type, nullptr);
    Set("target_parameter", 0, "Target");
    const auto guide = type->TargetGuide(node);
    ASSERT_TRUE(guide && guide->rotation);
    EXPECT_FALSE(guide->canTranslate);
    EXPECT_EQ(guide->rotation->pivotBone, "hand_l");
    Set("orient_hand", 0);
    EXPECT_FALSE(type->TargetGuide(node));
    Set("target_parameter", 0, "");
    const auto moveOnly = type->TargetGuide(node);
    ASSERT_TRUE(moveOnly);
    EXPECT_TRUE(moveOnly->canTranslate);
    EXPECT_FALSE(moveOnly->rotation);
}

TEST_F(MotionRigGraphTest, LiveSettingsRefreshOnlyTheModifier) {
    Step();
    ExpectSolved();
    const double before = graph.nodeStates[1].timeSeconds;
    Set("weight", 0);
    Step();
    ExpectInput();
    EXPECT_GT(graph.nodeStates[1].timeSeconds, before);
    Set("weight", 1);
    Step();
    ExpectSolved();
}
TEST_F(MotionRigGraphTest, UnloadAndReloadRestoresExistingGraph) {
    Step();
    ExpectSolved();
    ASSERT_TRUE(host.Unload("ae.motionrig"));
    Step();
    ExpectInput();
    ASSERT_TRUE(host.Load(AE_MOTIONRIG_LIBRARY_PATH).IsLoaded());
    Step();
    ExpectSolved();
}
TEST_F(MotionRigGraphTest, InvalidBoneCanBeRepairedDuringPlayback) {
    Step();
    ExpectSolved();
    Set("lower", 0, "missing");
    Step();
    ExpectInput();
    Set("lower", 0, "lowerarm_l");
    Step();
    ExpectSolved();
}
TEST_F(MotionRigGraphTest, ParameterAndRagdollWeightsPassThroughInput) {
    Set("weight_parameter", 0, "ArmBlend");
    Scene::AnimationParameter blend;
    blend.name = "ArmBlend";
    blend.value = 0;
    graph.parameters.push_back(blend);
    Step();
    ExpectInput();
    ASSERT_TRUE(Scene::SetAnimationGraphParameter(graph, "ArmBlend", 1));
    Step();
    ExpectSolved();
    skeleton.ragdollWeight = 1;
    Step();
    ExpectInput();
    skeleton.ragdollWeight = 0;
    Step();
    ExpectSolved();
}

TEST_F(MotionRigGraphTest, ClonedGraphKeepsIndependentLiveSettings) {
    Step();
    ExpectSolved();
    auto copy = graph;
    Set("weight", 0);
    Step();
    ExpectInput();
    ASSERT_TRUE(
        Scene::StepSkeletalAnimationGraph(copy, [this](Asset::AssetGuid) { return &clip; }, 1.0F / 60.0F, skeleton));
    ExpectSolved();
    EXPECT_NE(graph.nodeStates[2].external.Get(), copy.nodeStates[2].external.Get());
}
TEST_F(MotionRigGraphTest, UnrelatedRegistryChangeKeepsTheLiveInstance) {
    Step();
    ExpectSolved();
    const auto *instance = graph.nodeStates[2].external.Get();
    ASSERT_TRUE(Scene::AnimationExternalNodes().Unregister("motionrig.two_bone_arm_ik"));
    Step();
    ExpectSolved();
    EXPECT_EQ(graph.nodeStates[2].external.Get(), instance);
}
TEST_F(MotionRigGraphTest, InvalidSettingsCanBeRepairedWithoutResettingTheClip) {
    Step();
    ExpectSolved();
    const double before = graph.nodeStates[1].timeSeconds;
    Set("min_bend", 170);
    Step();
    ExpectInput();
    EXPECT_GT(graph.nodeStates[1].timeSeconds, before);
    Set("min_bend", 1);
    Step();
    ExpectSolved();
}

#endif
} // namespace AE::PluginRuntime::Tests
