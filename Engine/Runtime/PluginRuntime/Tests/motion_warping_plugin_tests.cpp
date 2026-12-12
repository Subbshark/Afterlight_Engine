// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "animation_clip_asset.h"
#include "animation_external_node.h"
#include "animation_graph.h"
#include "native_plugin_host.h"
#include "plugin_service_registry.h"
#include "skeleton_3d.h"
#include "ae_graph.h"
#include <gtest/gtest.h>

namespace AE::PluginRuntime {
const AeGraphService* GraphServiceTable() noexcept;
namespace Tests {
#ifdef AE_MOTIONWARPING_LIBRARY_PATH
TEST(MotionWarpingPlugin, RegistersSingleInputAndSharesTheConformedClipTrajectory) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH,GraphServiceTable(),AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry,&services);
    const auto loaded = host.Load(AE_MOTIONWARPING_LIBRARY_PATH);
    ASSERT_TRUE(loaded.IsLoaded()) << loaded.message;

    Scene::AnimationGraphComponent graph;
    graph.nodes.resize(3);
    graph.nodes[0].inputs = {3};
    graph.nodes[1].clip = Asset::AssetGuid{42};
    graph.nodes[1].loop = false;
    auto& warp = graph.nodes[2];
    warp.id = 3;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(warp,"motionwarping.align"));
    ASSERT_EQ(warp.inputs.size(),1U);
    warp.inputs = {2};
    warp.externalSceneTarget = Scene::Entity{8,1};
    EXPECT_TRUE(Scene::ValidateAnimationExternalNode(warp).empty());

    Scene::Skeleton3DComponent skeleton;
    skeleton.bones.emplace_back().name = "root";
    Asset::AnimationClipAsset clip;
    clip.durationSeconds = 1.0;
    Asset::AnimationAssetSample end;
    end.timeSeconds = 1.0;
    end.pose.position.z = -1;
    clip.bones.push_back({"root",{Asset::AnimationAssetSample{},end}});
    Scene::AnimationDriverComponent mixer;
    mixer.rootMotion = Scene::AnimationRootMotionMode::ApplyToTarget;
    mixer.rootMotionBone = "root";
    const auto step = [&] {
        return Scene::StepSkeletalAnimationGraph(graph,[&](Asset::AssetGuid id) {
            return id == Asset::AssetGuid{42} ? &clip : nullptr;
        },0.10F,skeleton,mixer);
    };
    ASSERT_TRUE(step());
    ASSERT_TRUE(step());
    ASSERT_TRUE(graph.rootWarp.valid);
    EXPECT_EQ(graph.rootWarp.marker,warp.externalSceneTarget);
    EXPECT_NEAR(graph.rootWarp.rawBefore.y,-0.10,1e-6);
    EXPECT_NEAR(graph.rootWarp.rawNow.y,-0.20,1e-6);
    EXPECT_NEAR(graph.rootWarp.rawEnd.y,-0.85,1e-6);
    EXPECT_NEAR(graph.rootMotionDelta.z,-0.10,1e-6);
    EXPECT_FLOAT_EQ(skeleton.pose[0].position.z,0);

    graph.nodes[1].loop = true;
    ASSERT_TRUE(step());
    EXPECT_FALSE(graph.rootWarp.valid);
    EXPECT_EQ(graph.rootWarp.nodeIndex,2U);
    EXPECT_TRUE(host.Unload("ae.motionwarping"));
    ASSERT_TRUE(step());
    EXPECT_EQ(graph.rootWarp.nodeIndex,Scene::kMaximumAnimationGraphNodes);
}
#endif
} // namespace Tests
} // namespace AE::PluginRuntime
