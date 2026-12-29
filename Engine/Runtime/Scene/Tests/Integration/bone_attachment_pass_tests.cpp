// Copyright (c) 2026 Westward Studio. All Rights Reserved.


#include "bone_attachment_pass.h"

#include <cmath>
#include <vector>

#include <gtest/gtest.h>

#include "event_system.h"
#include "memory_manager.h"
#include "hierarchy_component.h"
#include "process_component.h"
#include "transform_component.h"
#include "world_transform_component.h"
#include "entity_manager.h"
#include "bone_attachment_3d.h"
#include "animation_graph_component.h"
#include "animation_driver_component.h"
#include "animation_clip_asset.h"
#include "animation_sequencer.h"
#include "scene_world_frame.h"
#include "skeleton_3d.h"
#include "scene_graph.h"

namespace AE::Scene::Tests {
namespace {

constexpr float kEpsilon = 1e-4F;

class BoneAttachmentPassTest : public ::testing::Test {
protected:
    Memory::MemoryManager memoryManager;
    Events::EventSystem eventSystem;
    EntityManager entityManager{memoryManager.GetDefaultAllocator(), eventSystem};
    SceneGraph sceneGraph;

    /// A root at the skeleton's origin and a hand half a metre along its X.
    [[nodiscard]] Entity MakeSkeleton(const Entity parent) {
        const Entity skeleton = entityManager.CreateEntity();
        Skeleton3DComponent component;
        component.skeletonAssetPath = "assets/character.aeskel";
        component.bones = {SkeletonBone{"root", -1, {}, {}, {1.0F, 1.0F, 1.0F}},
                           SkeletonBone{"hand", 0, {0.5F, 0.0F, 0.0F}, {}, {1.0F, 1.0F, 1.0F}}};
        entityManager.AddComponent<Skeleton3DComponent>(skeleton, component);
        sceneGraph.AttachTransform(entityManager, skeleton, TransformComponent{});
        if (parent != kInvalidEntity) {
            sceneGraph.SetParent(entityManager, skeleton, parent);
        }
        return skeleton;
    }

    [[nodiscard]] Entity MakePropPlayer(Entity source, Asset::AssetGuid guid) {
        const Entity driver=entityManager.CreateEntity();
        AnimationSequencerComponent player; player.clip=guid;
        entityManager.AddComponent<AnimationSequencerComponent>(driver,player);
        AnimationDriverComponent mixer; mixer.target=source;
        entityManager.AddComponent<AnimationDriverComponent>(driver,mixer);
        return driver;
    }
    void StepProp(Entity player, Entity source, const Asset::AnimationClipAsset& clip, float dt) {
        auto& state=entityManager.GetComponent<AnimationSequencerComponent>(player);
        if (!state.hasStartPose) PlayAnimationSequencer(state,TransformComponent{},clip.durationSeconds);
        ASSERT_TRUE(StepSkeletalAnimationSequencer(state,clip,dt,entityManager.GetComponent<Skeleton3DComponent>(source)));
    }

    [[nodiscard]] Entity MakeAttachment(const Entity parent, const Entity skeleton,
                                              BoneAttachment3DComponent component) {
        const Entity entity = entityManager.CreateEntity();
        component.skeleton = skeleton;
        entityManager.AddComponent<BoneAttachment3DComponent>(entity, component);
        sceneGraph.AttachTransform(entityManager, entity, TransformComponent{});
        if (parent != kInvalidEntity) {
            sceneGraph.SetParent(entityManager, entity, parent);
        }
        return entity;
    }
};

TEST_F(BoneAttachmentPassTest, LocalSocketBindingConsumesRealPropSequencerWithoutOwnClock) {
    Entity scope = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, scope, TransformComponent{});
    Entity holder = MakeSkeleton(scope), source = MakeSkeleton(scope), unrelated = MakeSkeleton(kInvalidEntity);
    auto& sourceSkeleton = entityManager.GetComponent<Skeleton3DComponent>(source);
    sourceSkeleton.bones.push_back(SkeletonBone{"grip", 0, {0.2F,0.F,0.F}, {}, {1.F,1.F,1.F}});
    auto& holderSkeleton = entityManager.GetComponent<Skeleton3DComponent>(holder);
    holderSkeleton.bones.push_back(SkeletonBone{"leg", 0, {0.F,-1.F,0.F}, {}, {1.F,1.F,1.F}});
    Entity owner = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, owner, TransformComponent{});
    sceneGraph.SetParent(entityManager, owner, scope);
    LocalSocketBinding3DComponent binding;
    binding.holder = holder; binding.source = source;
    binding.holderBone = "hand"; binding.sourceBone = "grip";
    entityManager.AddComponent<LocalSocketBinding3DComponent>(owner,binding);
    Asset::AnimationClipAsset clip;
    clip.durationSeconds = 1.0;
    clip.bones = {{"hand", {{0.0,{{0.5F,0.F,0.F},{},{1.F,1.F,1.F}}}, {1.0,{{1.5F,0.F,0.F},{},{1.F,1.F,1.F}}}}},
                  {"grip", {{0.0,{{0.2F,0.F,0.F},{},{1.F,1.F,1.F}}}, {1.0,{{0.4F,0.F,0.F},{},{1.F,1.F,1.F}}}}}};
    const auto sequencer=MakePropPlayer(source,{42U});
    const AnimationClipResolver resolver = [&](Asset::AssetGuid guid) { return guid.value == 42U ? &clip : nullptr; };
    SocketBindingPassState poses;
    LocalSocketTransformState transforms;
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,true,poses,transforms);
    const auto& live = entityManager.GetComponent<LocalSocketBinding3DComponent>(owner);
    EXPECT_TRUE(live.bound);
    EXPECT_EQ(live.matchedTracks,1U);
    ASSERT_EQ(holderSkeleton.pose.size(),3U);
    EXPECT_NEAR(holderSkeleton.pose[1].position.x,0.55F,kEpsilon);
    EXPECT_NEAR(sourceSkeleton.pose[1].position.x,0.55F,kEpsilon);
    EXPECT_FLOAT_EQ(holderSkeleton.pose[2].position.y,-1.F);
    EXPECT_TRUE(entityManager.GetComponent<Skeleton3DComponent>(unrelated).pose.empty());
    ObjectWorldFrame hand{}, grip{};
    EXPECT_TRUE(TryResolveSkeletonBoneWorldFrame(holderSkeleton,1,ComposeSceneObjectWorldFrame(entityManager,holder),hand));
    EXPECT_TRUE(TryResolveSkeletonBoneWorldFrame(sourceSkeleton,2,ComposeSceneObjectWorldFrame(entityManager,source),grip));
    EXPECT_NEAR(hand.position.x,grip.position.x,kEpsilon);
    RestoreSocketBindings(entityManager,poses);
    RestoreLocalSocketTransforms(entityManager,transforms);
    EXPECT_TRUE(holderSkeleton.pose.empty());
    EXPECT_NEAR(sourceSkeleton.pose[1].position.x,0.55F,kEpsilon);
    EXPECT_EQ(entityManager.GetComponent<TransformComponent>(source).localPosition, Math::Vector3{});
    const double frozen = entityManager.GetComponent<AnimationSequencerComponent>(sequencer).currentTimeSeconds;
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,false,poses,transforms);
    EXPECT_TRUE(live.bound);
    EXPECT_DOUBLE_EQ(entityManager.GetComponent<AnimationSequencerComponent>(sequencer).currentTimeSeconds,frozen);
    EXPECT_NEAR(holderSkeleton.pose[1].position.x,0.55F,kEpsilon);
    RestoreSocketBindings(entityManager,poses);
    RestoreLocalSocketTransforms(entityManager,transforms);
    entityManager.GetComponent<LocalSocketBinding3DComponent>(owner).holder = unrelated;
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,true,poses,transforms);
    EXPECT_FALSE(entityManager.GetComponent<LocalSocketBinding3DComponent>(owner).bound);
    EXPECT_TRUE(entityManager.GetComponent<Skeleton3DComponent>(unrelated).pose.empty());
}

TEST_F(BoneAttachmentPassTest, IndependentPoseFinalizationRunsAfterTransferBeforeAlignment) {
    const auto scope=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,scope,TransformComponent{});
    const auto holder=MakeSkeleton(scope), source=MakeSkeleton(scope);
    const auto owner=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,owner,TransformComponent{});
    sceneGraph.SetParent(entityManager,owner,scope);
    entityManager.GetComponent<Skeleton3DComponent>(holder).bones.push_back({"finger",1,{.1F,0.F,0.F}});
    LocalSocketBinding3DComponent binding;
    binding.holder=holder; binding.source=source; binding.holderBone="hand"; binding.sourceBone="root";
    entityManager.AddComponent<LocalSocketBinding3DComponent>(owner,binding);
    Asset::AnimationClipAsset clip;clip.durationSeconds=1.;
    clip.bones={{"hand",{{0.,{{.9F,0.F,0.F},{},{1.F,1.F,1.F}}}}},
                {"finger",{{0.,{{.2F,0.F,0.F},{},{1.F,1.F,1.F}}}}}};
    AnimationGraphComponent graph;
    AnimationGraphNode adaptive;adaptive.id=3;adaptive.kind=AnimationGraphNodeKind::AdaptiveBodyStabilizer;
    adaptive.inputs={2,0};adaptive.value=1.F;graph.nodes[0].inputs={3};graph.nodes.push_back(adaptive);
    graph.adaptivePoseSource=holder;graph.adaptivePoseNode=3;
    graph.adaptivePoseSkeletonAsset=entityManager.GetComponent<Skeleton3DComponent>(holder).skeletonAssetPath;
    graph.adaptivePoseChannels={{1U,"hand",0,{.65F,0.F,0.F},{}}};
    entityManager.AddComponent<AnimationGraphComponent>(holder,graph);
    auto& skeleton=entityManager.GetComponent<Skeleton3DComponent>(holder);
    SocketBindingPassState poses;LocalSocketTransformState transforms;
    const auto sequencer=MakePropPlayer(source,{42U});
    const auto resolver=[&](Asset::AssetGuid id){return id.value==42U?&clip:nullptr;};
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,true,poses,transforms,
        [&](const std::vector<Entity>& ids) {
            EXPECT_EQ(ids,std::vector<Entity>{holder});
            EXPECT_NEAR(skeleton.pose[1].position.x,.9F,kEpsilon);
            EXPECT_EQ(FinalizeAdaptiveAnimationPoses(entityManager,ids),1U);
        });
    ASSERT_TRUE(entityManager.GetComponent<LocalSocketBinding3DComponent>(owner).bound);
    EXPECT_NEAR(skeleton.pose[1].position.x,.65F,kEpsilon);
    EXPECT_NEAR(skeleton.pose[2].position.x,.2F,kEpsilon);
    ObjectWorldFrame socket{},other{};
    ASSERT_TRUE(TryResolveSkeletonBoneWorldFrame(skeleton,1,ComposeSceneObjectWorldFrame(entityManager,holder),socket));
    ASSERT_TRUE(TryResolveSkeletonBoneWorldFrame(entityManager.GetComponent<Skeleton3DComponent>(source),0,
        ComposeSceneObjectWorldFrame(entityManager,source),other));
    EXPECT_NEAR(socket.position.x,other.position.x,kEpsilon);
    entityManager.GetComponent<AnimationGraphComponent>(holder).nodes.back().stabilizerEnabled=false;
    EXPECT_EQ(FinalizeAdaptiveAnimationPoses(entityManager,{holder}),0U);
}

TEST_F(BoneAttachmentPassTest, LocalSocketBindingRestFramePreservesSourceSocketAnimation) {
    const auto scope = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, scope, TransformComponent{});
    const auto holder = MakeSkeleton(scope);
    const auto source = MakeSkeleton(scope);
    const auto owner = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, owner, TransformComponent{});
    sceneGraph.SetParent(entityManager, owner, scope);

    LocalSocketBinding3DComponent binding;
    binding.holder = holder; binding.source = source;
    binding.holderBone = "hand"; binding.sourceBone = "root";
    binding.useSourceRestFrame = true;
    entityManager.AddComponent<LocalSocketBinding3DComponent>(owner, binding);
    Asset::AnimationClipAsset clip;
    clip.durationSeconds = 1.0;
    clip.bones = {{"root", {{0.0,{{0.0F,0.F,0.F},{},{1.F,1.F,1.F}}},
                              {1.0,{{1.0F,0.F,0.F},{},{1.F,1.F,1.F}}}}}};
    const auto sequencer=MakePropPlayer(source,{42U});
    const AnimationClipResolver resolver = [&](Asset::AssetGuid guid) { return guid.value==42U ? &clip : nullptr; };
    SocketBindingPassState poses;
    LocalSocketTransformState transforms;
    auto& live = entityManager.GetComponent<LocalSocketBinding3DComponent>(owner);
    auto& rig = entityManager.GetComponent<Skeleton3DComponent>(source);
    const auto authored = rig.bones;
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager, sceneGraph, resolver,true, poses, transforms);
    ASSERT_TRUE(live.bound);
    ASSERT_EQ(rig.pose.size(), authored.size());
    EXPECT_NEAR(rig.pose[0].position.x, 0.05F, kEpsilon);
    ObjectWorldFrame rest{}, animated{};
    const auto frame = ComposeSceneObjectWorldFrame(entityManager, source);
    ASSERT_TRUE(TryResolveSkeletonBoneRestWorldFrame(rig, 0, frame, rest));
    ASSERT_TRUE(TryResolveSkeletonBoneWorldFrame(rig, 0, frame, animated));
    EXPECT_NEAR(rest.position.x, 0.5F, kEpsilon);
    EXPECT_NEAR(animated.position.x, 0.55F, kEpsilon);
    EXPECT_EQ(rig.bones, authored);

    RestoreSocketBindings(entityManager, poses);
    RestoreLocalSocketTransforms(entityManager, transforms);
    live.useSourceRestFrame = false;
    SyncLocalSocketBindings(entityManager, sceneGraph, resolver,true, poses, transforms);
    ASSERT_TRUE(live.bound);
    ASSERT_TRUE(TryResolveSkeletonBoneWorldFrame(rig, 0,
        ComposeSceneObjectWorldFrame(entityManager, source), animated));
    EXPECT_NEAR(animated.position.x, 0.5F, kEpsilon);
}

TEST_F(BoneAttachmentPassTest, LocalSocketTransferMaskProtectsIndependentBranches) {
    const auto scope = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, scope, TransformComponent{});
    const auto holder=MakeSkeleton(scope), source=MakeSkeleton(scope);
    const auto owner=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, owner, TransformComponent{});
    sceneGraph.SetParent(entityManager, owner, scope);
    auto& target=entityManager.GetComponent<Skeleton3DComponent>(holder);
    target.bones.push_back({"finger",1,{0.1F,0.F,0.F},{},{1.F,1.F,1.F}});
    target.bones.push_back({"leg",0,{0.F,-1.F,0.F},{},{1.F,1.F,1.F}});
    LocalSocketBinding3DComponent component;
    component.holder=holder; component.source=source;
    component.holderBone="hand"; component.sourceBone="hand";
    component.holderMaskRoot="hand";
    entityManager.AddComponent<LocalSocketBinding3DComponent>(owner,component);
    Asset::AnimationClipAsset clip;
    clip.durationSeconds=1.0;
    clip.bones={{"hand",{{0.0,{{1.F,0.F,0.F},{},{1.F,1.F,1.F}}}}},
                {"finger",{{0.0,{{0.2F,0.F,0.F},{},{1.F,1.F,1.F}}}}},
                {"leg",{{0.0,{{0.F,-9.F,0.F},{},{1.F,1.F,1.F}}}}}};
    const auto sequencer=MakePropPlayer(source,{42U});
    const AnimationClipResolver resolver=[&](Asset::AssetGuid guid) { return guid.value==42U?&clip:nullptr; };
    SocketBindingPassState poses; LocalSocketTransformState transforms;
    auto& binding=entityManager.GetComponent<LocalSocketBinding3DComponent>(owner);
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,true,poses,transforms);
    ASSERT_TRUE(binding.bound);
    EXPECT_EQ(binding.matchedTracks,2U);
    ASSERT_EQ(target.pose.size(),4U);
    EXPECT_NEAR(target.pose[1].position.x,1.F,kEpsilon);
    EXPECT_NEAR(target.pose[2].position.x,0.2F,kEpsilon);
    EXPECT_FLOAT_EQ(target.pose[3].position.y,-1.F);
    RestoreSocketBindings(entityManager,poses);
    RestoreLocalSocketTransforms(entityManager,transforms);
    binding.holderMaskRoot="missing";
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,true,poses,transforms);
    EXPECT_TRUE(binding.bound);
    EXPECT_EQ(binding.matchedTracks,0U);
    EXPECT_TRUE(target.pose.empty());
}

TEST_F(BoneAttachmentPassTest, LocalSocketBindingMovesIndependentModelBranchAndDoesNotGuessAmbiguousPair) {
    const auto object = [&](Entity parent, Math::Vector3 position) {
        const Entity e=entityManager.CreateEntity();
        TransformComponent t; t.localPosition=position;
        sceneGraph.AttachTransform(entityManager,e,t);
        if (parent!=kInvalidEntity) sceneGraph.SetParent(entityManager,e,parent);
        return e;
    };
    const auto scope=object(kInvalidEntity,{2.F,1.F,0.F});
    const auto holder=MakeSkeleton(scope);
    const auto model=object(scope,{8.F,0.F,0.F});
    const auto mesh=object(model,{0.F,0.5F,0.F});
    const auto source=MakeSkeleton(model);
    entityManager.GetComponent<TransformComponent>(source).localPosition={0.1F,0.F,0.F};
    entityManager.GetComponent<Skeleton3DComponent>(source).bones.push_back(
        {"socket",0,{0.25F,0.F,0.F},{},{1.F,1.F,1.F}});
    const auto owner=object(scope,{});
    LocalSocketBinding3DComponent binding;
    binding.holder=holder; binding.holderBone="hand"; binding.sourceBone="socket";
    entityManager.AddComponent<LocalSocketBinding3DComponent>(owner,binding);
    SocketBindingPassState poses; LocalSocketTransformState transforms;
    auto& live=entityManager.GetComponent<LocalSocketBinding3DComponent>(owner);
    const auto initialMesh=ComposeSceneObjectWorldFrame(entityManager,mesh).position;
    SyncLocalSocketBindings(entityManager,sceneGraph,{},true,poses,transforms);
    ASSERT_TRUE(live.bound);
    EXPECT_NE(ComposeSceneObjectWorldFrame(entityManager,mesh).position,initialMesh);
    ObjectWorldFrame hand{}, socket{};
    ASSERT_TRUE(TryResolveSkeletonBoneWorldFrame(entityManager.GetComponent<Skeleton3DComponent>(holder),1,
        ComposeSceneObjectWorldFrame(entityManager,holder),hand));
    ASSERT_TRUE(TryResolveSkeletonBoneWorldFrame(entityManager.GetComponent<Skeleton3DComponent>(source),2,
        ComposeSceneObjectWorldFrame(entityManager,source),socket));
    EXPECT_NEAR(Math::Length(hand.position-socket.position),0.F,kEpsilon);
    RestoreSocketBindings(entityManager,poses); RestoreLocalSocketTransforms(entityManager,transforms);
    EXPECT_EQ(ComposeSceneObjectWorldFrame(entityManager,mesh).position,initialMesh);
    const auto extra=MakeSkeleton(scope);
    SyncLocalSocketBindings(entityManager,sceneGraph,{},true,poses,transforms);
    EXPECT_FALSE(live.bound);
    EXPECT_TRUE(transforms.empty());
    live.source=source;
    SyncLocalSocketBindings(entityManager,sceneGraph,{},true,poses,transforms);
    EXPECT_TRUE(live.bound);
    EXPECT_TRUE(entityManager.GetComponent<Skeleton3DComponent>(extra).pose.empty());
    RestoreSocketBindings(entityManager,poses); RestoreLocalSocketTransforms(entityManager,transforms);
    EXPECT_EQ(ComposeSceneObjectWorldFrame(entityManager,mesh).position,initialMesh);
}

TEST_F(BoneAttachmentPassTest, LocalSocketTransfersExactKeyedPoseEveryFrame) {
    const auto scope=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,scope,TransformComponent{});
    const auto holder=MakeSkeleton(scope), source=MakeSkeleton(scope);
    const auto owner=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,owner,TransformComponent{});
    sceneGraph.SetParent(entityManager,owner,scope);
    auto& target=entityManager.GetComponent<Skeleton3DComponent>(holder);
    target.bones.push_back({"leg",0,{0.F,-1.F,0.F},{},{1.F,1.F,1.F}});
    LocalSocketBinding3DComponent binding;
    binding.holder=holder;binding.source=source;binding.holderBone="hand";binding.sourceBone="root";
    entityManager.AddComponent<LocalSocketBinding3DComponent>(owner,binding);
    Asset::AnimationClipAsset clip;
    clip.durationSeconds=1.0;
    const Math::Quaternion turned{0.F,0.F,.38268343F,.92387953F};
    clip.bones={{"hand",{{0.0,{{.5F,0.F,0.F},{},{1.F,1.F,1.F}}},
                         {1.0,{{.5F,0.F,0.F},turned,{1.F,1.F,1.F}}}}},
                {"leg",{{0.0,{{0.F,-2.F,0.F},turned,{1.F,1.F,1.F}}}}}};
    const auto sequencer=MakePropPlayer(source,{42U});
    const AnimationClipResolver resolver=[&](Asset::AssetGuid id){return id.value==42U?&clip:nullptr;};
    SocketBindingPassState poses;LocalSocketTransformState transforms;
    auto& live=entityManager.GetComponent<LocalSocketBinding3DComponent>(owner);
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,true,poses,transforms);
    ASSERT_TRUE(live.bound);
    RestoreSocketBindings(entityManager,poses);RestoreLocalSocketTransforms(entityManager,transforms);
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,true,poses,transforms);
    ASSERT_TRUE(live.bound);
    EXPECT_NEAR(target.pose[1].rotation.z,SampleAnimationTrack(clip.bones[0].samples,entityManager.GetComponent<AnimationSequencerComponent>(sequencer).currentTimeSeconds).rotation.z,kEpsilon);
    EXPECT_FLOAT_EQ(target.pose[2].position.y,-2.F);
    EXPECT_FLOAT_EQ(target.pose[2].rotation.z,turned.z);
    RestoreSocketBindings(entityManager,poses);RestoreLocalSocketTransforms(entityManager,transforms);
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,true,poses,transforms);
    EXPECT_NEAR(target.pose[1].rotation.z,SampleAnimationTrack(clip.bones[0].samples,entityManager.GetComponent<AnimationSequencerComponent>(sequencer).currentTimeSeconds).rotation.z,kEpsilon);
}

TEST_F(BoneAttachmentPassTest, SocketPreservesInheritedRotationAndAuthoredDescendantPose) {
    const auto scope=entityManager.CreateEntity();sceneGraph.AttachTransform(entityManager,scope,TransformComponent{});
    const auto holder=MakeSkeleton(scope),source=MakeSkeleton(scope),owner=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,owner,TransformComponent{});sceneGraph.SetParent(entityManager,owner,scope);
    auto& target=entityManager.GetComponent<Skeleton3DComponent>(holder);
    target.bones.push_back({"chest",1,{0.F,.4F,0.F},{},{1.F,1.F,1.F}});
    target.bones.push_back({"gesture",2,{0.F,.2F,0.F},{},{1.F,1.F,1.F}});
    LocalSocketBinding3DComponent binding;
    binding.holder=holder;binding.source=source;binding.holderBone="chest";binding.sourceBone="root";
    entityManager.AddComponent<LocalSocketBinding3DComponent>(owner,binding);
    Asset::AnimationClipAsset clip;clip.durationSeconds=1.0;
    const Math::Quaternion gesture{.38268343F,0.F,0.F,.92387953F};
    clip.bones={{"chest",{{0.0,{{0.F,.4F,0.F},{},{1.F,1.F,1.F}}}}},
                {"gesture",{{0.0,{{0.F,.2F,0.F},{},{1.F,1.F,1.F}}},
                    {1.0,{{0.F,.2F,0.F},gesture,{1.F,1.F,1.F}}}}}};
    const auto sequencer=MakePropPlayer(source,{42U});
    const AnimationClipResolver resolver=[&](Asset::AssetGuid id){return id.value==42U?&clip:nullptr;};
    SocketBindingPassState poses;LocalSocketTransformState transforms;
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,true,poses,transforms);
    RestoreSocketBindings(entityManager,poses);RestoreLocalSocketTransforms(entityManager,transforms);
    target.pose=GetSkeletonCurrentPose(target);
    const Math::Quaternion parentTurn{0.F,.25881905F,0.F,.96592583F};
    target.pose[1].rotation=parentTurn;
    StepProp(sequencer,source,clip,.05F);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolver,true,poses,transforms);
    ASSERT_TRUE(entityManager.GetComponent<LocalSocketBinding3DComponent>(owner).bound);
    EXPECT_EQ(target.pose[1].rotation,parentTurn);
    EXPECT_EQ(target.pose[2].position,Math::Vector3(0.F,.4F,0.F));
    const auto time=entityManager.GetComponent<AnimationSequencerComponent>(sequencer).currentTimeSeconds;
    EXPECT_NEAR(target.pose[3].rotation.x,SampleAnimationTrack(clip.bones[1].samples,time).rotation.x,kEpsilon);
    ObjectWorldFrame chest{};
    ASSERT_TRUE(TryResolveSkeletonBoneWorldFrame(target,2,ObjectWorldFrame{},chest));
    EXPECT_NEAR(std::abs(chest.rotation.y),std::abs(parentTurn.y),kEpsilon);
}
TEST_F(BoneAttachmentPassTest, LocalSocketUsesPropKeyframesAcrossDifferentParentChains) {
    const auto scope=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,scope,TransformComponent{});
    const auto holder=MakeSkeleton(scope),source=MakeSkeleton(scope),owner=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,owner,TransformComponent{});
    sceneGraph.SetParent(entityManager,owner,scope);
    auto& destination=entityManager.GetComponent<Skeleton3DComponent>(holder);
    auto& prop=entityManager.GetComponent<Skeleton3DComponent>(source);
    destination.bones.push_back({"socket",1,{.2F,0.F,0.F}});
    destination.bones.push_back({"leg",0,{0.F,-1.F,0.F}});
    prop.bones.push_back({"helper",1,{.15F,0.F,0.F}});
    prop.bones.push_back({"socket",2,{.05F,0.F,0.F}});
    prop.bones.push_back({"leg",0,{0.F,-1.F,0.F}});
    destination.pose=GetSkeletonCurrentPose(destination);
    destination.pose[3].position.y=-1.5F; // another driver owns the leg
    const auto player=MakePropPlayer(source,{42U});
    LocalSocketBinding3DComponent b;
    b.holder=holder;b.source=source;b.holderBone="socket";b.sourceBone="socket";
    entityManager.AddComponent<LocalSocketBinding3DComponent>(owner,b);
    Asset::AnimationClipAsset clip;clip.durationSeconds=1.;
    const Math::Quaternion turn{0.F,0.F,.70710678F,.70710678F};
    clip.bones={{"helper",{{0.,{{.15F,0.F,0.F},turn,{1.F,1.F,1.F}}}}},
                {"socket",{{0.,{{.05F,0.F,0.F},{},{1.F,1.F,1.F}}}}},
                {"leg",{{0.,{{0.F,-1.F,0.F},{},{1.F,1.F,1.F}}}}}};
    const auto resolve=[&](Asset::AssetGuid id){return id.value==42U?&clip:nullptr;};
    StepProp(player,source,clip,.05F);
    const auto before=prop.pose[2];
    SocketBindingPassState poses;LocalSocketTransformState transforms;
    const float time=entityManager.GetComponent<AnimationSequencerComponent>(player).currentTimeSeconds;
    SyncLocalSocketBindings(entityManager,sceneGraph,resolve,true,poses,transforms);
    const auto& live=entityManager.GetComponent<LocalSocketBinding3DComponent>(owner);
    ASSERT_TRUE(live.bound);
    EXPECT_EQ(live.matchedTracks,1U);
    EXPECT_NEAR(destination.pose[2].position.x,.15F,kEpsilon);
    EXPECT_NEAR(destination.pose[2].position.y,.05F,kEpsilon);
    EXPECT_NEAR(std::abs(destination.pose[2].rotation.z),turn.z,kEpsilon);
    EXPECT_FLOAT_EQ(destination.pose[3].position.y,-1.5F);
    EXPECT_EQ(prop.pose[2].position,before.position);
    EXPECT_EQ(prop.pose[2].rotation,before.rotation);
    EXPECT_FLOAT_EQ(entityManager.GetComponent<AnimationSequencerComponent>(player).currentTimeSeconds,time);
    RestoreSocketBindings(entityManager,poses); RestoreLocalSocketTransforms(entityManager,transforms);
    EXPECT_EQ(destination.pose[2].position,Math::Vector3(.2F,0.F,0.F));
    EXPECT_FLOAT_EQ(destination.pose[3].position.y,-1.5F);
}

TEST_F(BoneAttachmentPassTest, LocalSocketUsesNamedKeyframesWithoutPropBoneAndFollowsPausedPlayhead) {
    const auto scope=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,scope,TransformComponent{});
    const auto holder=MakeSkeleton(scope),source=MakeSkeleton(scope),owner=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,owner,TransformComponent{});
    sceneGraph.SetParent(entityManager,owner,scope);
    auto& dst=entityManager.GetComponent<Skeleton3DComponent>(holder);
    dst.bones.push_back({"finger",1,{.1F,0.F,0.F}});
    const auto driver=MakePropPlayer(source,{91U});
    LocalSocketBinding3DComponent b;
    b.holder=holder;b.source=source;b.holderBone="hand";b.sourceBone="hand";
    entityManager.AddComponent<LocalSocketBinding3DComponent>(owner,b);
    Asset::AnimationClipAsset clip;clip.durationSeconds=1.;
    clip.rest={{"root",-1,{},{}},{"hand",0,{.5F,0.F,0.F},{}},{"finger",1,{.1F,0.F,0.F},{}}};
    clip.bones={{"finger",{{0.,{{.1F,0.F,0.F},{},{1.F,1.F,1.F}}},
                          {1.,{{.3F,0.F,0.F},{},{1.F,1.F,1.F}}}}}};
    const auto resolve=[&](Asset::AssetGuid guid){return guid.value==91U?&clip:nullptr;};
    StepProp(driver,source,clip,.25F);
    SocketBindingPassState poses;LocalSocketTransformState transforms;
    SyncLocalSocketBindings(entityManager,sceneGraph,resolve,true,poses,transforms);
    const auto& live=entityManager.GetComponent<LocalSocketBinding3DComponent>(owner);
    ASSERT_TRUE(live.bound);EXPECT_EQ(live.matchedTracks,1U);
    EXPECT_NEAR(dst.pose[2].position.x,.15F,kEpsilon);
    RestoreSocketBindings(entityManager,poses); RestoreLocalSocketTransforms(entityManager,transforms);
    auto& playing=entityManager.GetComponent<AnimationSequencerComponent>(driver);
    StopAnimationSequencer(playing);
    SyncLocalSocketBindings(entityManager,sceneGraph,resolve,false,poses,transforms);
    EXPECT_TRUE(live.bound); EXPECT_NEAR(dst.pose[2].position.x,.15F,kEpsilon);
    EXPECT_FLOAT_EQ(playing.currentTimeSeconds,.25F);
    RestoreSocketBindings(entityManager,poses); RestoreLocalSocketTransforms(entityManager,transforms);
    EXPECT_TRUE(dst.pose.empty());
}

TEST_F(BoneAttachmentPassTest, AutoPairUsesUniquePropSequencerWhenSocketsHaveSameName) {
    const auto scope=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,scope,TransformComponent{});
    const auto holder=MakeSkeleton(scope),source=MakeSkeleton(scope),owner=entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager,owner,TransformComponent{});
    sceneGraph.SetParent(entityManager,owner,scope);
    LocalSocketBinding3DComponent b;b.holderBone="hand";b.sourceBone="hand";
    entityManager.AddComponent<LocalSocketBinding3DComponent>(owner,b);
    const auto player=MakePropPlayer(source,{42U});
    Asset::AnimationClipAsset clip;clip.durationSeconds=1.;
    clip.bones={{"hand",{{0.,{{.5F,0.F,0.F},{},{1.F,1.F,1.F}}},{1.,{{.7F,0.F,0.F},{},{1.F,1.F,1.F}}}}}};
    const auto resolve=[&](Asset::AssetGuid guid){return guid.value==42U?&clip:nullptr;};
    StepProp(player,source,clip,.25F);
    SocketBindingPassState poses;LocalSocketTransformState transforms;
    SyncLocalSocketBindings(entityManager,sceneGraph,resolve,true,poses,transforms);
    auto& live=entityManager.GetComponent<LocalSocketBinding3DComponent>(owner);
    ASSERT_TRUE(live.bound);EXPECT_EQ(live.matchedTracks,1U);
    EXPECT_NEAR(entityManager.GetComponent<Skeleton3DComponent>(holder).pose[1].position.x,.55F,kEpsilon);
    RestoreSocketBindings(entityManager,poses);RestoreLocalSocketTransforms(entityManager,transforms);
    const auto otherPlayer=MakePropPlayer(holder,{55U});(void)otherPlayer;
    SyncLocalSocketBindings(entityManager,sceneGraph,resolve,true,poses,transforms);
    EXPECT_FALSE(live.bound); // no guessing when both are animated
    live.holder=holder;live.source=source;
    SyncLocalSocketBindings(entityManager,sceneGraph,resolve,true,poses,transforms);
    EXPECT_TRUE(live.bound); // explicit slots are authoritative
}

TEST_F(BoneAttachmentPassTest, GraphSocketTransfersExactPoseBeforeAndAfterHolderChange) {
    const auto holder=MakeSkeleton(kInvalidEntity), other=MakeSkeleton(kInvalidEntity);
    BoneAttachment3DComponent attachment;attachment.boneName="hand";
    const auto item=MakeAttachment(kInvalidEntity,holder,attachment);
    const auto source=MakeSkeleton(item);
    AnimationGraphComponent tree;
    AnimationGraphNode route;route.id=3;route.kind=AnimationGraphNodeKind::SocketBinding;route.inputs={2};
    tree.nodes[0].inputs={3};tree.nodes.push_back(route);tree.nodeStates.resize(tree.nodes.size());
    tree.socketSource=source;tree.socketAnimateRotation=true;
    tree.socketTracks={{"hand",{{},{},{1.F,1.F,1.F}},1.F}};
    entityManager.AddComponent<AnimationGraphComponent>(source,tree);
    auto& live=entityManager.GetComponent<AnimationGraphComponent>(source);
    SocketBindingPassState poses;
    ASSERT_EQ(ApplySocketBindings(entityManager,sceneGraph,poses),1U);
    RestoreSocketBindings(entityManager,poses);
    live.socketTracks[0].pose.rotation={0.F,0.F,.38268343F,.92387953F};
    ASSERT_EQ(ApplySocketBindings(entityManager,sceneGraph,poses),1U);
    EXPECT_NEAR(entityManager.GetComponent<Skeleton3DComponent>(holder).pose[1].rotation.z,.38268343F,kEpsilon);
    RestoreSocketBindings(entityManager,poses);
    entityManager.GetComponent<BoneAttachment3DComponent>(item).skeleton=other;
    ASSERT_EQ(ApplySocketBindings(entityManager,sceneGraph,poses),1U);
    EXPECT_NEAR(entityManager.GetComponent<Skeleton3DComponent>(other).pose[1].rotation.z,.38268343F,kEpsilon);
}

TEST_F(BoneAttachmentPassTest, SocketBindingOnlyTouchesCurrentHolderAndRestoresOnOwnerChange) {
    const Entity holder = MakeSkeleton(kInvalidEntity);
    const Entity other = MakeSkeleton(kInvalidEntity);
    BoneAttachment3DComponent attachment;
    attachment.boneName = "hand";
    const Entity prop = MakeAttachment(kInvalidEntity, holder, attachment);
    const Entity source = MakeSkeleton(prop);
    AnimationGraphComponent tree;
    AnimationGraphNode socket;
    socket.id = 3U; socket.kind = AnimationGraphNodeKind::SocketBinding; socket.inputs = {2U};
    tree.nodes[0].inputs = {3U};
    tree.nodes.push_back(socket);
    tree.socketSource = source;
    tree.socketAnimatePosition = true;
    tree.socketTracks = {{"hand", {{2.F,0.F,0.F}, {}, {3.F,3.F,3.F}}, .5F},
                         {"unmatched", {{99.F,0.F,0.F}, {}, {}}, 1.F}};
    entityManager.AddComponent<AnimationGraphComponent>(source, tree);
    entityManager.AddComponent<AnimationDriverComponent>(source);
    SocketBindingPassState state;
    ASSERT_EQ(ApplySocketBindings(entityManager, sceneGraph, state), 1U);
    auto& first = entityManager.GetComponent<Skeleton3DComponent>(holder);
    auto& next = entityManager.GetComponent<Skeleton3DComponent>(other);
    EXPECT_FLOAT_EQ(first.pose[1].position.x, 1.25F);
    EXPECT_FLOAT_EQ(first.pose[1].scale.x, 1.F);
    EXPECT_FLOAT_EQ(first.pose[0].position.x, 0.F);
    EXPECT_TRUE(next.pose.empty());
    RestoreSocketBindings(entityManager, state);
    EXPECT_TRUE(first.pose.empty());
    entityManager.GetComponent<BoneAttachment3DComponent>(prop).skeleton = other;
    ASSERT_EQ(ApplySocketBindings(entityManager, sceneGraph, state), 1U);
    EXPECT_TRUE(first.pose.empty());
    EXPECT_FLOAT_EQ(next.pose[1].position.x, 1.25F);
    RestoreSocketBindings(entityManager, state);
    entityManager.GetComponent<BoneAttachment3DComponent>(prop).enabled = false;
    EXPECT_EQ(ApplySocketBindings(entityManager, sceneGraph, state), 0U);
    EXPECT_TRUE(next.pose.empty());
}

TEST_F(BoneAttachmentPassTest, SocketBindingRejectsCompetingClaimsAndDestroyedHolder) {
    const auto holder = MakeSkeleton(kInvalidEntity);
    BoneAttachment3DComponent attachment;
    attachment.boneName = "hand";
    const auto create = [&](float x) {
        const auto prop = MakeAttachment(kInvalidEntity, holder, attachment);
        const auto source = MakeSkeleton(prop);
        AnimationGraphComponent tree;
        AnimationGraphNode socket;
        socket.id = 3U; socket.kind = AnimationGraphNodeKind::SocketBinding; socket.inputs = {2U};
        tree.nodes[0].inputs = {3U};
        tree.nodes.push_back(socket);
        tree.socketSource = source;
        tree.socketAnimatePosition = true;
        tree.socketTracks = {{"hand", {{x,0.F,0.F}, {}, {1.F,1.F,1.F}}, 1.F}};
        entityManager.AddComponent<AnimationGraphComponent>(source, tree);
        return prop;
    };
    const auto first = create(1.F);
    const auto second = create(2.F);
    SocketBindingPassState state;
    EXPECT_EQ(ApplySocketBindings(entityManager, sceneGraph, state), 0U);
    EXPECT_TRUE(entityManager.GetComponent<Skeleton3DComponent>(holder).pose.empty());
    entityManager.GetComponent<BoneAttachment3DComponent>(second).enabled = false;
    ASSERT_EQ(ApplySocketBindings(entityManager, sceneGraph, state), 1U);
    EXPECT_FLOAT_EQ(entityManager.GetComponent<Skeleton3DComponent>(holder).pose[1].position.x, 1.F);
    entityManager.DestroyEntity(holder);
    RestoreSocketBindings(entityManager, state);
    const auto replacement = MakeSkeleton(kInvalidEntity);
    EXPECT_EQ(ApplySocketBindings(entityManager, sceneGraph, state), 0U);
    EXPECT_TRUE(entityManager.GetComponent<Skeleton3DComponent>(replacement).pose.empty());
    EXPECT_TRUE(entityManager.IsAlive(first));
}

TEST_F(BoneAttachmentPassTest, PutsAnAttachmentOnItsBoneInItsParentsSpace) {
    // Character at x=10, skeleton inside it, attachment sitting 10 cm up the hand bone. The object is
    // a real child of the character, so what the pass writes is the PARENT-RELATIVE transform that
    // the scene graph will compose back onto the bone's world frame - not the world frame itself,
    // which propagation would then move a second time.
    const Entity character = entityManager.CreateEntity();
    TransformComponent characterTransform;
    characterTransform.localPosition = Math::Vector3{10.0F, 0.0F, 0.0F};
    sceneGraph.AttachTransform(entityManager, character, characterTransform);
    const Entity skeleton = MakeSkeleton(character);
    BoneAttachment3DComponent attachment;
    attachment.boneName = "hand";
    attachment.localPosition = Math::Vector3{0.0F, 0.1F, 0.0F};
    const Entity entity = MakeAttachment(character, skeleton, attachment);

    const BoneAttachmentPassReport report = SyncBoneAttachment3DObjects(entityManager, sceneGraph);
    EXPECT_EQ(report.considered, 1U);
    EXPECT_EQ(report.bound, 1U);
    EXPECT_EQ(report.unbound, 0U);

    const BoneAttachment3DComponent& resolved =
        entityManager.GetComponent<BoneAttachment3DComponent>(entity);
    EXPECT_TRUE(resolved.bound);
    EXPECT_EQ(resolved.resolvedBoneIndex, 1U) << "the pass records which bone it actually bound";

    const TransformComponent& local = entityManager.GetComponent<TransformComponent>(entity);
    EXPECT_NEAR(local.localPosition.x, 0.5F, kEpsilon) << "the hand's half metre, relative to the character";
    EXPECT_NEAR(local.localPosition.y, 0.1F, kEpsilon);
    EXPECT_NEAR(local.localPosition.z, 0.0F, kEpsilon);
    EXPECT_TRUE(entityManager.GetComponent<WorldTransformComponent>(entity).dirty)
        << "the world transform is marked for the propagation pass rather than written here";

    sceneGraph.Update(entityManager);
    const Math::Vector3 world = entityManager.GetComponent<WorldTransformComponent>(entity).worldPosition;
    EXPECT_NEAR(world.x, 10.5F, kEpsilon);
    EXPECT_NEAR(world.y, 0.1F, kEpsilon);
    EXPECT_NEAR(world.z, 0.0F, kEpsilon);
}

TEST_F(BoneAttachmentPassTest, FollowsTheRuntimePoseWhenTheSkeletonHasOne) {
    const Entity character = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, character, TransformComponent{});
    const Entity skeleton = MakeSkeleton(character);
    BoneAttachment3DComponent attachment;
    attachment.boneName = "hand";
    const Entity entity = MakeAttachment(character, skeleton, attachment);

    // Something raised the root a metre. The hand's own transform is relative to the ROOT bone, so it
    // goes with it - the pose is read per bone, and the bones the pose does not cover keep their rest
    // transform.
    Skeleton3DComponent& posed = entityManager.GetComponent<Skeleton3DComponent>(skeleton);
    posed.pose = {SkeletonBonePose{{0.0F, 1.0F, 0.0F}, {}, {1.0F, 1.0F, 1.0F}}};

    static_cast<void>(SyncBoneAttachment3DObjects(entityManager, sceneGraph));
    sceneGraph.Update(entityManager);
    const Math::Vector3 world = entityManager.GetComponent<WorldTransformComponent>(entity).worldPosition;
    EXPECT_NEAR(world.x, 0.5F, kEpsilon);
    EXPECT_NEAR(world.y, 1.0F, kEpsilon);
}

TEST_F(BoneAttachmentPassTest, PropagatesTheCurrentBonePoseToAnAttachedChildInTheSamePass) {
    const Entity character = entityManager.CreateEntity();
    TransformComponent characterTransform{};
    characterTransform.localPosition = {10.0F, 0.0F, 0.0F};
    characterTransform.localScale = {2.0F, 2.0F, 2.0F};
    sceneGraph.AttachTransform(entityManager, character, characterTransform);
    const Entity skeleton = MakeSkeleton(character);
    BoneAttachment3DComponent attachment{};
    attachment.boneName = "hand";
    const Entity holder = MakeAttachment(character, skeleton, attachment);
    const Entity prop = entityManager.CreateEntity();
    TransformComponent propOffset{};
    propOffset.localPosition.x = 0.25F;
    sceneGraph.AttachTransform(entityManager, prop, propOffset);
    sceneGraph.SetParent(entityManager, prop, holder);
    sceneGraph.Update(entityManager);

    Math::Quaternion turn{};
    ASSERT_TRUE(Math::TryMakeAxisAngle({0.0F, 0.0F, 1.0F}, 1.5707963F, turn));
    auto& posed = entityManager.GetComponent<Skeleton3DComponent>(skeleton);
    posed.pose = {{{0.0F, 1.0F, 0.0F}, turn, {1.0F, 1.0F, 1.0F}}};

    ASSERT_EQ(SyncBoneAttachment3DObjects(entityManager, sceneGraph).bound, 1U);
    sceneGraph.Update(entityManager);
    const auto& world = entityManager.GetComponent<WorldTransformComponent>(prop);
    EXPECT_NEAR(world.worldPosition.x, 10.0F, kEpsilon);
    EXPECT_NEAR(world.worldPosition.y, 3.5F, kEpsilon);
    EXPECT_NEAR(Math::RotateVector(world.worldRotation, {1.0F, 0.0F, 0.0F}).y, 1.0F, kEpsilon);
}

TEST_F(BoneAttachmentPassTest, ResolvesNestedAttachmentsParentsFirst) {
    // A rifle in the hand, a scope on the rifle. The scope has to be composed from the rifle's
    // transform as this pass wrote it, not from the transform it was authored with - which is why the
    // pass resolves by hierarchy depth rather than in storage order.
    const Entity character = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, character, TransformComponent{});
    const Entity skeleton = MakeSkeleton(character);
    BoneAttachment3DComponent rifleComponent;
    rifleComponent.boneName = "hand";
    const Entity rifle = MakeAttachment(character, skeleton, rifleComponent);
    BoneAttachment3DComponent scopeComponent;
    scopeComponent.boneName = "root";
    scopeComponent.localPosition = Math::Vector3{0.0F, 0.2F, 0.0F};
    const Entity scope = MakeAttachment(rifle, skeleton, scopeComponent);

    const BoneAttachmentPassReport report = SyncBoneAttachment3DObjects(entityManager, sceneGraph);
    EXPECT_EQ(report.bound, 2U);

    // The scope rides the root bone at the character's origin, 20 cm up: relative to the RIFLE, which
    // this pass already put half a metre along +X.
    const TransformComponent& scopeLocal = entityManager.GetComponent<TransformComponent>(scope);
    EXPECT_NEAR(scopeLocal.localPosition.x, -0.5F, kEpsilon);
    EXPECT_NEAR(scopeLocal.localPosition.y, 0.2F, kEpsilon);
    sceneGraph.Update(entityManager);
    const Math::Vector3 scopeWorld = entityManager.GetComponent<WorldTransformComponent>(scope).worldPosition;
    EXPECT_NEAR(scopeWorld.x, 0.0F, kEpsilon);
    EXPECT_NEAR(scopeWorld.y, 0.2F, kEpsilon);
}

TEST_F(BoneAttachmentPassTest, LeavesAnAttachmentAloneWhenItCannotResolveAndSaysSo) {
    const Entity character = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, character, TransformComponent{});
    const Entity skeleton = MakeSkeleton(character);

    // Four unbound reasons, each of which keeps the authored transform: a bone the skeleton does not
    // have, an attachment switched off, a skeleton switched off, and a skeleton reference that names
    // no live entity at all.
    BoneAttachment3DComponent missingBone;
    missingBone.boneName = "tail";
    const Entity tail = MakeAttachment(character, skeleton, missingBone);
    BoneAttachment3DComponent switchedOff;
    switchedOff.boneName = "hand";
    switchedOff.enabled = false;
    const Entity off = MakeAttachment(character, skeleton, switchedOff);
    BoneAttachment3DComponent onDisabledSkeleton;
    onDisabledSkeleton.boneName = "hand";
    const Entity orphan = MakeAttachment(character, skeleton, onDisabledSkeleton);
    BoneAttachment3DComponent dangling;
    dangling.boneName = "hand";
    const Entity danglingEntity = MakeAttachment(character, kInvalidEntity, dangling);

    entityManager.GetComponent<Skeleton3DComponent>(skeleton).enabled = false;
    const BoneAttachmentPassReport report = SyncBoneAttachment3DObjects(entityManager, sceneGraph);
    EXPECT_EQ(report.considered, 4U);
    EXPECT_EQ(report.bound, 0U);
    EXPECT_EQ(report.unbound, 4U);

    for (const Entity entity : {tail, off, orphan, danglingEntity}) {
        const BoneAttachment3DComponent& component =
            entityManager.GetComponent<BoneAttachment3DComponent>(entity);
        EXPECT_FALSE(component.bound);
        EXPECT_EQ(component.resolvedBoneIndex, kInvalidSkeletonBoneIndex);
        const Math::Vector3 position = entityManager.GetComponent<TransformComponent>(entity).localPosition;
        EXPECT_NEAR(position.x, 0.0F, kEpsilon) << "an unresolved attachment keeps what it was authored with";
        EXPECT_NEAR(position.y, 0.0F, kEpsilon);
        EXPECT_NEAR(position.z, 0.0F, kEpsilon);
    }
}

TEST_F(BoneAttachmentPassTest, LetsABoneIndexBeatTheNameWhenItNamesARealBone) {
    const Entity character = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, character, TransformComponent{});
    const Entity skeleton = MakeSkeleton(character);
    BoneAttachment3DComponent component;
    component.boneName = "hand";
    component.boneIndex = 0U; // the root, which wins over the name by the pair's rule
    const Entity entity = MakeAttachment(character, skeleton, component);

    static_cast<void>(SyncBoneAttachment3DObjects(entityManager, sceneGraph));
    EXPECT_EQ(entityManager.GetComponent<BoneAttachment3DComponent>(entity).resolvedBoneIndex, 0U);
    sceneGraph.Update(entityManager);
    const Math::Vector3 world = entityManager.GetComponent<WorldTransformComponent>(entity).worldPosition;
    EXPECT_NEAR(world.x, 0.0F, kEpsilon) << "the root bone is at the skeleton, not half a metre along it";

    // An index that names nothing falls back to the name - that is what makes a re-exported rig with
    // its bones in a different order keep working when the attachment carries both.
    // Read back what is on the entity: the reference lives there, and a locally built component that
    // never had it set would clear the skeleton rather than re-point the bone.
    BoneAttachment3DComponent updated =
        entityManager.GetComponent<BoneAttachment3DComponent>(entity);
    updated.boneIndex = 9U;
    updated.boneName = "hand";
    entityManager.GetComponent<BoneAttachment3DComponent>(entity) = updated;
    static_cast<void>(SyncBoneAttachment3DObjects(entityManager, sceneGraph));
    EXPECT_EQ(entityManager.GetComponent<BoneAttachment3DComponent>(entity).resolvedBoneIndex, 1U);
}

TEST_F(BoneAttachmentPassTest, SkipsAttachmentsThatDoNotTick) {
    const Entity character = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, character, TransformComponent{});
    const Entity skeleton = MakeSkeleton(character);
    BoneAttachment3DComponent component;
    component.boneName = "hand";
    const Entity entity = MakeAttachment(character, skeleton, component);
    ProcessComponent process;
    process.mode = TickMode::Never;
    entityManager.AddComponent<ProcessComponent>(entity, process);
    sceneGraph.Update(entityManager);

    const BoneAttachmentPassReport report = SyncBoneAttachment3DObjects(entityManager, sceneGraph);
    EXPECT_EQ(report.considered, 0U) << "an entity that does not run is not looked at, like every other system";
    EXPECT_FALSE(entityManager.GetComponent<BoneAttachment3DComponent>(entity).bound);

    // Switching it back on resolves it on the very next pass, with no other state to reset.
    entityManager.GetComponent<ProcessComponent>(entity).mode = TickMode::Running;
    sceneGraph.Update(entityManager);
    const BoneAttachmentPassReport again = SyncBoneAttachment3DObjects(entityManager, sceneGraph);
    EXPECT_EQ(again.considered, 1U);
    EXPECT_EQ(again.bound, 1U);
}

TEST_F(BoneAttachmentPassTest, DoesNothingInASceneWithNoAttachments) {
    const Entity character = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, character, TransformComponent{});
    const BoneAttachmentPassReport report = SyncBoneAttachment3DObjects(entityManager, sceneGraph);
    EXPECT_EQ(report.considered, 0U);
    EXPECT_EQ(report.bound, 0U);
    EXPECT_EQ(report.unbound, 0U);
}

} // namespace
} // namespace AE::Scene::Tests
