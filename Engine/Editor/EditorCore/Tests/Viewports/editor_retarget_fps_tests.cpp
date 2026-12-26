// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <gtest/gtest.h>

#include "editor_retarget_plan.h"
#include "retarget_test_rig.h"
#include "Support/test_scratch.h"

namespace AE::Editor {
TEST(RetargetPlanTest, FullBodyFpsUsesItsOwnReferenceAndLeavesAnimationListAlone) {
    const auto dir = Tests::MakeTestCaseDirectory("fps_profile");
    const auto model = dir / "hero.amodel";
    const std::vector<std::filesystem::path> animations{dir / "walk.acast"};
    const Retarget::TestRig::TPoseRig rig;
    ASSERT_TRUE(Asset::SaveMeshAsset(Retarget::TestRig::MakeMesh(rig), model));
    ASSERT_TRUE(Asset::SaveAnimationClipAsset(Retarget::TestRig::MakeClip(rig, "walk"), animations[0]));
    auto full = PlanRetarget(model, animations, {}, {}, true);
    ASSERT_TRUE(full.modelReadable) << full.modelError;
    EXPECT_TRUE(full.fullBodyFps);
    EXPECT_EQ(full.joints.size(), 158U);
    EXPECT_TRUE(full.animations.empty());
    EXPECT_GT(full.bonesToAdd, 50U);
    const auto original = PlanRetarget(model, animations);
    EXPECT_FALSE(original.fullBodyFps);
    EXPECT_FALSE(original.animations.empty());
    EXPECT_EQ(original.joints.size(), Retarget::GetHumanoidReference().skeleton.bones.size());
}
} // namespace AE::Editor
