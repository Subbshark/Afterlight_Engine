// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "posedrive_trajectory.h"

#include <cmath>
#include <limits>

#include <gtest/gtest.h>

namespace AE::PoseDrive {
namespace {

TEST(PoseDriveTrajectory, FutureVelocityAcceleratesAndBrakesWithThePath) {
    TrajectoryInput input;
    input.halflifeSeconds = .25F;
    input.desiredVelocity = {-2.F, 4.F};
    EXPECT_FLOAT_EQ(PredictTrajectory(input, 0.F).velocity.z, 0.F);
    EXPECT_FLOAT_EQ(PredictTrajectory(input, .25F).velocity.x, -1.F);
    EXPECT_FLOAT_EQ(PredictTrajectory(input, .25F).velocity.z, 2.F);
    input.currentVelocity = input.desiredVelocity;
    input.desiredVelocity = {};
    EXPECT_FLOAT_EQ(PredictTrajectory(input, .5F).velocity.z, 1.F);
}

TEST(PoseDriveTrajectory, ASteadyVelocityIsAStraightLine) {
    TrajectoryInput input;
    input.currentVelocity = {0.0F, 2.0F};
    input.desiredVelocity = {0.0F, 2.0F};
    const TrajectoryPoint point = PredictTrajectory(input, 1.5F);
    EXPECT_NEAR(point.position.x, 0.0F, 1.0e-5F);
    EXPECT_NEAR(point.position.z, 3.0F, 1.0e-5F);
    EXPECT_NEAR(point.facing.z, 1.0F, 1.0e-5F);
}

TEST(PoseDriveTrajectory, AVelocityClosesOnTheWantedOneByHalfEveryHalflife) {
    TrajectoryInput input;
    input.currentVelocity = {0.0F, 0.0F};
    input.desiredVelocity = {0.0F, 4.0F};
    input.halflifeSeconds = 0.5F;
    // Distance: v*t - (v - 0)*(1 - 2^(-t/h)) / rate with rate = ln2 / h.
    const float rate = std::log(2.0F) / 0.5F;
    const float expected = 4.0F * 1.0F - 4.0F * (1.0F - std::exp(-rate)) / rate;
    EXPECT_NEAR(PredictTrajectory(input, 1.0F).position.z, expected, 1.0e-4F);
    // And it is the integral of the velocity: a small step agrees with the difference.
    const float step = 1.0e-3F;
    const float travelled = PredictTrajectory(input, 0.5F + step).position.z - PredictTrajectory(input, 0.5F).position.z;
    const float velocityAtHalflife = 4.0F * 0.5F;   // half of the way from 0 to 4
    EXPECT_NEAR(travelled / step, velocityAtHalflife, 1.0e-2F);
}

TEST(PoseDriveTrajectory, ZeroHalflifeIsTheWantedVelocityAtOnce) {
    TrajectoryInput input;
    input.currentVelocity = {1.0F, 0.0F};
    input.desiredVelocity = {0.0F, 3.0F};
    input.halflifeSeconds = 0.0F;
    const TrajectoryPoint point = PredictTrajectory(input, 2.0F);
    EXPECT_NEAR(point.position.x, 0.0F, 1.0e-5F);
    EXPECT_NEAR(point.position.z, 6.0F, 1.0e-5F);
}

TEST(PoseDriveTrajectory, ThePastIsTheCurrentVelocityBackwards) {
    TrajectoryInput input;
    input.currentVelocity = {1.0F, 2.0F};
    input.desiredVelocity = {5.0F, 5.0F};
    const TrajectoryPoint point = PredictTrajectory(input, -0.5F);
    EXPECT_NEAR(point.position.x, -0.5F, 1.0e-6F);
    EXPECT_NEAR(point.position.z, -1.0F, 1.0e-6F);
}

TEST(PoseDriveTrajectory, TheFacingTurnsTowardTheWantedFacingOrTheVelocity) {
    TrajectoryInput input;
    input.desiredVelocity = {1.0F, 0.0F};   // to the side
    input.halflifeSeconds = 0.0F;
    TrajectoryPoint point = PredictTrajectory(input, 1.0F);
    EXPECT_NEAR(point.facing.x, 1.0F, 1.0e-5F) << "with no facing asked, toward the velocity";
    EXPECT_NEAR(point.facing.z, 0.0F, 1.0e-5F);

    input.desiredFacing = {-3.0F, 0.0F};   // any length
    point = PredictTrajectory(input, 1.0F);
    EXPECT_NEAR(point.facing.x, -1.0F, 1.0e-5F);

    input.halflifeSeconds = 1.0F;   // half of the quarter turn after one halflife
    input.desiredFacing = {1.0F, 0.0F};
    point = PredictTrajectory(input, 1.0F);
    const float halfTurn = std::atan2(1.0F, 0.0F) * 0.5F;
    EXPECT_NEAR(point.facing.x, std::sin(halfTurn), 1.0e-5F);
    EXPECT_NEAR(point.facing.z, std::cos(halfTurn), 1.0e-5F);
}

TEST(PoseDriveTrajectory, NothingWantedKeepsTheCharacterFacingOn) {
    const TrajectoryPoint point = PredictTrajectory(TrajectoryInput{}, 1.0F);
    EXPECT_NEAR(point.position.x, 0.0F, 1.0e-6F);
    EXPECT_NEAR(point.position.z, 0.0F, 1.0e-6F);
    EXPECT_NEAR(point.facing.z, 1.0F, 1.0e-6F);
}

TEST(PoseDriveTrajectory, NonFiniteInputIsACharacterStandingStill) {
    TrajectoryInput input;
    input.desiredVelocity = {std::numeric_limits<float>::quiet_NaN(), 1.0F};
    const TrajectoryPoint point = PredictTrajectory(input, 1.0F);
    EXPECT_EQ(point.position.x, 0.0F);
    EXPECT_EQ(point.position.z, 0.0F);
    EXPECT_EQ(point.facing.z, 1.0F);
    EXPECT_EQ(PredictTrajectory(TrajectoryInput{}, std::numeric_limits<float>::infinity()).position.z, 0.0F);
}

TEST(PoseDrivePath, TheVelocityPointsAtTheTargetInTheCharactersFrame) {
    PathInput input;
    input.position = {1.0F, 1.0F};
    input.target = {1.0F, 11.0F};
    input.speed = 2.0F;
    PlanarVector velocity = PathVelocity(input);
    EXPECT_NEAR(velocity.x, 0.0F, 1.0e-5F);
    EXPECT_NEAR(velocity.z, 2.0F, 1.0e-5F);

    input.headingRadians = 1.57079633F;   // facing +X: a target along +Z is on its left (-X side)
    velocity = PathVelocity(input);
    EXPECT_NEAR(velocity.x, -2.0F, 1.0e-4F);
    EXPECT_NEAR(velocity.z, 0.0F, 1.0e-4F);

    input.target = {11.0F, 1.0F};   // along +X is straight ahead
    velocity = PathVelocity(input);
    EXPECT_NEAR(velocity.x, 0.0F, 1.0e-4F);
    EXPECT_NEAR(velocity.z, 2.0F, 1.0e-4F);
}

TEST(PoseDrivePath, TheCharacterSlowsToArriveAndStopsThere) {
    PathInput input;
    input.target = {0.0F, 0.25F};
    input.speed = 2.0F;
    input.arrivalRadius = 0.5F;
    input.stopRadius = 0.05F;
    EXPECT_NEAR(PathVelocity(input).z, 1.0F, 1.0e-5F) << "half way into the radius, half the speed";
    input.target = {0.0F, 0.04F};
    EXPECT_EQ(PathVelocity(input).z, 0.0F) << "inside the stop radius";
    input.target = {0.0F, 0.25F};
    input.arrivalRadius = 0.0F;
    EXPECT_NEAR(PathVelocity(input).z, 2.0F, 1.0e-5F) << "no radius, full speed until the stop";
    input.speed = 0.0F;
    EXPECT_EQ(PathVelocity(input).z, 0.0F);
}

TEST(PoseDrivePath, NonFiniteInputIsStandingStill) {
    PathInput input;
    input.target = {std::numeric_limits<float>::infinity(), 0.0F};
    EXPECT_EQ(PathVelocity(input).x, 0.0F);
    EXPECT_EQ(PathVelocity(input).z, 0.0F);
}

} // namespace
} // namespace AE::PoseDrive
