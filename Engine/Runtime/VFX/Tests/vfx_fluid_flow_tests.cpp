// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_fluid_flow.h"
#include "vfx_instance.h"
#include <gtest/gtest.h>
#include <array>
#include <cmath>

namespace AE::VFX::Tests {
namespace {
constexpr float dt=1.0F/30.0F;
const Math::Aabb bounds{{-2,-2,-2},{2,2,2}};
TEST(VfxFluidFlowTest, BoundedPersistentHeatAndVelocityAreDeterministic) {
    VfxFluidFlow a,b; VfxFluidControls c; c.wind={1.8F,0,0};c.turbulence=0.2F;
    const std::array<VfxFluidSource,1> sources{{{{0.1F,0.1F,0.1F},{0.8F,0.3F,0},1.0F}}};
    for(int i=0;i<30;++i){a.Step(dt,bounds,2,c,sources,{});b.Step(dt,bounds,2,c,sources,{});}
    EXPECT_EQ(a.CellCount(),1728U);
    EXPECT_GT(a.SampleHeat({0.1F,0.1F,0.1F}),0.01F);
    for(int i=0;i<12;++i){a.Step(dt,bounds,2,c,{},{});b.Step(dt,bounds,2,c,{},{});}
    const Math::Vector3 p{0.5F,0.1F,0.1F};
    EXPECT_GT(a.SampleHeat(p),0.001F); // heat advects beyond the source after emission stops
    EXPECT_FLOAT_EQ(a.SampleHeat(p),b.SampleHeat(p));
    const auto va=a.SampleVelocity(p,{}),vb=b.SampleVelocity(p,{});
    EXPECT_TRUE(Math::IsFinite(va)); EXPECT_FLOAT_EQ(va.x,vb.x);EXPECT_FLOAT_EQ(va.y,vb.y);EXPECT_FLOAT_EQ(va.z,vb.z);
    EXPECT_LE(Math::Length(va),20.01F);
    a.Step(dt,bounds,1,c,{},{}); EXPECT_EQ(a.CellCount(),512U);
    a.Step(dt,bounds,0,c,{},{}); EXPECT_EQ(a.CellCount(),0U);
}
TEST(VfxFluidFlowTest, SolidVoxelAndMovingBoundaryInfluenceAreLocalAndExpire) {
    VfxFluidFlow still,moving; VfxFluidControls c;c.buoyancy=0;c.turbulence=0;c.wakeStrength=6;
    VfxColliderVolume col{}; col.kind=VfxColliderShapeKind::Box; col.halfExtents={0.4F,0.5F,0.5F};
    auto mover=col;mover.velocity={3,0,0};
    for(int i=0;i<12;++i){still.Step(dt,bounds,2,c,{},std::span<const VfxColliderVolume>(&col,1));moving.Step(dt,bounds,2,c,{},std::span<const VfxColliderVolume>(&mover,1));}
    EXPECT_TRUE(still.IsSolidAt({0,0,0})); EXPECT_TRUE(moving.IsSolidAt({0,0,0}));
    EXPECT_FALSE(moving.IsSolidAt({1.5F,0,0}));
    const Math::Vector3 near{0.75F,0,0};
    EXPECT_GT(moving.SampleVelocity(near,{}).x,still.SampleVelocity(near,{}).x+0.05F);
    moving.Step(dt,bounds,2,c,{},{});
    EXPECT_GT(moving.SampleVelocity(near,{}).x,0.01F);
    EXPECT_FALSE(moving.IsSolidAt({0,0,0}));
    const Math::Aabb far{{98,-2,-2},{102,2,2}};
    moving.Step(dt,far,2,c,{},{});
    EXPECT_FLOAT_EQ(moving.SampleVelocity({100,0,0},{}).x,0.F);
    EXPECT_FLOAT_EQ(moving.SampleHeat({100,0,0}),0.F);
}
} // namespace
} // namespace AE::VFX::Tests
