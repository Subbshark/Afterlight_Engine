// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_graph.h"
#include "animation_external_node.h"
#include "plugin_host_context.h"
#include "skeleton_3d.h"
#include "time_pose_contract.h"
#include <cstddef>
#include <gtest/gtest.h>
#include <limits>

namespace AE::PluginRuntime {
const AeGraphService *GraphServiceTable() noexcept;
}
namespace AE::PluginRuntime::Tests {
namespace {
uint32_t Validate(void *, const AeGraphNodeView *, char *, uint32_t) { return 0; }
void *Create(void *, const AeGraphNodeView *) { return new int(0); }
void *Clone(void *, void *) { return new int(0); }
void Destroy(void *, void *value) { delete static_cast<int *>(value); }
int32_t Step(void *, void *, const AeGraphStepContext *, const AeGraphStep *, AeGraphPlayback *) { return 0; }
AeResult Modify(void *mode, void *, const AeGraphStepContext *, float, AeGraphPose *pose) {
    pose->local[0].rotation[2] = 1;
    pose->local[0].rotation[3] = 1;
    pose->local[0].position[0] = 999; // the host must not accept translation writes
    if (mode)
        pose->local[1].rotation[0] = std::numeric_limits<float>::quiet_NaN();
    return AE_OK;
}
AeGraphNodeType Descriptor() {
    AeGraphNodeType type{};
    type.structSize = sizeof(type);
    type.typeName = "test.pose_modifier";
    type.validate = Validate;
    type.create = Create;
    type.clone = Clone;
    type.destroy = Destroy;
    type.step = Step;
    type.modifyPose = Modify;
    return type;
}
TEST(PluginGraphPoseService, CommitsRotationsAndRetainsSafeShellAfterUnload) {
    Plugins::PluginHostContext host("test.pose", {AE_CAPABILITY_RUNTIME_GRAPH}, nullptr, nullptr);
    auto descriptor = Descriptor();
    ASSERT_EQ(GraphServiceTable()->registerNodeType(host.Host(), &descriptor), AE_OK);
    Scene::AnimationGraphNode node;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, descriptor.typeName));
    ASSERT_EQ(node.inputs.size(), 1U);
    EXPECT_TRUE(Scene::ValidateAnimationExternalNode(node).empty());
    const auto type = Scene::AnimationExternalNodes().Find(descriptor.typeName);
    ASSERT_TRUE(type->IsPoseModifier());
    auto instance = type->Create(node);
    ASSERT_NE(instance, nullptr);
    const std::vector<Scene::AnimationParameter> parameters;
    Scene::AnimationExternalContext context{node, parameters};
    std::vector<Scene::SkeletonBone> bones(2);
    std::vector<Core::TransformPose> pose(2);
    instance->ModifyPose(context, bones, pose);
    EXPECT_NEAR(pose[0].rotation.z, 0.70710678F, 1e-6F);
    EXPECT_FLOAT_EQ(pose[0].position.x, 0);
    host.RunUnload();
    EXPECT_EQ(Scene::AnimationExternalNodes().Find(descriptor.typeName), nullptr);
    pose[0].rotation = {};
    instance->ModifyPose(context, bones, pose);
    EXPECT_FLOAT_EQ(pose[0].rotation.z, 0);
    EXPECT_EQ(instance->Clone(), nullptr);
}
TEST(PluginGraphPoseService, ContactSnapshotRequiresBothOptInAndALiveOwner) {
    ASSERT_GE(GraphServiceTable()->header.version, AE_GRAPH_FOOT_CONTACT_VERSION);
    for (const bool optIn : {false, true}) {
        Plugins::PluginHostContext host("test.contact", {AE_CAPABILITY_RUNTIME_GRAPH}, nullptr, nullptr);
        auto descriptor = Descriptor();
        descriptor.flags = optIn ? AE_GRAPH_NODE_FOOT_CONTACT : 0U;
        AeGraphFootContact seen{};
        descriptor.user = &seen;
        descriptor.modifyPose = [](void* user, void*, const AeGraphStepContext*, float, AeGraphPose* pose) -> AeResult {
            if (pose->structSize >= offsetof(AeGraphPose, footContact) + sizeof(pose->footContact) && pose->footContact)
                *static_cast<AeGraphFootContact*>(user) = *pose->footContact;
            return AE_OK;
        };
        ASSERT_EQ(GraphServiceTable()->registerNodeType(host.Host(), &descriptor), AE_OK);
        Scene::AnimationGraphNode node;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, descriptor.typeName));
        const auto type = Scene::AnimationExternalNodes().Find(descriptor.typeName);
        ASSERT_TRUE(type);
        EXPECT_EQ(type->WantsFootContact(), optIn);
        auto instance = type->Create(node);
        ASSERT_TRUE(instance);
        const std::vector<Scene::AnimationParameter> parameters;
        Scene::AnimationExternalContext context{node, parameters};
        const Scene::AnimationGroundFrame ground{{7,1}, {8,2}, {1,2,3}, {}, 2.F, 4.F, {-10,-10}, {10,10}, .02F};
        context.ground = &ground;
        context.contacts = {.3F,.8F};
        std::vector<Scene::SkeletonBone> bones(1);
        std::vector<Core::TransformPose> pose(1);
        instance->ModifyPose(context, bones, pose);
        EXPECT_EQ(seen.structSize, 0U);
        context.liveOwner = {5,3};
        instance->ModifyPose(context, bones, pose);
        EXPECT_EQ(seen.structSize, optIn ? sizeof(seen) : 0U);
        if (optIn) {
            EXPECT_EQ(seen.version, AE_GRAPH_FOOT_CONTACT_VERSION);
            EXPECT_NE(seen.owner, seen.support);
            EXPECT_EQ(seen.position[2], 3.F);
            EXPECT_EQ(seen.contact[0], .3F);
            EXPECT_EQ(seen.contact[1], .8F);
            EXPECT_EQ(seen.stepSeconds, .02F);
        }
        host.RunUnload();
    }
}

TEST(PluginGraphPoseService, InvalidLaterBoneRejectsEntireOutput) {
    Plugins::PluginHostContext host("test.pose", {AE_CAPABILITY_RUNTIME_GRAPH}, nullptr, nullptr);
    auto descriptor = Descriptor();
    int mode = 1;
    descriptor.user = &mode;
    ASSERT_EQ(GraphServiceTable()->registerNodeType(host.Host(), &descriptor), AE_OK);
    Scene::AnimationGraphNode node;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, descriptor.typeName));
    auto instance = Scene::AnimationExternalNodes().Find(descriptor.typeName)->Create(node);
    const std::vector<Scene::AnimationParameter> parameters;
    Scene::AnimationExternalContext context{node, parameters};
    std::vector<Scene::SkeletonBone> bones(2);
    std::vector<Core::TransformPose> pose(2);
    instance->ModifyPose(context, bones, pose);
    EXPECT_FLOAT_EQ(pose[0].rotation.z, 0);
    EXPECT_FLOAT_EQ(pose[1].rotation.x, 0);
    host.RunUnload();
}
TEST(PluginGraphPoseService, AcceptsLegacyDescriptorWithoutReadingNewFields) {
    // The original ABI ended before describe. Its allocation really is shorter than today's descriptor.
    struct Legacy {
        uint32_t structSize;
        const char *typeName;
        void *user;
        decltype(AeGraphNodeType::validate) validate;
        decltype(AeGraphNodeType::create) create;
        decltype(AeGraphNodeType::clone) clone;
        decltype(AeGraphNodeType::destroy) destroy;
        decltype(AeGraphNodeType::step) step;
        decltype(AeGraphNodeType::explain) explain;
    } old{sizeof(Legacy), "test.legacy", nullptr, Validate, Create, Clone, Destroy, Step, nullptr};
    static_assert(sizeof(Legacy) == offsetof(AeGraphNodeType, describe));
    Plugins::PluginHostContext host("test.legacy", {AE_CAPABILITY_RUNTIME_GRAPH}, nullptr, nullptr);
    ASSERT_EQ(GraphServiceTable()->registerNodeType(host.Host(), reinterpret_cast<const AeGraphNodeType *>(&old)),
              AE_OK);
    const auto type = Scene::AnimationExternalNodes().Find(old.typeName);
    ASSERT_NE(type, nullptr);
    EXPECT_FALSE(type->IsPoseModifier());
    Scene::AnimationGraphNode node;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, old.typeName));
    EXPECT_TRUE(node.inputs.empty());
    EXPECT_TRUE(type->Fields(node).empty());
    host.RunUnload();
}
TEST(PluginGraphPoseService, FlagsOnlyDescriptorNeverReadsTheAdjacentModifier) {
    Plugins::PluginHostContext host("test.flags", {AE_CAPABILITY_RUNTIME_GRAPH}, nullptr, nullptr);
    auto descriptor = Descriptor();
    descriptor.typeName = "test.flags_only";
    descriptor.structSize = offsetof(AeGraphNodeType, modifyPose);
    descriptor.flags = AE_GRAPH_NODE_HIDE_FROM_PALETTE;
    ASSERT_EQ(GraphServiceTable()->registerNodeType(host.Host(), &descriptor), AE_OK);
    const auto type = Scene::AnimationExternalNodes().Find(descriptor.typeName);
    ASSERT_NE(type, nullptr);
    EXPECT_FALSE(type->OfferedInPalette());
    EXPECT_FALSE(type->IsPoseModifier());
    descriptor.typeName = "test.obsolete_experimental";
    descriptor.flags = 0x100U; // reserved bits in the prefix, not a callable function
    EXPECT_EQ(GraphServiceTable()->registerNodeType(host.Host(), &descriptor), AE_ERR_INVALID_ARGUMENT);
    host.RunUnload();
}
TEST(PluginGraphPoseService, BoneFieldsRetainTextStorage) {
    const auto fields = Scene::ParseAnimationExternalFields("bone\tupper\tUpper arm\tSelect a bone\t\t\t\t\tarm\n");
    ASSERT_EQ(fields.size(), 1U);
    EXPECT_EQ(fields[0].kind, Scene::AnimationExternalField::Kind::Bone);
    Scene::AnimationGraphNode node;
    node.kind = Scene::AnimationGraphNodeKind::External;
    ASSERT_TRUE(Scene::SetAnimationExternalSetting(node, fields[0], 0, "shoulder"));
    EXPECT_EQ(Scene::AnimationExternalText(node, fields[0]), "shoulder");
}
} // namespace
} // namespace AE::PluginRuntime::Tests
