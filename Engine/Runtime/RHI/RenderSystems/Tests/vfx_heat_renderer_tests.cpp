// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include <gtest/gtest.h>
#include <limits>
#include "vfx_heat_renderer.h"

namespace AE::Render {
namespace {
TEST(VfxHeatRendererTest, BoundedFeatherInputsAndVisibleQuadPreparation) {
    VfxSpriteFrameContext frame;
    frame.cameraPosition={0.0F,0.0F,2.0F};
    const VfxHeatInstance valid{{0.0F,0.0F,0.0F},0.4F,8.0F,2.0F,1.2F,0.75F,0.25F};
    auto invalid=valid;
    invalid.intensity=0.0F;
    auto offscreen=valid;
    offscreen.position.x=10.0F;
    auto nan=valid;
    nan.radius=std::numeric_limits<float>::quiet_NaN();
    const std::array<VfxHeatInstance,4> source{offscreen,invalid,nan,valid};
    const auto vertices=BuildVfxHeatVertices(source,frame,1U,0.5F);
    ASSERT_EQ(vertices.size(),6U);
    EXPECT_FLOAT_EQ(vertices[0].position.x,-0.4F);
    EXPECT_FLOAT_EQ(vertices[0].position.y,-0.4F);
    EXPECT_FLOAT_EQ(vertices[0].red,4.0F);
    EXPECT_FLOAT_EQ(vertices[0].green,2.0F);
    EXPECT_FLOAT_EQ(vertices[0].blue,1.2F);
    EXPECT_FLOAT_EQ(vertices[0].alpha,0.75F);
    EXPECT_FLOAT_EQ(vertices[0].frame,0.25F);
    EXPECT_TRUE(BuildVfxHeatVertices(source,frame,0U,0.5F).empty());
    EXPECT_TRUE(BuildVfxHeatVertices(source,frame,1U,0.0F).empty());
    const std::vector<VfxHeatInstance> many(300U,valid);
    EXPECT_EQ(BuildVfxHeatVertices(many,frame,32U,1.0F).size(),192U);
    EXPECT_EQ(BuildVfxHeatVertices(many,frame,9999U,1.0F).size(),kMaximumVfxHeatCandidatesPerFrame*6U);
}
} // namespace
} // namespace AE::Render
