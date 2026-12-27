// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_arc_geometry.h"
#include <gtest/gtest.h>
#include <cmath>
namespace AE::Render::Tests {
TEST(VfxArcGeometryTest, ClosedSeamAndFeatherAreContinuous) {
    VfxArcGeometryDesc d;d.axis={0,0,1};d.center={2,1,-3};d.segments=24;d.noise=0.8F;
    std::vector<VfxSpriteFallbackVertex> v;AppendVfxArcGeometry(d,v);ASSERT_EQ(v.size(),24U*24U);
    const auto& first=v[1];const auto& last=v[23U*24U+2U];
    EXPECT_FLOAT_EQ(first.position.x,last.position.x);EXPECT_FLOAT_EQ(first.position.y,last.position.y);EXPECT_FLOAT_EQ(first.position.z,last.position.z);
    EXPECT_FLOAT_EQ(first.alpha,last.alpha);EXPECT_FLOAT_EQ(v[0].alpha,0.F);EXPECT_GT(first.alpha,0.1F);
    for(const auto& p:v){EXPECT_TRUE(Math::IsFinite(p.position));EXPECT_FLOAT_EQ(p.position.z,-3.F);EXPECT_GE(p.alpha,0.F);EXPECT_LE(p.alpha,1.F);}
}
TEST(VfxArcGeometryTest, PartialArcFadesEndsAndRejectsInvalidGeometry) {
    VfxArcGeometryDesc d;d.segments=48;d.arcDegrees=180.F;
    std::vector<VfxSpriteFallbackVertex> v;AppendVfxArcGeometry(d,v);ASSERT_EQ(v.size(),24U*24U);
    EXPECT_FLOAT_EQ(v[1].alpha,0.F);EXPECT_NEAR(v[23U*24U+2U].alpha,0.F,1e-5F);EXPECT_GT(v[12U*24U+1U].alpha,0.1F);
    v.clear();d.radius=0;AppendVfxArcGeometry(d,v);EXPECT_TRUE(v.empty());
}

TEST(VfxArcGeometryTest, BeamHasCorrectLengthFeatheredEndsAndBoundedCrossStrips) {
    VfxArcGeometryDesc d;d.center={2.F,3.F,4.F};d.axis={1.F,0.F,0.F};
    d.radius=6.F;d.width=0.7F;d.segments=24;d.noise=0.9F;d.noisePhase=1.2F;
    std::vector<VfxSpriteFallbackVertex> vertices;
    AppendVfxBeamGeometry(d,vertices);
    ASSERT_EQ(vertices.size(),24U*24U*3U);
    float low=100.F,high=-100.F,alpha=0.F;
    for (const auto& v:vertices) {
        EXPECT_TRUE(Math::IsFinite(v.position));
        low=std::min(low,v.position.x);high=std::max(high,v.position.x);alpha=std::max(alpha,v.alpha);
        EXPECT_GE(v.alpha,0.F);EXPECT_LE(v.alpha,1.F);
        if (std::abs(v.position.x-2.F)<1e-4F || std::abs(v.position.x-8.F)<1e-4F) EXPECT_NEAR(v.alpha,0.F,1e-4F);
    }
    EXPECT_NEAR(low,2.F,1e-4F);EXPECT_NEAR(high,8.F,1e-4F);EXPECT_GT(alpha,0.3F);
    const auto first=vertices;vertices.clear();AppendVfxBeamGeometry(d,vertices);
    ASSERT_EQ(first.size(),vertices.size());
    for(std::size_t i=0;i<first.size();++i)EXPECT_EQ(first[i].position,vertices[i].position);
    vertices.clear();d.axis={0,0,0};AppendVfxBeamGeometry(d,vertices);EXPECT_TRUE(vertices.empty());
    d.axis={1,0,0};d.radius=-1;AppendVfxBeamGeometry(d,vertices);EXPECT_TRUE(vertices.empty());
}
} // namespace AE::Render::Tests
