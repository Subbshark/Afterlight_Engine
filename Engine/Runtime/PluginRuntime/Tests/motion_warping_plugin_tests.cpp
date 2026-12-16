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
    EXPECT_EQ(Scene::AnimationExternalDisplayName("motionwarping.align"), "Motion Warping");
    EXPECT_EQ(Scene::AnimationExternalDisplayName("motionwarping.low_vault"), "Adaptive Traversal");
    const auto arrival = Scene::AnimationExternalNodes().Find("motionwarping.align");
    const auto traversal = Scene::AnimationExternalNodes().Find("motionwarping.low_vault");
    ASSERT_NE(arrival, nullptr);
    ASSERT_NE(traversal, nullptr);
    using Presentation = Scene::AnimationExternalPresentation;
    EXPECT_EQ(arrival->Presentation().target, Presentation::Target::Transform);
    EXPECT_EQ(arrival->Presentation().sceneTargetLabel, "Arrival marker");
    EXPECT_EQ(traversal->Presentation().target, Presentation::Target::None);
    EXPECT_FALSE(arrival->CanFitRootRoute());
    EXPECT_TRUE(traversal->CanFitRootRoute());
    Scene::AnimationGraphNode mantleNode;
    ASSERT_TRUE(Scene::InitializeAnimationExternalNode(mantleNode,"motionwarping.low_vault"));
    EXPECT_TRUE(traversal->CanPlanCharacterRoute());
    EXPECT_FALSE(arrival->CanPlanCharacterRoute());
    EXPECT_EQ(traversal->RoutePolicy(mantleNode).rootBone,"Root");
    std::vector<Scene::AnimationContactMarker> markers{{"Grip Start",.4},{"Grip End",.8}};
    const auto window=traversal->ContactWindow(mantleNode,2,markers);
    ASSERT_TRUE(window);
    EXPECT_FLOAT_EQ(window->start,.2F);
    EXPECT_FLOAT_EQ(window->end,.4F);
    markers.push_back({"Grip End",1.0});
    EXPECT_FALSE(traversal->ContactWindow(mantleNode,2,markers));
    markers.resize(2);
    markers[1].seconds=.3;
    EXPECT_FALSE(traversal->ContactWindow(mantleNode,2,markers));
    markers.pop_back();
    EXPECT_FALSE(traversal->ContactWindow(mantleNode,2,markers));

    std::vector<Scene::MantleRootKey> keys{{0,{}},{.2F,{}},{.4F,{0,.35F,-.05F}},
        {.65F,{0,1.2F,-.2F}},{1.F,{0,1.2F,-.70F}}};
    const Scene::AnimationRootRouteFit request{keys,{0,.81F,0},{0,2.06F,-.8F},{0,0,-1}};
    const auto fitted = traversal->FitRootRoute(mantleNode, request);
    ASSERT_EQ(fitted.size(),keys.size());
    EXPECT_EQ(fitted[1].center,request.start);
    EXPECT_NEAR(fitted[2].center.y,.81F+.35F*(1.25F/1.2F),1.e-4F);
    EXPECT_EQ(fitted.back().center,request.landing);
    keys[2].center.y = 1.5F;
    EXPECT_TRUE(traversal->FitRootRoute(mantleNode, request).empty()) << "No extra jump apex.";
    keys[2].center.y = .35F;
    keys[2].phase = keys[1].phase;
    EXPECT_TRUE(traversal->FitRootRoute(mantleNode, request).empty()) << "Duplicate time.";
    std::vector<Scene::MantleRootKey> inPlace{{0,{}},{1,{}}};
    EXPECT_TRUE(traversal->FitRootRoute(mantleNode,
        {inPlace,request.start,request.landing,request.forward}).empty());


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
    EXPECT_EQ(Scene::AnimationExternalDisplayName("motionwarping.low_vault"), "Low Vault");
    EXPECT_TRUE(traversal->FitRootRoute(mantleNode, request).empty());
    ASSERT_TRUE(step());
    EXPECT_EQ(graph.rootWarp.nodeIndex,Scene::kMaximumAnimationGraphNodes);
}
TEST(MotionWarpingPlugin, AnyOptedInPoseModifierWaitsForObservedArrival) {
    using namespace Scene;
    class PoseProbe final : public IAnimationExternalNodeInstance {
    public:
        PoseProbe(bool waits, unsigned& calls) : m_waits(waits), m_calls(calls) {}
        std::unique_ptr<IAnimationExternalInstance> Clone() const override {
            return std::make_unique<PoseProbe>(*this);
        }
        std::optional<AnimationExternalPlayback> Step(const AnimationExternalContext&) override {
            return std::nullopt;
        }
        bool IsPoseModifier() const noexcept override { return true; }
        bool WaitsForRootWarp() const noexcept override { return m_waits; }
        void ModifyPose(const AnimationExternalContext&, std::span<const SkeletonBone>,
                        std::span<Core::TransformPose>) override { ++m_calls; }
    private:
        bool m_waits;
        unsigned& m_calls;
    };
    class ProbeType final : public IAnimationExternalNodeType {
    public:
        ProbeType(std::string_view name, bool waits, unsigned& calls) : m_name(name), m_waits(waits), m_calls(calls) {}
        std::string_view TypeName() const noexcept override { return m_name; }
        bool IsPoseModifier() const noexcept override { return true; }
        std::string Validate(const AnimationGraphNode&) const override { return {}; }
        std::unique_ptr<IAnimationExternalNodeInstance> Create(const AnimationGraphNode&) const override {
            return std::make_unique<PoseProbe>(m_waits, m_calls);
        }
    private:
        std::string_view m_name;
        bool m_waits;
        unsigned& m_calls;
    };
    unsigned dependentCalls = 0, independentCalls = 0;
    struct Cleanup {
        ~Cleanup() {
            AnimationExternalNodes().Unregister("test.dependent");
            AnimationExternalNodes().Unregister("test.independent");
        }
    } cleanup;
    ASSERT_TRUE(AnimationExternalNodes().Register(std::make_shared<ProbeType>("test.dependent", true, dependentCalls)));
    ASSERT_TRUE(AnimationExternalNodes().Register(std::make_shared<ProbeType>("test.independent", false, independentCalls)));
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    ASSERT_TRUE(host.Load(AE_MOTIONWARPING_LIBRARY_PATH).IsLoaded());

    AnimationGraphComponent graph;
    graph.nodes.resize(5);
    graph.nodes[0].inputs = {5};
    graph.nodes[1].clip = Asset::AssetGuid{42};
    graph.nodes[1].loop = false;
    auto external = [&](std::size_t index, const char* type) {
        auto& node = graph.nodes[index];
        node.id = static_cast<std::uint32_t>(index + 1);
        if (!InitializeAnimationExternalNode(node, type)) return false;
        node.inputs = {static_cast<std::uint32_t>(index)};
        return true;
    };
    ASSERT_TRUE(external(2, "motionwarping.align"));
    ASSERT_TRUE(external(3, "test.dependent"));
    ASSERT_TRUE(external(4, "test.independent"));
    graph.nodes[2].externalSceneTarget = Entity{8, 1};

    Skeleton3DComponent skeleton;
    skeleton.bones.emplace_back().name = "root";
    Asset::AnimationClipAsset clip;
    clip.durationSeconds = 1.0;
    Asset::AnimationAssetSample end;
    end.timeSeconds = 1.0;
    end.pose.position.z = -1;
    clip.bones.push_back({"root", {Asset::AnimationAssetSample{}, end}});
    AnimationDriverComponent mixer;
    mixer.rootMotion = AnimationRootMotionMode::ApplyToTarget;
    mixer.rootMotionBone = "root";
    const auto step = [&] {
        return StepSkeletalAnimationGraph(graph, [&](Asset::AssetGuid id) {
            return id == Asset::AssetGuid{42} ? &clip : nullptr;
        }, 0.1F, skeleton, mixer);
    };
    for (int i = 0; i < 12; ++i) ASSERT_TRUE(step());
    ASSERT_TRUE(graph.rootWarp.valid);
    EXPECT_EQ(dependentCalls, 0U) << "Clip finished, but the controller did not confirm arrival.";
    EXPECT_GT(independentCalls, 0U);
    graph.nodeStates[2].rootWarpAligned = true;
    ASSERT_TRUE(step());
    EXPECT_EQ(dependentCalls, 1U);
    graph.nodes[3].inputs = {2};
    graph.nodes.erase(graph.nodes.begin() + 2); // Keep the graph connected after removing the warp.
    ASSERT_TRUE(step());
    EXPECT_EQ(dependentCalls, 2U) << "Without upstream warp this modifier runs normally.";
}
#endif
} // namespace Tests
} // namespace AE::PluginRuntime
