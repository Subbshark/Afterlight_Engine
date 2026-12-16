// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motion_warp_nodes.h"

#include <gtest/gtest.h>

namespace AE::MotionWarping::Nodes {
namespace {
TEST(MotionWarpingNodeTest, PreservesSerializedTypesAndDistinctPolicies) {
    const auto align = MakeGroundWarpNode();
    const auto traversal = MakeAdaptiveTraversalNode(align);

    EXPECT_STREQ(align.typeName, "motionwarping.align");
    EXPECT_STREQ(traversal.typeName, "motionwarping.low_vault");
    EXPECT_EQ(align.structSize, sizeof(AeGraphNodeType));
    EXPECT_EQ(traversal.structSize, sizeof(AeGraphNodeType));
    EXPECT_EQ(align.sceneTargetKind, AE_GRAPH_SCENE_TARGET_TRANSFORM);
    EXPECT_EQ(traversal.sceneTargetKind, AE_GRAPH_SCENE_TARGET_NONE);
    EXPECT_NE(align.rootWarpWindow, nullptr);
    EXPECT_NE(align.stepRootWarp, nullptr);
    EXPECT_EQ(align.planCharacterRoute, nullptr);
    EXPECT_EQ(traversal.rootWarpWindow, nullptr);
    EXPECT_EQ(traversal.stepRootWarp, nullptr);
    EXPECT_NE(traversal.planCharacterRoute, nullptr);
    EXPECT_NE(traversal.fitRootRoute, nullptr);
    EXPECT_NE(traversal.contactWindow, nullptr);
    EXPECT_NE(traversal.routeOverlay, nullptr);
    EXPECT_NE(align.describe, traversal.describe);

    EXPECT_NE(align.create, nullptr);
    EXPECT_EQ(traversal.create, align.create);
    EXPECT_EQ(traversal.clone, align.clone);
    EXPECT_EQ(traversal.destroy, align.destroy);
    EXPECT_EQ(traversal.validate, align.validate);
    EXPECT_EQ(traversal.step, align.step);
}
} // namespace
} // namespace AE::MotionWarping::Nodes
