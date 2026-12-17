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
// Match the legacy layout exactly, including trailing padding on desktop ABIs.
struct LegacyStep final {
    uint32_t structSize;
    float deltaSeconds;
    uint64_t playingClip;
    double playingTimeSeconds;
    int32_t playing;
    uint32_t graphNodeId;
    uint32_t ownerIndex;
    uint32_t ownerGeneration;
    int32_t isLive;
};
struct LegacyPlayback final {
    uint32_t structSize;
    uint64_t clip;
    double timeSeconds;
    float speed;
    int32_t loop;
    float fadeSeconds;
};
static_assert(offsetof(AeGraphStep, playbackCapabilities) >= sizeof(LegacyStep));
static_assert(offsetof(AeGraphPlayback, flags) >= sizeof(LegacyPlayback));

TEST(PluginGraphPoseService, PlaybackRateFlagUsesSizeGateAndRejectsUnknownFlags) {
    Plugins::PluginHostContext host("test.graph_rate", {AE_CAPABILITY_RUNTIME_GRAPH}, nullptr, nullptr);
    const auto* service = GraphServiceTable();
    auto descriptor = Descriptor();
    descriptor.typeName = "test.graph_rate";
    descriptor.modifyPose = nullptr;
    std::uint32_t mode = 0;
    descriptor.user = &mode;
    descriptor.step = [](void* user, void*, const AeGraphStepContext*, const AeGraphStep* step, AeGraphPlayback* out) -> int32_t {
        EXPECT_GE(step->structSize, offsetof(AeGraphStep, playbackCapabilities) + sizeof(step->playbackCapabilities));
        EXPECT_EQ(step->playbackCapabilities, AE_GRAPH_PLAYBACK_RATE_ONLY);
        const auto mode = *static_cast<const std::uint32_t*>(user);
        out->clip = 8;
        out->speed = 0.5F;
        if (mode == 0) out->structSize = sizeof(LegacyPlayback);
        out->flags = mode == 2 ? 8U : AE_GRAPH_PLAYBACK_RATE_ONLY;
        return 1;
    };
    ASSERT_EQ(service->registerNodeType(host.Host(), &descriptor), AE_OK);
    Scene::AnimationGraphNode node;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, descriptor.typeName));
    const auto type = Scene::AnimationExternalNodes().Find(descriptor.typeName);
    auto instance = type->Create(node);
    ASSERT_NE(instance, nullptr);
    const std::vector<Scene::AnimationParameter> parameters;
    const Scene::AnimationExternalContext context{node, parameters};
    const auto old = instance->Step(context);
    ASSERT_TRUE(old);
    EXPECT_FALSE(old->rateOnly);
    mode = 1;
    const auto now = instance->Step(context);
    ASSERT_TRUE(now);
    EXPECT_TRUE(now->rateOnly);
    EXPECT_FLOAT_EQ(now->speed, 0.5F);
    mode = 2;
    EXPECT_FALSE(instance->Step(context));
    host.RunUnload();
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
