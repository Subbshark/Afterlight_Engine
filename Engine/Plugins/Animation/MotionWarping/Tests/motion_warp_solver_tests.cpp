// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motion_warp_solver.h"

#include <array>
#include <cmath>
#include <gtest/gtest.h>

namespace AE::MotionWarping {
namespace {
struct Rig {
    Settings config;
    State state;
    float x{}, z{}, yaw{}, targetX{}, targetZ{-1}, targetYaw{};
    double time{};
    AeGraphWarpOutput tick(double dt = 1.0/60.0, bool collision = false) {
        const auto raw = [](double t) { return -static_cast<float>(t); };
        const double next = time + dt;
        const AeGraphWarpStep in{time,next,static_cast<float>(dt),{0,raw(time)},{0,raw(next)},
            {0,raw(config.window.endSeconds)},{x,z},{targetX,targetZ},yaw,targetYaw,yaw,1,17,1};
        const auto out = Step(config,state,in);
        if (out.status == AE_GRAPH_WARP_MOVING && !collision) {
            x += out.moveXZ[0]; z += out.moveXZ[1]; yaw = out.yaw;
        } else if (out.status == AE_GRAPH_WARP_WAITING && !collision) {
            z -= static_cast<float>(dt);
        }
        time = next;
        return out;
    }
};
} // namespace

TEST(MotionWarping, OneClipHitsThreeDifferentMarkersAcrossThreePhysicsRates) {
    for (const auto& target : std::array{std::array{0.F,-0.92F,0.F}, std::array{0.37F,-1.05F,0.F},
                                         std::array{-0.28F,-1.15F,-0.56F}}) {
        for (const double dt : {1.0/30.0, 1.0/60.0, 1.0/120.0}) {
            Rig rig;
            rig.targetX = target[0]; rig.targetZ = target[1]; rig.targetYaw = target[2];
            for (int i = 0; i < static_cast<int>(1.1/dt); ++i) {
                const auto step = rig.tick(dt);
                EXPECT_LE(std::hypot(step.moveXZ[0], step.moveXZ[1]), dt * 3.0);
            }
            EXPECT_EQ(rig.state.status, AE_GRAPH_WARP_ALIGNED);
            EXPECT_NEAR(rig.x, target[0], 0.0001);
            EXPECT_NEAR(rig.z, target[1], 0.0001);
            EXPECT_NEAR(rig.yaw, target[2], 0.0001);
        }
    }
}

TEST(MotionWarping, MovementMustBeObservedThroughTheControllerBeforeReportingAligned) {
    Rig rig;
    rig.targetX = 0.28F;
    while (!rig.state.verifying)
        ASSERT_LT(rig.tick().status, AE_GRAPH_WARP_BLOCKED);
    EXPECT_EQ(rig.state.status, AE_GRAPH_WARP_MOVING);
    rig.x += 0.04F;
    EXPECT_EQ(rig.tick().status, AE_GRAPH_WARP_BLOCKED);
    EXPECT_EQ(rig.tick().status, AE_GRAPH_WARP_BLOCKED);
}

TEST(MotionWarping, BlockedMotionIsNotCompensatedWithMoreTravelOrRetriedMidClip) {
    Rig rig;
    while (rig.z > -0.34F) rig.tick();
    bool blocked = false;
    for (int step = 0; step < 24; ++step) {
        const auto out = rig.tick(1.0/60.0,true);
        if (out.status == AE_GRAPH_WARP_BLOCKED) {
            blocked = true;
            EXPECT_FLOAT_EQ(out.moveXZ[0],0);
            EXPECT_FLOAT_EQ(out.moveXZ[1],0);
        }
    }
    EXPECT_TRUE(blocked);
    EXPECT_EQ(rig.tick().status,AE_GRAPH_WARP_BLOCKED);
}

TEST(MotionWarping, UnreachableMarkerAndSeekingIntoWindowDoNotMoveTheCharacter) {
    Rig far;
    far.targetX = 4;
    while (far.time < far.config.window.startSeconds) far.tick();
    EXPECT_EQ(far.state.status,AE_GRAPH_WARP_OUT_OF_RANGE);
    const auto motion = far.tick();
    EXPECT_FLOAT_EQ(motion.moveXZ[0],0);
    EXPECT_FLOAT_EQ(motion.moveXZ[1],0);
    Rig seek;
    seek.time = 0.5;
    EXPECT_EQ(seek.tick().status,AE_GRAPH_WARP_UNAVAILABLE);
}

TEST(MotionWarping, MovingTheMarkerMidWarpAbortsAndShortestYawWorksAcrossTheSeam) {
    Rig move;
    while (!move.state.active) move.tick();
    move.targetX += 0.04F;
    EXPECT_EQ(move.tick().status,AE_GRAPH_WARP_BLOCKED);

    Rig seam;
    seam.config.maxTranslation = 3;
    seam.yaw = 3.10F;
    seam.targetYaw = -3.10F;
    while (!seam.state.active) seam.tick();
    EXPECT_LT(std::abs(seam.state.yawDelta),0.09F);
    EXPECT_GT(seam.state.yawDelta,0.08F);
}
TEST(MotionWarping, MovingAMarkerAfterArrivalRevokesTheInteractionGate) {
    Rig rig;
    for (int i = 0; i < 65; ++i) rig.tick();
    ASSERT_EQ(rig.state.status, AE_GRAPH_WARP_ALIGNED);
    rig.targetZ -= .20F;
    EXPECT_EQ(rig.tick().status, AE_GRAPH_WARP_BLOCKED);
    EXPECT_EQ(rig.tick().status, AE_GRAPH_WARP_BLOCKED);
}
} // namespace AE::MotionWarping
