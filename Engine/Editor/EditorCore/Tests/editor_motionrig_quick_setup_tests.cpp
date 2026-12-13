// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "../Internal/shell/anim_graph/editor_external_quick_setup.h"
#include "ae_graph.h"
#include "native_plugin_host.h"
#include "plugin_service_registry.h"

#include <algorithm>
#include <gtest/gtest.h>

namespace AE::PluginRuntime { const AeGraphService* GraphServiceTable() noexcept; }
#ifdef AE_MOTIONRIG_LIBRARY_PATH
namespace AE::Editor {
namespace {

Scene::Skeleton3DComponent Example() {
    Scene::Skeleton3DComponent rig;
    const auto add = [&](const char* name, int parent, Math::Vector3 p) {
        Scene::SkeletonBone b;
        b.name = name;
        b.parentIndex = parent;
        b.localPosition = p;
        rig.bones.push_back(b);
    };
    add("root", -1, {});
    add("hips", 0, {0, 0.85F, 0});
    add("spine", 1, {0, 0.2F, 0});
    add("chest", 2, {0, 0.2F, 0});
    add("head", 3, {0, 0.3F, 0});
    add("upperarm.l", 3, {0.2F, 0.1F, 0});
    add("lowerarm.l", 5, {0.27F, 0, 0});
    add("wrist.l", 6, {0.27F, 0, 0});
    add("hand.l", 7, {0.06F, 0, 0});
    add("upperleg.l", 1, {0.15F, 0, 0});
    add("lowerleg.l", 9, {0, -0.4F, 0});
    add("foot.l", 10, {0, -0.35F, 0});
    add("toes.l", 11, {0, -0.06F, 0.19F});
    add("upperleg.r", 1, {-0.15F, 0, 0});
    add("lowerleg.r", 13, {0, -0.4F, 0});
    add("foot.r", 14, {0, -0.35F, 0});
    add("toes.r", 15, {0, -0.06F, 0.19F});
    return rig;
}

Scene::AnimationSetupPlan RunQuickSetup(const Scene::Skeleton3DComponent& rig,std::string_view name,
                                    Scene::AnimationSetupAction action) {
    Plugins::PluginServiceRegistry services;
    if (!services.Register(AE_SERVICE_GRAPH,PluginRuntime::GraphServiceTable(),AE_CAPABILITY_RUNTIME_GRAPH)) {
        ADD_FAILURE() << "Cannot register graph service"; return {};
    }
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry,&services);
    const auto loaded=host.Load(AE_MOTIONRIG_LIBRARY_PATH);
    if (!loaded.IsLoaded()) { ADD_FAILURE() << loaded.message; return {}; }
    const auto type=Scene::AnimationExternalNodes().Find(name);
    if (!type) { ADD_FAILURE() << name; return {}; }
    return PlanExternalQuickSetup(rig,*type,action);
}
const Scene::AnimationExternalParameter* Field(const Scene::AnimationSetupPlan& plan, const char* name) {
    const auto item = std::ranges::find_if(plan.values, [name](const auto& v) { return v.name == name; });
    return item == plan.values.end() ? nullptr : &*item;
}

TEST(MotionRigQuickSetup, MapsStanceWithoutRenamingBonesOrEditingTheLookTarget) {
    auto rig = Example();
    const auto original = rig;
    const auto plan = RunQuickSetup(rig, "motionrig.planted_turn", Scene::AnimationSetupAction::Stance);
    ASSERT_NE(Field(plan, "pelvis"), nullptr);
    EXPECT_EQ(Field(plan, "pelvis")->text, "hips");
    ASSERT_NE(Field(plan, "foot_r"), nullptr);
    EXPECT_EQ(Field(plan, "foot_r")->text, "foot.r");
    ASSERT_NE(Field(plan, "up_y"), nullptr);
    EXPECT_NEAR(Field(plan, "up_y")->value, 1.0F, 1e-5F);
    ASSERT_NE(Field(plan, "forward_z"), nullptr);
    EXPECT_NEAR(Field(plan, "forward_z")->value, 1.0F, 1e-5F);
    EXPECT_EQ(Field(plan, "target_bone"), nullptr);
    EXPECT_EQ(rig, original);
}

TEST(MotionRigQuickSetup, ArticulatedWristIsAllowedButATwistHelperIsNotSkipped) {
    auto rig = Example();
    const auto valid = RunQuickSetup(rig, "motionrig.hand_anchor", Scene::AnimationSetupAction::Left);
    ASSERT_NE(Field(valid, "hand"), nullptr);
    EXPECT_EQ(Field(valid, "hand")->text, "wrist.l");
    ASSERT_NE(Field(valid, "anchor"), nullptr);
    EXPECT_EQ(Field(valid, "anchor")->text, "head");
    rig.bones[7].name = "arm_twist_helper";
    EXPECT_TRUE(RunQuickSetup(rig, "motionrig.hand_anchor", Scene::AnimationSetupAction::Left).values.empty());
}

TEST(MotionRigQuickSetup, KeepsHeadAimAxisManualWhenToeDirectionsDisagree) {
    auto rig = Example();
    rig.bones[16].localPosition.z *= -1.0F;
    const auto stance = RunQuickSetup(rig, "motionrig.planted_turn", Scene::AnimationSetupAction::Stance);
    EXPECT_TRUE(stance.values.empty());
    const auto arm = RunQuickSetup(rig, "motionrig.hand_anchor", Scene::AnimationSetupAction::Left);
    ASSERT_NE(Field(arm, "anchor"), nullptr);
    EXPECT_EQ(Field(arm, "aim_z"), nullptr);
}

} // namespace
} // namespace AE::Editor

#endif // AE_MOTIONRIG_LIBRARY_PATH
