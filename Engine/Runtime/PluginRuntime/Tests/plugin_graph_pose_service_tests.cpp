// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_graph.h"
#include "animation_external_node.h"
#include "animation_clip_asset.h"
#include "animation_graph.h"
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



TEST(PluginGraphPoseService, PlaybackRateFlagUsesExtendedGraphService) {
    Plugins::PluginHostContext host("test.graph_rate", {AE_CAPABILITY_RUNTIME_GRAPH}, nullptr, nullptr);
    const auto* service = GraphServiceTable();
    ASSERT_GE(service->header.version, AE_GRAPH_PLAYBACK_RATE_VERSION);
    auto descriptor = Descriptor();
    descriptor.typeName = "test.graph_rate";
    descriptor.modifyPose = nullptr;
    std::uint32_t mode = 0;
    descriptor.user = &mode;
    descriptor.step = [](void* user, void*, const AeGraphStepContext*, const AeGraphStep*, AeGraphPlayback* out) -> int32_t {
        const auto mode = *static_cast<const std::uint32_t*>(user);
        out->clip = 8;
        out->speed = 0.5F;
        if (mode == 0) out->structSize = offsetof(AeGraphPlayback, flags);
        const std::uint32_t flags[] = {AE_GRAPH_PLAYBACK_RATE_ONLY, AE_GRAPH_PLAYBACK_RATE_ONLY, 16U,
            AE_GRAPH_PLAYBACK_POSE_SETTLE | AE_GRAPH_PLAYBACK_PLANTED_SETTLE | AE_GRAPH_PLAYBACK_KEEP_SETTLE_FACING,
            AE_GRAPH_PLAYBACK_PLANTED_SETTLE, AE_GRAPH_PLAYBACK_RATE_ONLY | AE_GRAPH_PLAYBACK_POSE_SETTLE,
            AE_GRAPH_PLAYBACK_KEEP_SETTLE_FACING};
        out->flags = flags[mode];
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
    ASSERT_GE(service->header.version, AE_GRAPH_SETTLE_FACING_VERSION);
    mode = 3;
    const auto settle = instance->Step(context);
    ASSERT_TRUE(settle);
    EXPECT_TRUE(settle->poseSettle);
    EXPECT_TRUE(settle->plantedSettle);
    EXPECT_TRUE(settle->keepSettleFacing);
    EXPECT_FALSE(settle->rateOnly);
    mode = 4;
    EXPECT_FALSE(instance->Step(context));
    mode = 5;
    EXPECT_FALSE(instance->Step(context));
    mode = 6;
    EXPECT_FALSE(instance->Step(context));
    host.RunUnload();
}

TEST(PluginGraphPoseService, OnlyLiveControllerEvaluationProvidesAStepSnapshot) {
    Plugins::PluginHostContext host("test.controller_motion",{AE_CAPABILITY_RUNTIME_GRAPH},nullptr,nullptr);
    const auto* service = GraphServiceTable();
    ASSERT_GE(service->header.version,AE_GRAPH_CONTROLLER_MOTION_VERSION);
    auto descriptor = Descriptor();
    descriptor.typeName = "test.controller_motion";
    descriptor.modifyPose = nullptr;
    struct Seen { int live = 0, without = 0; } seen;
    descriptor.user = &seen;
    descriptor.step = [](void* user,void*,const AeGraphStepContext*,const AeGraphStep* step,AeGraphPlayback* out)->int32_t {
        auto& seen = *static_cast<Seen*>(user);
        EXPECT_GE(step->structSize,offsetof(AeGraphStep,controllerMotion)+sizeof(step->controllerMotion));
        if (const auto* motion = step->controllerMotion) {
            ++seen.live;
            EXPECT_EQ(step->isLive,1);
            EXPECT_EQ(motion->sequence,18U);
            EXPECT_EQ(motion->grounded,1U);
            EXPECT_EQ(motion->braking,1U);
            EXPECT_FLOAT_EQ(motion->actual[2],-3.F);
            EXPECT_FLOAT_EQ(motion->forward[2],-1.F);
            EXPECT_FLOAT_EQ(motion->remainingStopMetres,.15F);
        } else ++seen.without;
        out->clip = 99;
        out->loop = 1;
        out->speed = 1.F;
        return 1;
    };
    ASSERT_EQ(service->registerNodeType(host.Host(),&descriptor),AE_OK);
    Scene::AnimationGraphNode node, output;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node,descriptor.typeName));
    node.id = 2;
    output.id = 1;
    output.kind = Scene::AnimationGraphNodeKind::Output;
    output.inputs = {2};
    Scene::AnimationGraphComponent graph;
    graph.nodes = {output,node};
    Scene::Skeleton3DComponent rig;
    rig.bones.resize(1);
    rig.bones[0].name = "root";
    Asset::AnimationClipAsset clip;
    clip.durationSeconds = 1.0;
    clip.bones = {{"root",{{},{.5,{}}}}};
    const auto clips = [&](Asset::AssetGuid id) -> const Asset::AnimationClipAsset* {
        return id.value == 99 ? &clip : nullptr;
    };
    Scene::CharacterAnimationMotion sample;
    sample.source = {9,2};
    sample.sequence = 18;
    sample.seconds = 1.F/60.F;
    sample.grounded = true;
    sample.braking = true;
    sample.actual = {0,0,-3.F};
    sample.forward = {0,0,-1.F};
    sample.remainingStopMetres = .15F;
    ASSERT_TRUE(Scene::StepControllerAnimationGraph(graph,clips,sample.seconds,rig,{},Scene::Entity{7,1},{},nullptr,&sample));
    ASSERT_TRUE(Scene::StepSkeletalAnimationGraphPreview(graph,clips,0.F,rig));
    EXPECT_EQ(seen.live,1);
    EXPECT_EQ(seen.without,1);
    host.RunUnload();
}

TEST(PluginGraphPoseService, TrajectoryTraceIsScopedAndRejectsInvalidSamples) {
    Plugins::PluginHostContext host("test.trajectory_trace", {AE_CAPABILITY_RUNTIME_GRAPH}, nullptr, nullptr);
    const auto* service = GraphServiceTable();
    ASSERT_GE(service->header.version, AE_GRAPH_TRAJECTORY_TRACE_VERSION);
    auto descriptor = Descriptor();
    descriptor.typeName = "test.trajectory_trace";
    descriptor.modifyPose = nullptr;
    unsigned mode = 0U;
    descriptor.user = &mode;
    descriptor.step = [](void* user, void*, const AeGraphStepContext*, const AeGraphStep* step,
                         AeGraphPlayback* out) -> int32_t {
        EXPECT_GE(step->structSize, offsetof(AeGraphStep, publishTrajectory) + sizeof(step->publishTrajectory));
        EXPECT_EQ(step->reservedExperimentalTrajectory[0], nullptr);
        EXPECT_EQ(step->reservedExperimentalTrajectory[1], nullptr);
        const auto mode = *static_cast<unsigned*>(user);
        if (mode == 0U) {
            EXPECT_EQ(step->publishTrajectory, nullptr);
            EXPECT_EQ(step->trajectoryContext, nullptr);
        } else {
            EXPECT_NE(step->publishTrajectory, nullptr);
            if (step->publishTrajectory) {
                AeGraphTrajectoryTrace trace{};
                for (std::size_t i = 0; i < 5U; ++i) {
                    trace.query[i][0] = static_cast<float>(i + 1U) * .1F;
                    trace.stageRows[i] = static_cast<std::int32_t>(i);
                }
                trace.pastCount = mode == 2U ? 4U : 1U;
                trace.past[0][0] = 2.F;
                if (mode == 3U) trace.query[2][0] = trace.query[1][0];
                step->publishTrajectory(step->trajectoryContext, &trace);
            }
        }
        out->clip = 8U;
        out->speed = 1.F;
        return 1;
    };
    ASSERT_EQ(service->registerNodeType(host.Host(), &descriptor), AE_OK);
    Scene::AnimationGraphNode node;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, descriptor.typeName));
    const auto type = Scene::AnimationExternalNodes().Find(descriptor.typeName);
    auto instance = type->Create(node);
    ASSERT_NE(instance, nullptr);
    const std::vector<Scene::AnimationParameter> parameters;
    Scene::AnimationExternalContext context{node, parameters};
    EXPECT_TRUE(instance->Step(context));
    unsigned published = 0U;
    context.publishTrajectory = [&](const auto& query, const auto& past, std::uint32_t count, const auto& rows) {
        ++published;
        EXPECT_FLOAT_EQ(query[4][0], .5F);
        EXPECT_FLOAT_EQ(past[0].x, 2.F);
        EXPECT_EQ(count, 1U);
        EXPECT_EQ(rows[4], 4);
    };
    for (mode = 1U; mode <= 3U; ++mode) EXPECT_TRUE(instance->Step(context));
    EXPECT_EQ(published, 1U);
    host.RunUnload();
}

TEST(PluginGraphPoseService, JointGuidesRespectDescriptorSizeAndRejectInvalidEdges) {
    Plugins::PluginHostContext host("test.joint_guides", {AE_CAPABILITY_RUNTIME_GRAPH}, nullptr, nullptr);
    const auto* service = GraphServiceTable();
    ASSERT_GE(service->header.version, AE_GRAPH_JOINT_GUIDES_VERSION);
    auto descriptor = Descriptor();
    descriptor.typeName = "test.joint_guides";
    bool overflow = false;
    descriptor.user = &overflow;
    descriptor.jointGuides = [](void* user, const AeGraphNodeView*, const AeGraphPoseBone* bones,
                                uint32_t size, AeGraphJointGuides* out) {
        ASSERT_EQ(size, 3U);
        EXPECT_STREQ(bones[1].name, "elbow");
        EXPECT_EQ(bones[1].parent, 0);
        out->count = *static_cast<bool*>(user) ? AE_GRAPH_MAX_JOINT_GUIDES + 1 : 5;
        out->edges[0] = {0, 1, AE_GRAPH_GUIDE_DIM};
        out->edges[1] = {1, 0, AE_GRAPH_GUIDE_DIM};
        out->edges[2] = {1, 1, AE_GRAPH_GUIDE_DIM};
        out->edges[3] = {1, 7, AE_GRAPH_GUIDE_DIM};
        out->edges[4] = {1, 2, AE_GRAPH_OVERLAY_GOOD};
    };
    ASSERT_EQ(service->registerNodeType(host.Host(), &descriptor), AE_OK);
    auto legacy = descriptor;
    legacy.typeName = "test.before_joint_guides";
    legacy.structSize = offsetof(AeGraphNodeType, jointGuides);
    ASSERT_EQ(service->registerNodeType(host.Host(), &legacy), AE_OK);
    Scene::AnimationGraphNode node;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, descriptor.typeName));
    const auto type = Scene::AnimationExternalNodes().Find(descriptor.typeName);
    ASSERT_NE(type, nullptr);
    std::vector<Scene::SkeletonBone> bones(3);
    bones[1].name = "elbow";
    bones[1].parentIndex = 0;
    const auto result = type->JointGuides(node, bones);
    ASSERT_EQ(result.size(), 2U);
    EXPECT_EQ(result[0].from, 0U);
    EXPECT_EQ(result[1].to, 2U);
    overflow = true;
    EXPECT_TRUE(type->JointGuides(node, bones).empty());
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node, legacy.typeName));
    const auto oldType = Scene::AnimationExternalNodes().Find(legacy.typeName);
    ASSERT_NE(oldType, nullptr);
    EXPECT_TRUE(oldType->JointGuides(node, bones).empty());
    host.RunUnload();
    EXPECT_TRUE(type->JointGuides(node, bones).empty());
}
TEST(PluginGraphPoseService, TerrainProbeIsOptInAndBounded) {
    for (bool optIn : {false,true}) {
        Plugins::PluginHostContext host("test.terrain", {AE_CAPABILITY_RUNTIME_GRAPH}, nullptr, nullptr);
        auto descriptor = Descriptor();
        descriptor.typeName = "test.terrain";
        descriptor.flags = AE_GRAPH_NODE_FOOT_CONTACT | (optIn ? AE_GRAPH_NODE_TERRAIN_CONTACT : 0U);
        unsigned called = 0;
        descriptor.user = &called;
        descriptor.modifyPose = [](void* user,void*,const AeGraphStepContext*,float,AeGraphPose* pose)->AeResult {
            if (!pose->footContact) return AE_OK;
            const auto& f = *pose->footContact;
            if (!f.terrainDown) return AE_OK;
            EXPECT_EQ(f.version,AE_GRAPH_TERRAIN_CONTACT_VERSION);
            const float tooFar[]{20.F,2.F,3.F}, nearby[]{1.F,2.F,3.F};
            AeGraphTerrainHit hit{};
            EXPECT_EQ(f.terrainDown(f.terrainContext,tooFar,.5F,&hit),0);
            EXPECT_EQ(f.terrainDown(f.terrainContext,nearby,2.F,&hit),0);
            for (int i=0;i<24;++i)
                if (f.terrainDown(f.terrainContext,nearby,.5F,&hit))
                    ++*static_cast<unsigned*>(user);
            EXPECT_FLOAT_EQ(hit.position[1],1.75F);
            return AE_OK;
        };
        ASSERT_EQ(GraphServiceTable()->registerNodeType(host.Host(),&descriptor),AE_OK);
        Scene::AnimationGraphNode node;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(node,descriptor.typeName));
        const auto type = Scene::AnimationExternalNodes().Find(descriptor.typeName);
        ASSERT_TRUE(type);
        auto instance = type->Create(node);
        ASSERT_TRUE(instance);
        const std::vector<Scene::AnimationParameter> parameters;
        Scene::AnimationExternalContext context{node,parameters};
        Scene::AnimationGroundFrame ground{{7,1},{8,2},{1,2,3},{},1.F,0.F,{},{},.02F,false};
        unsigned probes = 0;
        ground.terrainDown = [&](Math::Vector3 from,float)->std::optional<Scene::AnimationTerrainHit> {
            ++probes;
            return Scene::AnimationTerrainHit{{8,2},{from.x,from.y-.25F,from.z},{0,1,0}};
        };
        context.ground = &ground;
        context.contacts = {.3F,.8F};
        std::vector<Scene::SkeletonBone> bones(1);
        std::vector<Core::TransformPose> pose(1);
        instance->ModifyPose(context,bones,pose);
        EXPECT_EQ(probes,0U);
        context.liveOwner = {5,3};
        instance->ModifyPose(context,bones,pose);
        EXPECT_EQ(probes,optIn ? 16U : 0U);
        EXPECT_EQ(called,probes);
        host.RunUnload();
    }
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
TEST(PluginGraphPoseService, HiddenDescriptionsDoNotDisplaceEditableFields) {
    using Kind = Scene::AnimationExternalField::Kind;
    const auto limit = Scene::kMaximumAnimationExternalParameters;
    std::string description;
    for (std::size_t i = 0; i <= limit; ++i) {
        description += "hidden\thidden." + std::to_string(i) + "\t\t\t\t\t\t\t\n";
    }
    // A visible setting must survive even if the hidden budget is full.
    description += "text\ttraversal.request\tTraversal ask\t\t\t\t\t\t\n";
    for (std::size_t i = 1; i <= limit; ++i) {
        description += "text\tvisible." + std::to_string(i) + "\t\t\t\t\t\t\t\n";
    }
    const auto fields = Scene::ParseAnimationExternalFields(description);
    ASSERT_EQ(fields.size(), 2U * limit);
    EXPECT_EQ(fields[limit - 1U].kind, Kind::Hidden);
    EXPECT_EQ(fields[limit].kind, Kind::Text);
    EXPECT_EQ(fields[limit].name, "traversal.request");
    EXPECT_EQ(fields.back().name, "visible." + std::to_string(limit - 1U));

    Scene::AnimationGraphNode node;
    node.kind = Scene::AnimationGraphNodeKind::External;
    for (std::size_t i = 1; i < limit; ++i) {
        ASSERT_TRUE(Scene::SetAnimationExternalSetting(node, fields[limit + i], 0, ""));
    }
    EXPECT_TRUE(Scene::SetAnimationExternalSetting(node, fields[limit], 0, "jump"));
    EXPECT_EQ(Scene::AnimationExternalText(node, fields[limit]), "jump");
    auto extra = fields[limit];
    extra.name = "extra";
    EXPECT_FALSE(Scene::SetAnimationExternalSetting(node, extra, 0, ""));
    EXPECT_EQ(node.externalParameters.size(), limit);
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

TEST(PluginGraphPoseService, LabeledChoicesKeepStableStoredValues) {
    const auto fields = Scene::ParseAnimationExternalFields(
        "labeled-choice\tdatabase\tDatabase\t\t\t\t\t\t\tlegacy-id\tWalk\tother-id\tRun\n"
        "choice\tmode\tMode\t\t\t\t\t\t\tAutomatic\n");
    ASSERT_EQ(fields.size(), 2U);
    EXPECT_EQ(fields[0].ChoiceLabel("legacy-id"), "Walk");
    EXPECT_EQ(fields[0].ChoiceLabel("other-id"), "Run");
    EXPECT_EQ(fields[0].ChoiceLabel("missing"), "missing");
    EXPECT_EQ(fields[1].ChoiceLabel("Automatic"), "Automatic");
    Scene::AnimationGraphNode node;
    node.kind = Scene::AnimationGraphNodeKind::External;
    ASSERT_TRUE(Scene::SetAnimationExternalSetting(node, fields[0], 0, "legacy-id"));
    EXPECT_EQ(Scene::AnimationExternalText(node, fields[0]), "legacy-id");
}
} // namespace
} // namespace AE::PluginRuntime::Tests
