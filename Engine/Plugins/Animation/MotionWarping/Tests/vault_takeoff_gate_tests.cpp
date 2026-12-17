// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "character_route_solver.h"
#include <cmath>
#include <limits>
#include <gtest/gtest.h>

namespace AE::MotionWarping {
namespace {
struct RouteFixture {
    float travel=.08F;
    bool mantle=false, staticObstacle=true;
    int landingChecks=0;
    AeGraphRouteWorld world{
        sizeof(AeGraphRouteWorld),this,
        [](const void*,const float[3])->int32_t {return 0;},
        [](const void* context,const float center[3],const float step[3],float,
           AeGraphRouteHit* out)->int32_t {
            auto& x=*const_cast<RouteFixture*>(static_cast<const RouteFixture*>(context));
            if (step[1]<0.F) {
                ++x.landingChecks;
                *out={x.mantle?7u:8u,{center[0],center[1],center[2]},{0,1,0},center[1]-(x.mantle?2.10F:.90F)-.008F};
            } else {
                *out={7,{center[0],center[1],center[2]-x.travel},{0,0,1},x.travel};
            }
            return 1;
        },
        [](const void* context,uint64_t,float lo[3],float hi[3])->int32_t {
            const auto& x=*static_cast<const RouteFixture*>(context);
            if (!x.staticObstacle) return 0;
            lo[0]=-1; lo[1]=0; lo[2]=x.mantle?-1.8F:-.60F;
            hi[0]=1; hi[1]=x.mantle?1.2F:.60F; hi[2]=-.36F;
            return 1;
        },
        [](const void*,uint64_t,const float[3],const float[3])->int32_t {return 1;}
    };
    AeGraphCharacterRouteRequest request{sizeof(AeGraphCharacterRouteRequest),&world,{0,.90F,0},
        {.28F,.9F,.28F},{0,0,-1},1};
    AeGraphCharacterRoute Run(float gap=.10F) {
        CharacterRouteSettings s; s.vaultTakeoffGap=gap; return PlanCharacterRoute(request,s);
    }
};
TEST(VaultTakeoffGate, LongProbeDoesNotStartMotionWarpOrCheckLanding) {
    RouteFixture f; f.travel=.65F;
    auto result=f.Run();
    EXPECT_EQ(result.result,AE_GRAPH_ROUTE_OUTSIDE_REACH);
    EXPECT_NE(result.flags&AE_GRAPH_ROUTE_OBSTACLE,0u);
    EXPECT_EQ(result.flags&AE_GRAPH_ROUTE_LANDING,0u);
    EXPECT_EQ(f.landingChecks,0);
}
TEST(VaultTakeoffGate, CloseCapsuleCanReachPastTheBarrier) {
    RouteFixture f;
    for (float distance : {0.F,.08F,.10F}) {
        f.travel=distance;
        const auto route=f.Run();
        EXPECT_EQ(route.result,AE_GRAPH_ROUTE_ACCEPTED);
        EXPECT_EQ(route.support,8u);
    }
    EXPECT_EQ(f.landingChecks,3);
}
TEST(VaultTakeoffGate, TooFarAndInvalidDistancesAreRejected) {
    RouteFixture f;
    for (float distance : {.101F,-.01F,std::numeric_limits<float>::quiet_NaN()}) {
        f.travel=distance; EXPECT_EQ(f.Run().result,AE_GRAPH_ROUTE_OUTSIDE_REACH);
    }
    EXPECT_EQ(f.landingChecks,0);
}
TEST(VaultTakeoffGate, DoesNotApplyVaultGapToMantle) {
    RouteFixture f; f.travel=.38F; f.mantle=true;
    auto result=f.Run();
    EXPECT_NE(result.flags&AE_GRAPH_ROUTE_MANTLE,0u);
    EXPECT_EQ(f.landingChecks,1);
}
}
}
