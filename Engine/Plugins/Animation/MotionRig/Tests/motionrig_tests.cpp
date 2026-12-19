// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <numbers>
#include <thread>

namespace AE::MotionRig {
namespace {
using Matrix = std::array<std::array<double, 4>, 4>;
Matrix MatrixOf(const AeBoneTransform &t) {
    const double x = t.rotation[0], y = t.rotation[1], z = t.rotation[2], w = t.rotation[3];
    Matrix m{{{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), t.position[0]},
              {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), t.position[1]},
              {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), t.position[2]},
              {0, 0, 0, 1}}};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m[i][j] *= t.scale[j];
    return m;
}
Matrix Product(const Matrix &a, const Matrix &b) {
    Matrix out{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k)
                out[i][j] += a[i][k] * b[k][j];
    return out;
}
struct Rig {
    std::array<AeGraphPoseBone, 5> bones{{{"upperarm_l", -1}, {"lowerarm_l", 0}, {"hand_l", 1},
                                         {"head", -1}, {"chest", -1}}};
    std::array<AeBoneTransform, 5> local{{{{0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}},
                                          {{1, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}},
                                          {{1, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}},
                                          {{0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}},
                                          {{0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}}}};
    ArmSettings settings;
    Rig() {
        settings.target[0] = 1;
        settings.target[1] = 1;
        settings.target[2] = 0;
        settings.pole[0] = 0;
        settings.pole[1] = 1;
    }
    SolveStatus Solve(ElbowClearanceState *state = nullptr, float dt = 0) {
        AeGraphPose p{sizeof(p), static_cast<uint32_t>(bones.size()), bones.data(), local.data()};
        return ApplyArm(p, settings, state, dt);
    }
    Matrix Elbow() const { return Product(MatrixOf(local[0]), MatrixOf(local[1])); }
    Matrix Hand() const { return Product(Product(MatrixOf(local[0]), MatrixOf(local[1])), MatrixOf(local[2])); }
    void ExpectTarget(double x, double y, double z) const {
        const auto hand = Hand();
        EXPECT_NEAR(hand[0][3], x, 1e-4);
        EXPECT_NEAR(hand[1][3], y, 1e-4);
        EXPECT_NEAR(hand[2][3], z, 1e-4);
    }
};
double ForearmDistance(const Rig &rig, const std::array<double, 3> &center) {
    const Matrix elbow = rig.Elbow(), hand = rig.Hand();
    double dot = 0, length2 = 0;
    for (int i = 0; i < 3; ++i) {
        dot += (center[i] - elbow[i][3]) * (hand[i][3] - elbow[i][3]);
        length2 += std::pow(hand[i][3] - elbow[i][3], 2);
    }
    const double t = std::clamp(dot / length2, 0.0, 1.0);
    double distance2 = 0;
    for (int i = 0; i < 3; ++i)
        distance2 += std::pow(center[i] - elbow[i][3] - t * (hand[i][3] - elbow[i][3]), 2);
    return std::sqrt(distance2);
}

struct ReachAssistRig {
    enum Bone { Pelvis, Chest, Neck, Head, Clavicle, Upper, Lower, Hand, FreeHand, Foot, Count };
    std::array<AeGraphPoseBone, Count> bones{{
        {"AE_Hips_CE", -1}, {"AE_Spine5_CE", Pelvis}, {"AE_Neck2_CE", Chest}, {"AE_Head_CE", Neck},
        {"AE_Clavicle_LE", Chest}, {"AE_UpperArm_LE", Clavicle}, {"AE_ForeArm_LE", Upper},
        {"AE_Hand_LE", Lower}, {"AE_Hand_RE", Chest}, {"AE_Foot_LE", Pelvis}}};
    std::array<AeBoneTransform, Count> local{{
        {{0, 1, 0}, {0, 0, 0, 1}, {1, 1, 1}}, {{0, .40F, 0}, {0, 0, 0, 1}, {1, 1, 1}},
        {{0, .15F, 0}, {0, 0, 0, 1}, {1, 1, 1}}, {{0, .15F, 0}, {0, 0, 0, 1}, {1, 1, 1}},
        {{.08F, .05F, 0}, {0, 0, 0, 1}, {1, 1, 1}}, {{.15F, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}},
        {{.29F, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}}, {{.27F, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}},
        {{-.43F, -.42F, 0}, {0, 0, 0, 1}, {1, 1, 1}}, {{.14F, -1, 0}, {0, 0, 0, 1}, {1, 1, 1}}}};
    ArmSettings settings;
    ShoulderAssistReport report;
    ReachAssistRig() {
        settings.hand = "AE_Hand_LE";
        settings.headAim = true;
        settings.shoulderAssist = true;
    }
    void Angle(Bone bone, unsigned axis, float radians) {
        local[bone].rotation[axis] = std::sin(radians / 2);
        local[bone].rotation[3] = std::cos(radians / 2);
    }
    SolveStatus Solve() {
        AeGraphPose pose{sizeof(pose), Count, bones.data(), local.data()};
        return ApplyArm(pose, settings, nullptr, 1.0F / 60, &report);
    }
    Matrix World(int index) const {
        const auto localTransform = MatrixOf(local[index]);
        const int parent = bones[index].parent;
        return parent < 0 ? localTransform : Product(World(parent), localTransform);
    }
    double Distance(int a, int b) const {
        const auto x = World(a), y = World(b);
        return std::hypot(x[0][3] - y[0][3], x[1][3] - y[1][3], x[2][3] - y[2][3]);
    }
    void ExpectOnRay() const {
        const auto ray = World(Head), wrist = World(Hand);
        double along = 0;
        for (int i = 0; i < 3; ++i) along += (wrist[i][3] - ray[i][3]) * ray[i][2];
        EXPECT_GE(along, 0);
        for (int i = 0; i < 3; ++i) EXPECT_NEAR(wrist[i][3], ray[i][3] + ray[i][2] * along, 2e-4);
    }
    void ManualArm() {
        settings.upper = "AE_UpperArm_LE";
        settings.lower = "AE_ForeArm_LE";
        settings.anchor = "AE_Head_CE";
    }
};
TEST(MotionRigShoulderAssist, AtSeventyFiveDegreeYawReachImprovesWithoutChangingLengthsOrGaze) {
    ReachAssistRig r;
    r.Angle(r.Head, 1, -std::numbers::pi_v<float> * 75 / 180.0F);
    const auto before = r;
    auto old = r;
    old.ManualArm();
    old.settings.shoulderAssist = false;
    ASSERT_EQ(old.Solve(), SolveStatus::Clamped);
    const auto status = r.Solve();
    ASSERT_TRUE(status == SolveStatus::Applied || status == SolveStatus::Clamped);
    EXPECT_TRUE(r.report.inferredArm);
    EXPECT_TRUE(r.report.clavicle);
    EXPECT_TRUE(r.report.chest);
    EXPECT_FALSE(r.report.unavailable);
    EXPECT_GT(r.Distance(r.Head, r.Hand), old.Distance(old.Head, old.Hand) + .01);
    EXPECT_NEAR(r.Distance(r.Upper, r.Lower), before.Distance(r.Upper, r.Lower), 1e-5);
    EXPECT_NEAR(r.Distance(r.Lower, r.Hand), before.Distance(r.Lower, r.Hand), 1e-5);
    EXPECT_EQ(r.World(r.Foot), before.World(r.Foot));
    EXPECT_EQ(r.World(r.Pelvis), before.World(r.Pelvis));
    EXPECT_EQ(std::memcmp(&r.local[r.FreeHand], &before.local[r.FreeHand], sizeof(AeBoneTransform)), 0);
    const auto gaze = r.World(r.Head), original = before.World(r.Head);
    for (int i = 0; i < 3; ++i) EXPECT_NEAR(gaze[i][2], original[i][2], 2e-5);
    r.ExpectOnRay();
}
TEST(MotionRigShoulderAssist, SmallPitchDoesNotMoveShoulderButLargeUpwardReachCanUseBothJoints) {
    ReachAssistRig r;
    r.settings.aimDistance = .18F;
    r.Angle(r.Head, 0, -.15F);
    const auto before = r;
    ASSERT_EQ(r.Solve(), SolveStatus::Applied);
    EXPECT_FALSE(r.report.clavicle);
    EXPECT_FALSE(r.report.chest);
    EXPECT_EQ(r.World(r.Clavicle), before.World(r.Clavicle));
    EXPECT_EQ(r.World(r.Chest), before.World(r.Chest));
    r.ExpectOnRay();

    ReachAssistRig high;
    high.settings.aimDistance = .46F;
    high.Angle(high.Head, 0, -1.0F);
    const auto highBefore = high;
    ASSERT_EQ(high.Solve(), SolveStatus::Clamped);
    EXPECT_TRUE(high.report.clavicle);
    EXPECT_TRUE(high.report.chest);
    EXPECT_EQ(high.World(high.Foot), highBefore.World(high.Foot));
    high.ExpectOnRay();
}
TEST(MotionRigShoulderAssist, SmoothActivationThroughReachThresholdAndPreservesInputIfHeadRayMisses) {
    double previousShoulder = 0.0;
    for (int step = 0; step <= 100; ++step) {
        ReachAssistRig r;
        r.settings.aimDistance = .16F + .003F * step;
        r.Angle(r.Head, 1, -.75F);
        const auto result = r.Solve();
        ASSERT_TRUE(result == SolveStatus::Applied || result == SolveStatus::Clamped);
        const double displacement = std::abs(r.local[r.Clavicle].rotation[2]);
        EXPECT_LT(std::abs(displacement - previousShoulder), .015);
        previousShoulder = displacement;
        r.ExpectOnRay();
    }
    ReachAssistRig miss;
    miss.local[miss.Head].position[1] += 2;
    miss.Angle(miss.Head, 0, -.6F);
    const auto incoming = miss.local;
    ASSERT_EQ(miss.Solve(), SolveStatus::AimUnreachable);
    EXPECT_EQ(std::memcmp(miss.local.data(), incoming.data(), sizeof(incoming)), 0);
}
TEST(MotionRigShoulderAssist, MissingAssistRoleKeepsArmOnlyAndTwistIsNotGuessed) {
    ReachAssistRig r;
    r.bones[r.Clavicle].name = "unmapped_parent";
    r.settings.aimDistance = .18F;
    const auto before = r;
    ASSERT_EQ(r.Solve(), SolveStatus::Applied);
    EXPECT_TRUE(r.report.unavailable);
    EXPECT_FALSE(r.report.clavicle);
    EXPECT_FALSE(r.report.chest);
    EXPECT_EQ(r.World(r.Chest), before.World(r.Chest));
    r.ExpectOnRay();

    ReachAssistRig twist;
    twist.bones[twist.Lower].name = "forearm_twist_l";
    const auto incoming = twist.local;
    EXPECT_EQ(twist.Solve(), SolveStatus::MissingBone);
    EXPECT_EQ(std::memcmp(twist.local.data(), incoming.data(), sizeof(incoming)), 0);
}

TEST(MotionRigShoulderAssist, RightHandMirrorsReachAndNeverTurnsAnAncestorOfTheFoot) {
    ReachAssistRig r;
    const auto right = [&](int b, const char* name) {
        r.bones[b].name = name;
        r.local[b].position[0] = -r.local[b].position[0];
    };
    right(r.Clavicle, "AE_Clavicle_RE");
    right(r.Upper, "AE_UpperArm_RE");
    right(r.Lower, "AE_ForeArm_RE");
    right(r.Hand, "AE_Hand_RE");
    right(r.FreeHand, "AE_Hand_LE");
    r.settings.hand = "AE_Hand_RE";
    r.Angle(r.Head, 1, std::numbers::pi_v<float> * 75 / 180.0F);
    auto malformed = r;
    malformed.bones[malformed.Foot].parent = malformed.Chest;
    const auto incomingFoot = malformed.World(malformed.Foot);
    ASSERT_EQ(malformed.Solve(), SolveStatus::Clamped);
    EXPECT_TRUE(malformed.report.clavicle);
    EXPECT_FALSE(malformed.report.chest);
    EXPECT_TRUE(malformed.report.unavailable);
    EXPECT_EQ(malformed.World(malformed.Foot), incomingFoot);
    ASSERT_EQ(r.Solve(), SolveStatus::Clamped);
    EXPECT_TRUE(r.report.clavicle);
    EXPECT_TRUE(r.report.chest);
    r.ExpectOnRay();
}

TEST(MotionRigShoulderAssist, PreservesExplicitDirectChainWhenAHandHasAnArticulatedWrist) {
    ReachAssistRig r;
    r.bones[r.Hand].name = "wrist_l";
    r.bones[r.FreeHand] = {"hand_l", r.Hand};
    r.local[r.FreeHand].position[0] = .05F;
    r.local[r.FreeHand].position[1] = 0.0F;
    r.settings.upper = "AE_ForeArm_LE";
    r.settings.lower = "wrist_l";
    r.settings.hand = "hand_l";
    r.settings.headAim = false;
    r.settings.target[0] = .70F;
    r.settings.target[1] = -.25F;
    r.settings.target[2] = .14F;
    const auto initial = r.local;
    const auto status = r.Solve();
    ASSERT_TRUE(status == SolveStatus::Applied || status == SolveStatus::Clamped);
    EXPECT_FALSE(r.report.inferredArm);
    EXPECT_EQ(std::memcmp(r.local[r.Upper].rotation, initial[r.Upper].rotation, sizeof(initial[r.Upper].rotation)), 0);
    EXPECT_NE(std::memcmp(r.local[r.Lower].rotation, initial[r.Lower].rotation, sizeof(initial[r.Lower].rotation)), 0);
}

TEST(MotionRig, ElbowGuideMovesWithTheTorsoWithoutChangingTheWrist) {
    for (float sign : {-1.0F, 1.0F}) {
        Rig r;
        r.settings.anchored = false;
        r.settings.target[0] = 1.2F;
        r.settings.target[1] = 0;
        r.settings.poleFrame = "chest";
        if (sign < 0.0F) {
            r.local[4].rotation[0] = 1.0F;
            r.local[4].rotation[3] = 0.0F;
        }
        ASSERT_EQ(r.Solve(), SolveStatus::Applied);
        r.ExpectTarget(1.2, 0, 0);
        EXPECT_NEAR(r.Elbow()[1][3], sign * 0.8, 1e-4);
    }
}

TEST(MotionRig, ForearmAvoidsBothMovingBodyProxiesWithoutShiftingTheHand) {
    for (const float offset : {-0.1F, 0.0F, 0.1F}) {
        Rig r;
        r.settings.anchored = false;
        r.settings.avoidBody = true;
        r.settings.face.radius = 0.26F;
        r.settings.chest.radius = 0.23F;
        r.local[3].position[0] = 0.18F + offset;
        r.local[3].position[1] = 0.99F;
        r.local[4].position[0] = 0.65F;
        r.local[4].position[1] = 0.98F;
        r.local[4].position[2] = -0.17F;
        ASSERT_EQ(r.Solve(), SolveStatus::Applied);
        r.ExpectTarget(1, 1, 0);
        EXPECT_GE(ForearmDistance(r, {0.18 + offset, 0.99, 0}), 0.295 - 1e-4);
        EXPECT_GE(ForearmDistance(r, {0.65, 0.98, -0.17}), 0.265 - 1e-4);
    }
}

TEST(MotionRig, ElbowReturnsTowardGuideGraduallyAfterClearance) {
    Rig blocked;
    blocked.settings.anchored = false;
    blocked.settings.avoidBody = true;
    blocked.settings.face.radius = 0.31F;
    blocked.settings.chest.radius = 0.0F;
    blocked.local[3].position[0] = 0.0F;
    blocked.local[3].position[1] = 1.0F;
    ElbowClearanceState state;
    ASSERT_EQ(blocked.Solve(&state, 1.0F / 60.0F), SolveStatus::Applied);
    ASSERT_GT(std::abs(state.bendAngle), 0.1F);
    const float started = state.bendAngle;
    Rig clear;
    clear.settings = blocked.settings;
    clear.local[3].position[1] = 5.0F;
    ASSERT_EQ(clear.Solve(&state, 0.0F), SolveStatus::Applied);
    EXPECT_NEAR(state.bendAngle, started, 1e-5);
    for (int frame = 0; frame < 50; ++frame) {
        Rig next;
        next.settings = clear.settings;
        next.local[3].position[1] = 5.0F;
        const float before = state.bendAngle;
        ASSERT_EQ(next.Solve(&state, 1.0F / 60.0F), SolveStatus::Applied);
        EXPECT_LE(std::abs(state.bendAngle - before), 0.053F);
        next.ExpectTarget(1, 1, 0);
    }
    EXPECT_NEAR(state.bendAngle, 0.0F, 1e-5);
}

TEST(MotionRig, BlockedForearmReportsLimitButPreservesTheHandTarget) {
    Rig r;
    r.settings.anchored = false;
    r.settings.avoidBody = true;
    r.settings.face.radius = 0.25F;
    r.settings.chest.radius = 0.0F;
    r.local[3].position[0] = 1.0F;
    r.local[3].position[1] = 1.0F;
    EXPECT_EQ(r.Solve(), SolveStatus::ClearanceLimited);
    r.ExpectTarget(1, 1, 0);
}

TEST(MotionRig, PositionalElbowPoleFollowsItsFrameAndDoesNotMoveOrStretchTheHand) {
    for (float sign : {-1.0F, 1.0F}) {
        Rig r;
        r.settings.anchored = false;
        r.settings.target[0] = 1.2F;
        r.settings.target[1] = 0;
        r.settings.usePolePoint = true;
        r.settings.poleFrame = "chest";
        r.settings.polePoint[0] = 0;
        r.settings.polePoint[1] = 0.5F;
        r.settings.polePoint[2] = 0;
        r.local[4].position[1] = 0.25F;
        if (sign < 0.0F) {
            r.local[4].position[1] = -0.25F;
            r.local[4].rotation[0] = 1.0F;
            r.local[4].rotation[3] = 0.0F;
        }
        ASSERT_EQ(r.Solve(), SolveStatus::Applied);
        r.ExpectTarget(1.2, 0, 0);
        EXPECT_NEAR(r.Elbow()[1][3], sign * 0.8, 1e-4);
        EXPECT_FLOAT_EQ(r.local[1].position[0], 1.0F);
        EXPECT_FLOAT_EQ(r.local[2].position[0], 1.0F);
    }
}

TEST(MotionRig, PositionalElbowPoleKeepsItsBendAtACollinearPoint) {
    Rig initial;
    initial.settings.anchored = false;
    initial.settings.target[0] = 1.2F;
    initial.settings.target[1] = 0;
    initial.settings.usePolePoint = true;
    initial.settings.polePoint[0] = 1;
    initial.settings.polePoint[1] = 1;
    initial.settings.polePoint[2] = 0;
    initial.settings.pole[1] = -1; // Opposite fallback when the pole is ambiguous.
    ElbowClearanceState state;
    ASSERT_EQ(initial.Solve(&state, 1.0F / 60.0F), SolveStatus::Applied);
    Rig next;
    next.settings = initial.settings;
    next.settings.polePoint[1] = 0;
    ASSERT_EQ(next.Solve(&state, 1.0F / 60.0F), SolveStatus::Applied);
    next.ExpectTarget(1.2, 0, 0);
    EXPECT_NEAR(next.Elbow()[1][3], 0.8, 1e-4);
    Rig withoutHistory;
    withoutHistory.settings = next.settings;
    ASSERT_EQ(withoutHistory.Solve(), SolveStatus::Applied);
    EXPECT_NEAR(withoutHistory.Elbow()[1][3], -0.8, 1e-4);
}

TEST(MotionRig, AutoBodyProxiesAvoidAnEstimatedHeadWithoutRequiringAnAuthoredTorso) {
    Rig desired;
    desired.settings.anchored = false;
    desired.bones[3].name = "MixRig:Head";
    desired.bones[4].name = "anonymousJoint";
    desired.local[3].position[0] = 0.05F;
    desired.local[3].position[1] = 0.98F;
    const std::array<double, 3> head{0.05, 0.98, 0};
    Rig unclipped = desired;
    ASSERT_EQ(unclipped.Solve(), SolveStatus::Applied);
    ASSERT_LT(ForearmDistance(unclipped, head), 0.1);
    desired.settings.avoidBody = true;
    desired.settings.autoBody = true;
    desired.settings.face.bone.clear();
    desired.settings.chest.bone.clear();
    ASSERT_EQ(desired.Solve(), SolveStatus::Applied);
    desired.ExpectTarget(1, 1, 0);
    EXPECT_GE(ForearmDistance(desired, head), 0.365 - 1e-4);
    EXPECT_FLOAT_EQ(desired.local[1].position[0], 1.0F);
    EXPECT_FLOAT_EQ(desired.local[2].position[0], 1.0F);
}

TEST(MotionRig, HeadAimFollowsHeadTurns) {
    for (const float yaw : {-0.5F, 0.0F, 0.5F}) {
        Rig r;
        r.local[3].position[1] = 0.5F;
        r.local[3].rotation[1] = std::sin(yaw / 2);
        r.local[3].rotation[3] = std::cos(yaw / 2);
        r.settings.headAim = true;
        r.settings.aimDistance = 1.0F;
        ASSERT_EQ(r.Solve(), SolveStatus::Applied);
        r.ExpectTarget(std::sin(yaw), 0.5, std::cos(yaw));
    }
}
TEST(MotionRig, HeadAimClampsAlongRayInsteadOfFromShoulder) {
    Rig r;
    r.local[3].position[1] = 1.0F;
    r.settings.headAim = true;
    r.settings.aimDistance = 4.0F;
    r.settings.minimumBendDegrees = 0.0F;
    ASSERT_EQ(r.Solve(), SolveStatus::Clamped);
    r.ExpectTarget(0.0, 1.0, std::sqrt(3.0));
    EXPECT_FLOAT_EQ(r.local[1].position[0], 1.0F);
    EXPECT_FLOAT_EQ(r.local[2].position[0], 1.0F);
}
TEST(MotionRig, HeadAimRespectsMinimumReachOnBothSidesOfShoulder) {
    for (const float preferred : {0.8F, 1.2F}) {
        Rig r;
        r.local[3].position[2] = -1.0F;
        r.settings.headAim = true;
        r.settings.aimDistance = preferred;
        r.settings.maximumBendDegrees = 120.0F;
        ASSERT_EQ(r.Solve(), SolveStatus::Clamped);
        r.ExpectTarget(0, 0, preferred < 1.0F ? -1.0 : 1.0);
    }
}
TEST(MotionRig, HeadAimMissAndBackwardIntersectionPreserveInputPose) {
    for (const bool behind : {false, true}) {
        Rig r;
        r.local[3].position[behind ? 2 : 1] = 3.0F;
        r.settings.headAim = true;
        const auto before = r.local;
        ASSERT_EQ(r.Solve(), SolveStatus::AimUnreachable);
        EXPECT_EQ(0, std::memcmp(before.data(), r.local.data(), sizeof(before)));
    }
}
TEST(MotionRig, HeadAimRejectsZeroForward) {
    Rig r;
    r.settings.headAim = true;
    r.settings.aimAxis[2] = 0.0F;
    EXPECT_EQ(r.Solve(), SolveStatus::InvalidSettings);
}
TEST(MotionRig, ReachesTargetWithoutChangingBoneLengths) {
    Rig r;
    const auto before = r.local;
    ASSERT_EQ(r.Solve(), SolveStatus::Applied);
    r.ExpectTarget(1, 1, 0);
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(std::memcmp(before[i].position, r.local[i].position, sizeof(before[i].position)), 0);
        EXPECT_EQ(std::memcmp(before[i].scale, r.local[i].scale, sizeof(before[i].scale)), 0);
    }
    const auto hand = r.Hand();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            EXPECT_NEAR(hand[i][j], i == j ? 1 : 0, 1e-4);
}
TEST(MotionRig, AnchorPitchSweepMaintainsOffsetAndOrientation) {
    for (int angle = -60; angle <= 80; angle += 2) {
        Rig r;
        const double half = angle * 3.141592653589793 / 360;
        r.local[3].rotation[0] = static_cast<float>(std::sin(half));
        r.local[3].rotation[3] = static_cast<float>(std::cos(half));
        ASSERT_EQ(r.Solve(), SolveStatus::Applied);
        r.ExpectTarget(1, std::cos(2 * half), std::sin(2 * half));
        const auto hand = r.Hand(), anchor = MatrixOf(r.local[3]);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                EXPECT_NEAR(hand[i][j], anchor[i][j], 1e-4);
    }
}

TEST(MotionRig, AnchorRelativeElbowTracksAnchorRoll) {
    for (int angle = -150; angle <= 150; angle += 15) {
        Rig r;
        const double radians = angle * 3.141592653589793 / 180.0;
        r.local[3].rotation[2] = static_cast<float>(std::sin(radians / 2));
        r.local[3].rotation[3] = static_cast<float>(std::cos(radians / 2));
        r.settings.target[0] = 1.2F;
        r.settings.target[1] = r.settings.target[2] = 0;
        r.settings.pole[0] = 0;
        r.settings.pole[1] = 1;
        r.settings.pole[2] = 0;
        r.settings.poleAnchored = true;
        ASSERT_EQ(r.Solve(), SolveStatus::Applied);
        const auto elbow = Product(MatrixOf(r.local[0]), MatrixOf(r.local[1]));
        EXPECT_NEAR(elbow[0][3], 0.6 * std::cos(radians) - 0.8 * std::sin(radians), 1e-4);
        EXPECT_NEAR(elbow[1][3], 0.6 * std::sin(radians) + 0.8 * std::cos(radians), 1e-4);
        r.ExpectTarget(1.2 * std::cos(radians), 1.2 * std::sin(radians), 0);
    }
}
TEST(MotionRig, RotatedParentsAndAnimatedJointsReachTarget) {
    for (int angle = -170; angle <= 170; angle += 17) {
        Rig r;
        const double half = angle * 3.141592653589793 / 360;
        r.local[0].rotation[2] = static_cast<float>(std::sin(half));
        r.local[0].rotation[3] = static_cast<float>(std::cos(half));
        r.local[1].rotation[2] = static_cast<float>(std::sin(half * 0.4));
        r.local[1].rotation[3] = static_cast<float>(std::cos(half * 0.4));
        r.settings.pole[0] = -0.7F;
        r.settings.pole[1] = 0.4F;
        const auto status = r.Solve();
        ASSERT_EQ(status, SolveStatus::Applied);
        r.ExpectTarget(1, 1, 0);
        const auto hand = r.Hand();
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                EXPECT_NEAR(hand[i][j], i == j ? 1 : 0, 1e-4);
    }
}
TEST(MotionRig, UnreachableTargetClampsWithoutStretching) {
    Rig r;
    r.settings.target[0] = 100;
    r.settings.target[1] = 0;
    ASSERT_EQ(r.Solve(), SolveStatus::Clamped);
    const auto h = r.Hand();
    const double reach = std::sqrt(h[0][3] * h[0][3] + h[1][3] * h[1][3] + h[2][3] * h[2][3]);
    EXPECT_LE(reach, 2);
    EXPECT_GT(reach, 1.99);
}
TEST(MotionRig, ElbowLimitsControlReach) {
    Rig r;
    r.settings.minimumBendDegrees = 90;
    r.settings.maximumBendDegrees = 90;
    r.settings.target[0] = 5;
    r.settings.target[1] = 0;
    ASSERT_EQ(r.Solve(), SolveStatus::Clamped);
    r.ExpectTarget(std::sqrt(2.0), 0, 0);
}
TEST(MotionRig, TargetAtShoulderAndParallelPoleStayFinite) {
    Rig r;
    std::fill_n(r.settings.target, 3, 0);
    std::fill_n(r.settings.pole, 3, 0);
    EXPECT_EQ(r.Solve(), SolveStatus::Clamped);
    for (const auto &t : r.local)
        for (float q : t.rotation)
            EXPECT_TRUE(std::isfinite(q));
}
TEST(MotionRig, ZeroWeightIsExactPassthrough) {
    Rig r;
    r.settings.weight = 0;
    const auto before = r.local;
    EXPECT_EQ(r.Solve(), SolveStatus::Disabled);
    EXPECT_EQ(std::memcmp(before.data(), r.local.data(), sizeof(before)), 0);
}
TEST(MotionRig, PartialBlendMovesTowardTarget) {
    Rig r;
    r.settings.weight = 0.5F;
    ASSERT_EQ(r.Solve(), SolveStatus::Applied);
    const auto h = r.Hand();
    EXPECT_GT(h[1][3], 0);
    EXPECT_LT(h[1][3], 1);
    EXPECT_GT(h[0][3], 1);
}
TEST(MotionRig, InvalidInputsNeverPartiallyModifyPose) {
    for (int failure = 0; failure < 8; ++failure) {
        Rig r;
        switch (failure) {
        case 0:
            r.settings.target[0] = std::numeric_limits<float>::quiet_NaN();
            break;
        case 1:
            r.settings.lower = "missing";
            break;
        case 2:
            r.local[1].position[0] = 0;
            break;
        case 3:
            r.bones[1].parent = 2;
            break;
        case 4:
            r.local[0].scale[1] = 2;
            break;
        case 5:
            r.settings.minimumBendDegrees = 170;
            r.settings.maximumBendDegrees = 10;
            break;
        case 6:
            r.settings.anchor = "hand_l";
            break;
        case 7:
            std::fill_n(r.settings.orientation, 4, 0);
            break;
        }
        const auto before = r.local;
        const auto status = r.Solve();
        EXPECT_NE(status, SolveStatus::Applied);
        EXPECT_NE(status, SolveStatus::Clamped);
        EXPECT_EQ(std::memcmp(before.data(), r.local.data(), sizeof(before)), 0);
    }
}
TEST(MotionRig, UniformScaleSupported) {
    Rig r;
    std::fill_n(r.local[0].scale, 3, 2);
    std::fill_n(r.local[3].scale, 3, 2);
    ASSERT_EQ(r.Solve(), SolveStatus::Applied);
    r.ExpectTarget(2, 2, 0);
}
TEST(MotionRig, AcceptsNumericalScaleDriftInAnImportedIdlePose) {
    Rig r;
    // Exported glTF idle frames can give nominal unit scale three slightly
    // different floating-point values, including on unrelated leg bones.
    r.local[0].scale[0] = 1.00000083F;
    r.local[0].scale[1] = 0.99999952F;
    r.local[0].scale[2] = 1.00000036F;
    r.local[4].scale[0] = 1.00000012F;
    r.local[4].scale[1] = 0.99999976F;
    r.local[4].scale[2] = 1.00000155F;
    ASSERT_EQ(r.Solve(), SolveStatus::Applied);
    r.ExpectTarget(1, 1, 0);
}

TEST(MotionRig, StillRejectsNonuniformOrReflectedScale) {
    for (const float authoredScale : {1.001F, -1.0F, 0.0F}) {
        Rig r;
        r.local[1].scale[2] = authoredScale;
        const auto before = r.local;
        EXPECT_EQ(r.Solve(), SolveStatus::UnsupportedScale);
        EXPECT_EQ(std::memcmp(before.data(), r.local.data(), sizeof(before)), 0);
    }
}

struct StandingRig {
    std::array<AeGraphPoseBone, 10> bones{{
        {"root", -1}, {"hips", 0}, {"upperleg_l", 1}, {"lowerleg_l", 2}, {"foot_l", 3},
        {"upperleg_r", 1}, {"lowerleg_r", 5}, {"foot_r", 6}, {"LookAt_Target", 0}, {"head", 1}}};
    std::array<AeBoneTransform, 10> local{};
    StandingRig() {
        const float positions[10][3]{{0,0,0}, {0,0.9F,0}, {0.19F,0,0}, {0,-0.42F,0.15F},
                                    {0,-0.39F,-0.1F}, {-0.19F,0,0}, {0,-0.42F,0.15F},
                                    {0,-0.39F,-0.1F}, {3,0.9F,0}, {0,0.75F,0}};
        for (std::size_t i = 0; i < local.size(); ++i) {
            std::copy_n(positions[i], 3, local[i].position);
            local[i].rotation[3] = 1;
            std::fill_n(local[i].scale, 3, 1);
        }
    }
    SolveStatus Step(PlantedTurnState &state, float dt, const PlantedTurnSettings &settings = {}) {
        AeGraphPose p{sizeof(p), static_cast<uint32_t>(bones.size()), bones.data(), local.data()};
        return ApplyPlantedTurn(p, settings, state, dt);
    }
    Matrix World(int i) const {
        return bones[i].parent < 0 ? MatrixOf(local[i]) : Product(World(bones[i].parent), MatrixOf(local[i]));
    }
};

TEST(MotionRig, TurnsThePelvisWhileBothAnkleTransformsStayPlanted) {
    StandingRig input;
    PlantedTurnSettings settings;
    settings.startDegrees = 60.0F;
    PlantedTurnState state;
    for (int frame = 0; frame < 60; ++frame) {
        StandingRig animated = input;
        ASSERT_EQ(animated.Step(state, 1.0F/60.0F, settings), SolveStatus::Applied);
        for (int foot : {4, 7}) {
            const auto original = input.World(foot), planted = animated.World(foot);
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 4; ++j)
                    EXPECT_NEAR(planted[i][j], original[i][j], 0.0001);
        }
        EXPECT_NEAR(animated.World(0)[0][0], 1, 1e-6);
        EXPECT_NEAR(animated.World(1)[1][3], 0.9F, 1e-6);
    }
    EXPECT_NEAR(state.yaw, 30.0F * std::numbers::pi_v<float>/180.0F, 0.0001);
}
TEST(MotionRig, PlantedTurnCanPreserveTheLookSolvedUpstream) {
    StandingRig original;
    original.local[9].rotation[1] = 0.6F;
    original.local[9].rotation[3] = 0.8F;
    PlantedTurnSettings settings;
    settings.stabilize = "head";
    PlantedTurnState state;
    StandingRig modified = original;
    ASSERT_EQ(modified.Step(state, 0.1F, settings), SolveStatus::Applied);
    EXPECT_GT(state.yaw, 0.05F);
    const auto before = original.World(9), after = modified.World(9);
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            EXPECT_NEAR(before[row][col], after[row][col], 0.0001);
    settings.stabilize = "foot_l";
    EXPECT_EQ(modified.Step(state, 0.1F, settings), SolveStatus::InvalidSkeleton);
}

TEST(MotionRig, RootPelvisIsSupportedWhenTheControlTargetIsSeparate) {
    StandingRig r;
    r.bones[1].parent = -1;
    const auto left = r.World(4), right = r.World(7);
    PlantedTurnState state;
    ASSERT_EQ(r.Step(state, 0.1F), SolveStatus::Applied);
    EXPECT_GT(state.yaw, 0.05F);
    for (int i = 0; i < 3; ++i) {
        EXPECT_NEAR(r.World(4)[i][3], left[i][3], 0.0001);
        EXPECT_NEAR(r.World(7)[i][3], right[i][3], 0.0001);
    }
}

TEST(MotionRig, TurnWithStraightLegsGivesUpTwistBeforeMovingAnkles) {
    StandingRig input;
    for (int i : {3,4,6,7}) input.local[i].position[2] = 0;
    auto solved = input;
    PlantedTurnState state;
    EXPECT_EQ(solved.Step(state, 0.1F), SolveStatus::Clamped);
    EXPECT_FLOAT_EQ(state.yaw, 0.0F);
    EXPECT_EQ(std::memcmp(input.local.data(), solved.local.data(), sizeof(input.local)), 0);
}
TEST(MotionRig, PlantedTurnCannotUseATargetMovedByTheSamePelvis) {
    StandingRig r;
    r.bones[8].parent = 1;
    const auto before = r.local;
    PlantedTurnState state;
    EXPECT_EQ(r.Step(state, 0.1F), SolveStatus::InvalidSkeleton);
    EXPECT_EQ(std::memcmp(before.data(), r.local.data(), sizeof(before)), 0);
}
TEST(MotionRig, RearTurnProtectsTheSameFootPlantWhenReversedOrHeld) {
    StandingRig input;
    PlantedTurnState state;
    PlantedTurnSettings settings;
    settings.startDegrees = 60.0F;
    constexpr float rad = std::numbers::pi_v<float>/180.0F;
    float before = state.yaw;
    for (int angle = 90; angle <= 270; ++angle) {
        StandingRig r = input;
        r.local[8].position[0] = 3*std::sin(angle*rad);
        r.local[8].position[2] = 3*std::cos(angle*rad);
        ASSERT_EQ(r.Step(state, 1.0F/60.0F, settings), SolveStatus::Applied);
        EXPECT_LE(std::abs(before - state.yaw), 1.501F*rad);
        if (angle == 180)
            EXPECT_NEAR(state.yaw, 0.0F, 0.02F);
        before = state.yaw;
    }
    EXPECT_LT(state.yaw, -20.0F*rad);
    auto edited = input;
    ASSERT_EQ(edited.Step(state, 0.0F, settings), SolveStatus::Applied);
    EXPECT_FLOAT_EQ(before, state.yaw);
}

TEST(MotionRig, StepTurnLiftsOneAnkleAndKeepsTheSupportFrameSteady) {
    StandingRig input;
    PlantedTurnSettings settings;
    settings.step = true;
    settings.startDegrees = 60;
    PlantedTurnState state;
    bool seen[2]{};
    auto prior = input;
    std::array<Matrix, 2> support{};
    int lastSwing = -1;
    for (int frame = 0; frame < 105; ++frame) {
        StandingRig pose = input;
        const auto status = pose.Step(state, 1.0F / 60.0F, settings);
        ASSERT_TRUE(status == SolveStatus::Applied || status == SolveStatus::Clamped) << frame;
        if (state.swing >= 0) {
            const int swing = state.swing;
            const int supportFoot = swing == 0 ? 7 : 4;
            if (lastSwing != swing)
                support[swing] = prior.World(supportFoot);
            const auto byFrame = pose.World(supportFoot);
            for (int row = 0; row < 3; ++row)
                for (int col = 0; col < 4; ++col)
                    EXPECT_NEAR(byFrame[row][col], support[swing][row][col], 0.0001);
            const int raisedFoot = swing == 0 ? 4 : 7;
            if (pose.World(raisedFoot)[1][3] - input.World(raisedFoot)[1][3] > .03)
                seen[swing] = true;
        }
        lastSwing = state.swing;
        prior = pose;
    }
    EXPECT_TRUE(seen[0]);
    EXPECT_TRUE(seen[1]);
    EXPECT_EQ(state.swing, -1);
    EXPECT_GT(state.stanceYaw[0], 0.4F);
    EXPECT_GT(state.stanceYaw[1], 0.4F);
    for (const int foot : {4, 7}) {
        EXPECT_NEAR(prior.World(foot)[1][3], input.World(foot)[1][3], 0.0001);
        EXPECT_GT(std::abs(prior.World(foot)[2][3] - input.World(foot)[2][3]), 0.05F);
    }
}
TEST(MotionRig, StepTurnPausesAndFinishesAStartedSwingBeforeReversing) {
    StandingRig input;
    PlantedTurnSettings settings;
    settings.step = true;
    settings.startDegrees = 55;
    PlantedTurnState state;
    for (int i = 0; i < 8; ++i) {
        auto frame = input;
        ASSERT_EQ(frame.Step(state, 1.0F / 60.0F, settings), SolveStatus::Applied);
    }
    ASSERT_GE(state.swing, 0);
    ASSERT_GT(state.swingTime, 0.0F);
    const int swing = state.swing;
    const float landing = state.swingGoal;
    const float held = state.swingTime;
    auto edited = input;
    edited.local[8].position[0] *= -1;
    auto heldPose = edited;
    ASSERT_EQ(heldPose.Step(state, 0.0F, settings), SolveStatus::Applied);
    EXPECT_EQ(state.swing, swing);
    EXPECT_FLOAT_EQ(state.swingTime, held);
    for (int i = 0; i < 60; ++i) {
        auto frame = edited;
        const auto status = frame.Step(state, 1.0F / 60.0F, settings);
        ASSERT_TRUE(status == SolveStatus::Applied || status == SolveStatus::Clamped);
        if (state.swing < 0)
            break;
        EXPECT_EQ(state.swing, swing);
        EXPECT_FLOAT_EQ(state.swingGoal, landing);
    }
    EXPECT_FLOAT_EQ(state.stanceYaw[swing], landing);
    ASSERT_EQ(state.swing, -1);
    // An actual moving stance invalidates the cached anchor rather than sliding the authored foot back.
    auto moving = input;
    moving.local[4].position[2] += .05F;
    const auto authoredFoot = moving.World(4);
    EXPECT_EQ(moving.Step(state, 1.0F / 60.0F, settings), SolveStatus::Clamped);
    EXPECT_EQ(state.swing, -1);
    EXPECT_FLOAT_EQ(state.stanceYaw[0], 0.0F);
    EXPECT_NEAR(moving.World(4)[2][3], authoredFoot[2][3], 0.0001);
    settings.weight = 0;
    EXPECT_EQ(moving.Step(state, 1.0F / 60.0F, settings), SolveStatus::Disabled);
    EXPECT_FALSE(state.stanceReady);
}
TEST(MotionRig, StepTurnRejectsLiftBeyondLegReachWithoutUndoingPlants) {
    StandingRig r;
    PlantedTurnSettings settings;
    settings.step = true;
    settings.stepHeight = 0.15F;
    for (int i : {3,4,6,7}) {
        r.local[i].position[1] *= 0.06F;
        r.local[i].position[2] = 0.0F;
    }
    const auto before = r.local;
    PlantedTurnState state;
    EXPECT_EQ(r.Step(state, 0.1F, settings), SolveStatus::Clamped);
    EXPECT_EQ(state.swing, -1);
    EXPECT_EQ(std::memcmp(before.data(), r.local.data(), sizeof(before)), 0);
}

TEST(MotionRig, IndependentCharactersCanSolveConcurrently) {
    const auto solve = [] {
        for (int i = 0; i < 1000; ++i) {
            Rig r;
            ASSERT_EQ(r.Solve(), SolveStatus::Applied);
            r.ExpectTarget(1, 1, 0);
        }
    };
    std::thread first(solve), second(solve);
    first.join();
    second.join();
}
TEST(MotionRig, ArmTargetIgnoresAnchorInUnanchoredMode) {
    Rig r;
    r.settings.anchored = false;
    r.settings.anchor = "missing";
    ASSERT_EQ(r.Solve(), SolveStatus::Applied);
    r.ExpectTarget(1, 1, 0);
}
TEST(MotionRig, RejectsOversizedPoseBeforeAccess) {
    ArmSettings settings;
    AeGraphPose pose{sizeof(pose), 257, nullptr, nullptr};
    EXPECT_EQ(ApplyArm(pose, settings), SolveStatus::InvalidSkeleton);
}
TEST(MotionRig, AntiparallelTargetAndUnequalLengths) {
    Rig r;
    r.local[2].position[0] = 0.5F;
    r.settings.target[0] = -1;
    r.settings.target[1] = 0;
    ASSERT_EQ(r.Solve(), SolveStatus::Applied);
    r.ExpectTarget(-1, 0, 0);
}
struct EyeRig {
    std::array<AeGraphPoseBone, 6> bones{{{"head", -1}, {"socket", 0}, {"eye_l", 1},
                                        {"eye_r", 0}, {"LookAt_Target", -1}, {"eyelid", 0}}};
    std::array<AeBoneTransform, 6> input{};
    std::array<AeBoneTransform, 6> result{};
    EyeFocusSettings settings;
    EyeFocusState state;
    EyeRig() {
        for (auto &bone : input) {
            bone.rotation[3] = 1;
            std::fill_n(bone.scale, 3, 1);
        }
        input[2].position[0] = -0.032F;
        input[3].position[0] = 0.032F;
        input[4].position[2] = 2;
    }
    SolveStatus Solve(float dt = 0) {
        result = input;
        AeGraphPose p{sizeof(p), static_cast<uint32_t>(bones.size()), bones.data(), result.data()};
        return ApplyEyeFocus(p, settings, state, dt);
    }
    std::array<double, 3> Sight(int side) const {
        const auto head = MatrixOf(result[0]);
        const auto parent = side == 0 ? Product(head, MatrixOf(result[1])) : head;
        const auto eye = Product(parent, MatrixOf(result[2 + side]));
        std::array<double, 3> out{};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                out[i] += eye[i][j] * settings.optical[side][j];
        return out;
    }
    double Yaw(int side) const {
        const auto direction = Sight(side);
        return std::atan2(direction[0], direction[2]) * 180 / std::numbers::pi;
    }
    void ExpectNothingElseChanged() const {
        for (const int i : {0, 1, 4, 5})
            EXPECT_EQ(std::memcmp(&input[i], &result[i], sizeof(AeBoneTransform)), 0);
        for (const int i : {2, 3}) {
            EXPECT_EQ(std::memcmp(input[i].position, result[i].position, sizeof(input[i].position)), 0);
            EXPECT_EQ(std::memcmp(input[i].scale, result[i].scale, sizeof(input[i].scale)), 0);
        }
    }
};

TEST(MotionRigEye, NearVergenceIsBoundedAndFarTargetStillIntersects) {
    EyeRig rig;
    ASSERT_EQ(rig.Solve(), SolveStatus::Applied);
    EXPECT_NEAR(rig.Yaw(0), std::atan2(.032, 2) * 180 / std::numbers::pi, 1e-4);
    EXPECT_NEAR(rig.Yaw(1), -rig.Yaw(0), 1e-4);
    rig.input[4].position[2] = 0.10F;
    rig.settings.response = 0;
    ASSERT_EQ(rig.Solve(1.0F / 60), SolveStatus::Clamped);
    EXPECT_NEAR(rig.Yaw(0), 6, .05);
    EXPECT_NEAR(rig.Yaw(1), -6, .05);
    rig.settings.convergenceDegrees = 0;
    ASSERT_EQ(rig.Solve(1.0F / 60), SolveStatus::Applied);
    EXPECT_NEAR(rig.Yaw(0), 0, 1e-4);
    EXPECT_NEAR(rig.Yaw(1), 0, 1e-4);
    rig.ExpectNothingElseChanged();
}

TEST(MotionRigEye, SolvesIndependentOpticalAxesAfterHeadAndSocketMove) {
    EyeRig rig;
    const float h = std::sin(std::numbers::pi_v<float> / 12), w = std::cos(std::numbers::pi_v<float> / 12);
    rig.input[0].rotation[1] = h; rig.input[0].rotation[3] = w;
    rig.input[1].rotation[0] = h; rig.input[1].rotation[3] = w;
    rig.settings.optical[0][0] = 1; rig.settings.optical[0][2] = 0;
    rig.settings.optical[1][1] = -1; rig.settings.optical[1][2] = 0;
    rig.settings.convergenceDegrees = 0;
    rig.input[4].position[0] = 1;
    rig.input[4].position[2] = std::sqrt(3.0F);
    ASSERT_EQ(rig.Solve(), SolveStatus::Applied);
    EXPECT_NEAR(rig.Yaw(0), 30, 1e-4);
    EXPECT_NEAR(rig.Yaw(1), 30, 1e-4);
    EXPECT_NEAR(rig.Sight(0)[1], 0, 1e-5);
    EXPECT_NEAR(rig.Sight(1)[1], 0, 1e-5);
    rig.ExpectNothingElseChanged();
}

TEST(MotionRigEye, LimitsEasesHoldsAndReturnsToIncomingEyesWithoutSnap) {
    EyeRig rig;
    rig.settings.convergenceDegrees = 0;
    ASSERT_EQ(rig.Solve(), SolveStatus::Applied);
    rig.input[4].position[0] = 10;
    rig.input[4].position[1] = 10;
    rig.input[4].position[2] = 3;
    ASSERT_EQ(rig.Solve(0), SolveStatus::Clamped);
    EXPECT_NEAR(rig.Yaw(0), 0, 1e-4);
    ASSERT_EQ(rig.Solve(1.0F / 60), SolveStatus::Clamped);
    EXPECT_GT(rig.Yaw(0), 1);
    EXPECT_LT(rig.Yaw(0), 30);
    for (int i = 0; i < 90; ++i)
        ASSERT_EQ(rig.Solve(1.0F / 60), SolveStatus::Clamped);
    EXPECT_NEAR(rig.Yaw(0), 30, .02);
    EXPECT_NEAR(rig.Sight(0)[1], std::sin(20 * std::numbers::pi / 180), .002);
    rig.input[4].position[0] = rig.input[4].position[1] = 0;
    rig.input[4].position[2] = -1;
    ASSERT_EQ(rig.Solve(0), SolveStatus::Clamped);
    EXPECT_NEAR(rig.Yaw(0), 30, .02);
    ASSERT_EQ(rig.Solve(1.0F / 60), SolveStatus::Clamped);
    EXPECT_GT(rig.Yaw(0), 1);
    EXPECT_LT(rig.Yaw(0), 29);
    for (int i = 0; i < 90; ++i)
        ASSERT_EQ(rig.Solve(1.0F / 60), SolveStatus::Clamped);
    EXPECT_EQ(std::memcmp(rig.input.data(), rig.result.data(), sizeof(rig.input)), 0);
    rig.state = {};
    rig.input[4].position[2] = 0;
    ASSERT_EQ(rig.Solve(), SolveStatus::Clamped);
    EXPECT_EQ(std::memcmp(rig.input.data(), rig.result.data(), sizeof(rig.input)), 0);
}

TEST(MotionRigEye, MissingOrUnsafeBindingsAndZeroWeightPassThrough) {
    EyeRig rig;
    ASSERT_EQ(rig.Solve(), SolveStatus::Applied);
    rig.settings.eye[1] = "absent";
    EXPECT_EQ(rig.Solve(), SolveStatus::MissingBone);
    EXPECT_FALSE(rig.state.ready);
    EXPECT_EQ(std::memcmp(rig.input.data(), rig.result.data(), sizeof(rig.input)), 0);
    rig.settings.eye[1] = "eye_r";
    rig.bones[4].parent = 0;
    EXPECT_EQ(rig.Solve(), SolveStatus::InvalidSkeleton);
    EXPECT_EQ(std::memcmp(rig.input.data(), rig.result.data(), sizeof(rig.input)), 0);
    rig.bones[4].parent = -1;
    rig.bones[3].parent = 2;
    EXPECT_EQ(rig.Solve(), SolveStatus::InvalidSkeleton);
    rig.bones[3].parent = 0;
    rig.settings.weight = 0;
    EXPECT_EQ(rig.Solve(), SolveStatus::Disabled);
    EXPECT_EQ(std::memcmp(rig.input.data(), rig.result.data(), sizeof(rig.input)), 0);
    rig.settings.weight = 1;
    rig.settings.optical[1][2] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(rig.Solve(), SolveStatus::InvalidSettings);
    EXPECT_EQ(std::memcmp(rig.input.data(), rig.result.data(), sizeof(rig.input)), 0);
}
} // namespace
struct GripRig {
    std::array<AeGraphPoseBone, 10> names{{{"root", -1}, {"LeftHand", 0}, {"LeftIndex1", 1},
        {"LeftIndex2", 2}, {"LeftIndex3", 3}, {"LeftMiddle1", 1}, {"LeftMiddle2", 5},
        {"LeftMiddle3", 6}, {"RightHand", 0}, {"RightIndex1", 8}}};
    std::array<AeBoneTransform, 10> rest{};
    std::array<AeBoneTransform, 10> local{};
    GripSettings settings;
    GripState state;
    GripRig() {
        for (auto &b : rest) {
            b.rotation[3] = 1;
            std::fill_n(b.scale, 3, 1.0F);
        }
        rest[2].position[0] = 0.043F;
        rest[2].position[2] = 0.013F;
        rest[5].position[0] = 0.046F;
        rest[5].position[2] = -0.022F;
        for (int b : {3, 4, 6, 7}) {
            rest[b].position[0] = b == 3 || b == 6 ? 0.038F : 0.027F;
        }
        settings.hand = "LeftHand";
        settings.center[0] = 0.10F;
        settings.center[1] = 0.063F;
        settings.radius = 0.04F;
        local = rest;
    }
    void Clench() {
        local = rest;
        for (int b : {2, 3, 4, 5, 6, 7}) {
            local[b].rotation[2] = 0.4794255F;
            local[b].rotation[3] = 0.8775826F;
        }
    }
    SolveStatus Test(float dt = 1.0F / 60.0F, bool hasRest = true) {
        AeGraphPose pose{sizeof(pose), static_cast<std::uint32_t>(names.size()), names.data(),
                         local.data(), hasRest ? rest.data() : nullptr};
        return ApplyGrip(pose, settings, state, dt);
    }
    std::array<Matrix, 10> Frames() const {
        std::array<Matrix, 10> frames{};
        for (std::size_t n = 0; n < names.size(); ++n) {
            frames[n] = MatrixOf(local[n]);
            if (names[n].parent >= 0)
                frames[n] = Product(frames[names[n].parent], frames[n]);
        }
        return frames;
    }
    double Clearance(int root, int mid, int distal) const {
        const auto frames = Frames();
        std::array<std::array<double, 3>, 4> points{};
        for (int k = 0; k < 3; ++k) {
            points[0][k] = frames[root][k][3];
            points[1][k] = frames[mid][k][3];
            points[2][k] = frames[distal][k][3];
            points[3][k] = points[2][k];
            for (int j = 0; j < 3; ++j)
                points[3][k] += frames[distal][k][j] * rest[distal].position[j] * 0.75;
        }
        double nearest = std::numeric_limits<double>::max();
        for (int p = 0; p < 3; ++p) {
            double projection = 0, len2 = 0;
            for (int k = 0; k < 3; ++k) {
                const double axis = points[p + 1][k] - points[p][k];
                projection += axis * (settings.center[k] - points[p][k]);
                len2 += axis * axis;
            }
            const double t = std::clamp(projection / len2, 0., 1.);
            double d2 = 0;
            for (int k = 0; k < 3; ++k)
                d2 += std::pow(std::lerp(points[p][k], points[p + 1][k], t) - settings.center[k], 2);
            nearest = std::min(nearest, std::sqrt(d2) - settings.radius - std::sqrt(len2) * settings.padRatio);
        }
        return nearest;
    }
};
TEST(MotionRigGrip, OpensAClenchedHandBeforeContactAndReturnsSmoothly) {
    GripRig f;
    f.settings.center[0] = 0.6F;
    f.Clench();
    const auto closed = f.local;
    ASSERT_EQ(f.Test(), SolveStatus::Applied);
    EXPECT_EQ(std::memcmp(f.local.data(), closed.data(), sizeof(closed)), 0);
    float prev = f.local[2].rotation[2];
    float strongest = prev;
    for (int i = 1; i <= 100; ++i) {
        f.Clench();
        f.settings.center[0] = std::lerp(0.48F, 0.225F, i / 100.0F);
        ASSERT_EQ(f.Test(), SolveStatus::Applied);
        EXPECT_EQ(f.state.contacts, 0U);
        EXPECT_LT(std::abs(f.local[2].rotation[2] - prev), 0.045F);
        strongest = std::min(strongest, f.local[2].rotation[2]);
        prev = f.local[2].rotation[2];
    }
    EXPECT_LT(strongest, 0.18F);
    for (int i = 0; i < 90; ++i) {
        f.Clench();
        f.settings.center[0] = 0.6F;
        ASSERT_EQ(f.Test(), SolveStatus::Applied);
        EXPECT_LT(std::abs(f.local[2].rotation[2] - prev), 0.10F);
        prev = f.local[2].rotation[2];
    }
    EXPECT_EQ(std::memcmp(f.local.data(), closed.data(), sizeof(closed)), 0);
}
TEST(MotionRigGrip, IndependentCapsulesTouchSphereWithoutMovingWristOrOtherHand) {
    GripRig f;
    ASSERT_EQ(f.Test(), SolveStatus::Applied);
    EXPECT_EQ(f.state.mapped, 0b00110U);
    EXPECT_EQ(f.state.contacts, 0b00110U);
    EXPECT_GT(f.state.curl[1], 0.05F);
    EXPECT_GT(std::abs(f.state.curl[1] - f.state.curl[2]), 0.01F);
    EXPECT_NEAR(f.Clearance(2, 3, 4), 0.0, 0.001);
    EXPECT_NEAR(f.Clearance(5, 6, 7), 0.0, 0.001);
    for (int i : {0, 1, 8, 9})
        EXPECT_EQ(std::memcmp(&f.local[i], &f.rest[i], sizeof(AeBoneTransform)), 0);
    for (std::size_t i = 0; i < f.local.size(); ++i) {
        EXPECT_EQ(std::memcmp(f.local[i].position, f.rest[i].position, sizeof(f.rest[i].position)), 0);
        EXPECT_EQ(std::memcmp(f.local[i].scale, f.rest[i].scale, sizeof(f.rest[i].scale)), 0);
    }
}
TEST(MotionRigGrip, LargerSphereOpensEarlierAndLimitsCurl) {
    GripRig small, large;
    small.settings.radius = 0.028F;
    large.settings.radius = 0.048F;
    for (auto *f : {&small, &large}) {
        f->Clench();
        f->settings.center[0] = 0.30F;
        ASSERT_EQ(f->Test(), SolveStatus::Applied);
    }
    EXPECT_GT(large.state.influence, small.state.influence);
    EXPECT_LT(large.local[2].rotation[2], small.local[2].rotation[2]);
    small = GripRig{};
    large = GripRig{};
    small.settings.radius = 0.032F;
    large.settings.radius = 0.048F;
    ASSERT_EQ(small.Test(), SolveStatus::Applied);
    ASSERT_EQ(large.Test(), SolveStatus::Applied);
    EXPECT_LT(large.state.curl[1], small.state.curl[1]);
}
TEST(MotionRigGrip, OptionalOverridesAndMissingRestFailSafely) {
    GripRig f;
    ASSERT_EQ(f.Test(0, false), SolveStatus::InvalidSkeleton);
    EXPECT_EQ(std::memcmp(f.local.data(), f.rest.data(), sizeof(f.local)), 0);
    f.names[2].name = "jointA";
    f.names[3].name = "jointB";
    f.names[4].name = "jointC";
    f.settings.roots[1] = "jointA";
    ASSERT_EQ(f.Test(), SolveStatus::Applied);
    EXPECT_EQ(f.state.mapped, 0b00110U);
    f.local = f.rest;
    f.settings.hand = "RightHand";
    EXPECT_EQ(f.Test(), SolveStatus::MissingBone);
    EXPECT_EQ(std::memcmp(f.local.data(), f.rest.data(), sizeof(f.local)), 0);
}

TEST(MotionRigGrip, RollingThroughFingerAxisDoesNotSnapTheDigitsOrMoveTheWrist) {
    GripRig f;
    f.settings.radius = 0.025F;
    f.settings.center[0] = 0.17F;
    std::array<AeBoneTransform, 10> last{};
    float peak = 0;
    for (int i = 0; i <= 180; ++i) {
        f.Clench();
        const float t = static_cast<float>(i) / 60.0F;
        f.settings.center[1] = 0.045F * std::sin(t * 2.8F);
        f.settings.center[2] = 0.013F + 0.006F * std::cos(t * 2.8F);
        ASSERT_EQ(f.Test(), SolveStatus::Applied);
        if (i > 0) {
            for (int b : {2, 3, 4, 5, 6, 7}) {
                float dot = 0;
                for (int k = 0; k < 4; ++k)
                    dot += last[b].rotation[k] * f.local[b].rotation[k];
                peak = std::max(peak, 2 * std::acos(std::min(1.0F, std::abs(dot))) *
                                            180.0F / std::numbers::pi_v<float>);
            }
        }
        EXPECT_EQ(std::memcmp(&f.local[1], &f.rest[1], sizeof(AeBoneTransform)), 0);
        last = f.local;
    }
    EXPECT_LT(peak, 6.0F);
}

TEST(MotionRigGrip, ProximalContactDoesNotStopOtherJointsFromFittingTheSurface) {
    GripRig rig;
    rig.settings.center[0] = .072F;
    rig.settings.center[1] = .051F;
    rig.settings.center[2] = .013F;
    rig.settings.radius = .028F;
    rig.settings.response = 0;
    ASSERT_EQ(rig.Test(), SolveStatus::Applied);
    ASSERT_NE(rig.state.contacts & (1U << 1), 0U);
    const auto &joints = rig.state.jointCurl[1];
    EXPECT_GT(joints[2], joints[0] + .025F);
    EXPECT_GE(rig.Clearance(2, 3, 4), -1e-5);
}

TEST(MotionRigGrip, DorsalContactNeverHyperextendsEitherHandOrChangesBoneLengths) {
    for (const int side : {1, -1}) {
        GripRig rig;
        if (side < 0) {
            rig.settings.hand = "RightWrist";
            rig.names[1].name = "RightWrist";
            for (auto &bone : rig.rest) bone.position[0] = -bone.position[0];
        }
        rig.settings.center[0] *= static_cast<float>(side);
        rig.settings.center[1] = 0.02F;
        rig.local = rig.rest;
        const auto result = rig.Test();
        EXPECT_TRUE(result == SolveStatus::Applied || result == SolveStatus::ClearanceLimited);
        const auto palm = rig.local;
        EXPECT_GT(palm[2].rotation[2] * side, 0.01F);
        for (int i = 0; i <= 60; ++i) {
            rig.settings.center[1] = std::lerp(.02F, -.045F, static_cast<float>(i) / 60);
            rig.local = rig.rest;
            const auto current = rig.Test();
            EXPECT_TRUE(current == SolveStatus::Applied || current == SolveStatus::ClearanceLimited);
            for (int bone : {2, 3, 4, 5, 6, 7}) {
                EXPECT_GE(rig.local[bone].rotation[2] * side, -1e-6F);
                EXPECT_EQ(std::memcmp(rig.local[bone].position, rig.rest[bone].position, sizeof(rig.rest[bone].position)), 0);
            }
        }
        EXPECT_LT(std::abs(rig.local[2].rotation[2]), 0.01F);
        EXPECT_EQ(std::memcmp(&rig.local[1], &rig.rest[1], sizeof(AeBoneTransform)), 0);
    }
}

TEST(MotionRigGrip, ManualHandLocalPalmDirectionSupportsIncompleteCustomChains) {
    GripRig rig;
    rig.names[2].name = "CustomA";
    rig.names[3].name = "CustomB";
    rig.names[4].name = "CustomC";
    rig.names[5].name = "UnmappedA";
    rig.names[6].name = "UnmappedB";
    rig.names[7].name = "UnmappedC";
    rig.settings.roots[1] = "CustomA";
    rig.settings.manualPalmDirection = true;
    rig.settings.palmDirection[1] = 0.F;
    rig.settings.palmDirection[2] = 1.F;
    rig.settings.center[1] = 0;
    rig.settings.center[2] = 0.07F;
    ASSERT_EQ(rig.Test(), SolveStatus::Applied);
    EXPECT_EQ(rig.state.mapped, 0b00010U);
    EXPECT_LT(rig.local[2].rotation[1], -.01F);
    EXPECT_NEAR(rig.local[2].rotation[2], 0.F, 1e-6F);
    rig.local = rig.rest;
    rig.settings.center[2] = -.07F;
    rig.state = {};
    ASSERT_EQ(rig.Test(), SolveStatus::Applied);
    EXPECT_NEAR(rig.local[2].rotation[1], 0.F, 1e-6F);
    EXPECT_EQ(std::memcmp(&rig.local[5], &rig.rest[5], sizeof(AeBoneTransform)), 0);
}

TEST(MotionRigGrip, JointMapRejectsBadHierarchyAndConflictingOverrides) {
    GripRig rig;
    auto map = MapGripJoints(rig.names.data(), rig.names.size(), rig.settings);
    ASSERT_EQ(map.status, SolveStatus::Applied);
    EXPECT_EQ(map.hand, 1);
    EXPECT_EQ((map.joints[1]), (std::array<int, 3>{2, 3, 4}));
    EXPECT_EQ((map.joints[0]), (std::array<int, 3>{-1, -1, -1}));
    rig.settings.roots[2] = "LeftIndex1";
    map = MapGripJoints(rig.names.data(), rig.names.size(), rig.settings);
    EXPECT_EQ(map.status, SolveStatus::InvalidSettings);
    EXPECT_EQ((map.joints[1]), (std::array<int, 3>{-1, -1, -1}));
    rig.names[2].parent = 2;
    EXPECT_EQ(MapGripJoints(rig.names.data(), rig.names.size(), rig.settings).status, SolveStatus::InvalidSkeleton);
}

TEST(MotionRigGrip, AuthoredTipExtendsTheContactProxyWithoutRotatingTheTipBone) {
    GripRig rig;
    rig.settings.radius = 0.032F;
    rig.settings.center[0] = 0.139F;
    std::array<AeGraphPoseBone, 11> bones;
    std::copy(rig.names.begin(), rig.names.end(), bones.begin());
    bones[10] = {"LeftIndex_tip", 4};
    std::array<AeBoneTransform, 11> rest{}, current{};
    std::copy(rig.rest.begin(), rig.rest.end(), rest.begin());
    rest[10] = rest[3];
    rest[10].position[0] = 0.038F;
    current = rest;
    ASSERT_EQ(rig.Test(), SolveStatus::Applied);
    GripState withTip;
    AeGraphPose pose{sizeof(pose), static_cast<std::uint32_t>(bones.size()), bones.data(),
                     current.data(), rest.data()};
    ASSERT_EQ(ApplyGrip(pose, rig.settings, withTip, 0), SolveStatus::Applied);
    EXPECT_EQ(withTip.mapped, rig.state.mapped);
    EXPECT_EQ(std::memcmp(&current[10], &rest[10], sizeof(AeBoneTransform)), 0);
    EXPECT_GE(std::abs(withTip.curl[1] - rig.state.curl[1]), 0.025F);
}


namespace {
// An open, thin sheet normal to Y. Both endpoints can be clear even when a
// moving sheet passed all the way through the palm between evaluations.
struct PalmRig {
    GripRig grip;
    std::array<AeGraphPoseBone, 12> names{};
    std::array<AeBoneTransform, 12> input{}, local{};
    AeGraphTargetMotion motion{1, 1, {}, {}};
    float plane{};
    AeGraphTargetMesh mesh{&plane, [](const void *raw, const float *a, const float *b, float *nearest) {
        const float y = *static_cast<const float *>(raw);
        if (nearest) {
            nearest[0] = a[0]; nearest[1] = y; nearest[2] = a[2];
        }
        return (a[1] - y) * (b[1] - y) <= 0 ? 0.0F : std::min(std::abs(a[1] - y), std::abs(b[1] - y));
    }};
    PalmRig() {
        names[0] = {"upper", -1};
        names[1] = {"lower", 0};
        input[0] = input[1] = grip.rest[0];
        input[0].position[1] = 0.04F;
        input[1].position[0] = 0.23F;
        input[1].position[1] = -0.08F;
        for (int i = 0; i < 10; ++i) {
            names[i+2] = grip.names[i];
            names[i+2].parent = grip.names[i].parent + 2;
            input[i+2] = grip.rest[i];
        }
        names[2].parent = -1;
        names[3].parent = 1;
        input[3].position[0] = 0.23F;
        input[3].position[1] = 0.04F;
        grip.settings.avoidPalm = true;
        grip.settings.response = 0;
    }
    SolveStatus Step(float y, float dt = 1.F / 60) {
        plane = y;
        motion.origin[1] = y;
        local = input;
        AeGraphPose pose{sizeof(pose), static_cast<uint32_t>(names.size()), names.data(), local.data(), input.data(),
                         nullptr, nullptr, &mesh, &motion};
        return ApplyGrip(pose, grip.settings, grip.state, dt, nullptr, &mesh);
    }
    Matrix Wrist() const {
        auto m = MatrixOf(local[0]);
        for (int i : {1, 3})
            m = Product(m, MatrixOf(local[i]));
        return m;
    }
    float MinimumMargin() const {
        const auto wrist = Wrist();
        float clearance = 1000;
        for (int finger : {4, 7}) {
            const auto tip = Product(wrist, MatrixOf(local[finger]));
            const auto &v = input[finger].position;
            const float radius = std::hypot(v[0], v[2]) * grip.settings.palmPadRatio + grip.settings.palmClearance;
            clearance = std::min(clearance, static_cast<float>(std::min(wrist[1][3], tip[1][3]) - plane - radius));
        }
        return clearance;
    }
};
} // namespace

TEST(MotionRigPalm, SweepsRelativePropMotionEvenWhenBothEndpointsAreClear) {
    PalmRig rig;
    rig.Step(-0.028F);
    ASSERT_FALSE(rig.grip.state.palmCorrected);
    rig.Step(0.028F);
    ASSERT_TRUE(rig.grip.state.palmCorrected);
    ASSERT_FALSE(rig.grip.state.palmLimited);
    EXPECT_GE(rig.MinimumMargin(), -1e-6);
    EXPECT_NEAR(rig.Wrist()[1][3], 0.028F + std::hypot(0.046F, 0.022F) * 0.20F + 0.002F, 0.00012);
    for (int i = 0; i < 12; ++i) {
        for (int c = 0; c < 3; ++c) {
            EXPECT_EQ(rig.local[i].position[c], rig.input[i].position[c]);
            EXPECT_EQ(rig.local[i].scale[c], rig.input[i].scale[c]);
            EXPECT_NEAR(rig.Wrist()[c][c], 1, 1e-6);
        }
    }
    EXPECT_NEAR(rig.local[10].rotation[3], 1, 1e-6);
    rig.Step(-0.028F);
    EXPECT_FALSE(rig.grip.state.palmCorrected);
    EXPECT_NEAR(rig.Wrist()[1][3], 0, 1e-6);
}

TEST(MotionRigPalm, CapturesWristMotionAndDoesNotInventHitsDuringComotion) {
    PalmRig rig;
    rig.Step(-0.028F);
    rig.input[0].position[1] -= 0.056F;
    rig.Step(-0.084F);
    EXPECT_FALSE(rig.grip.state.palmCorrected);
    EXPECT_NEAR(rig.Wrist()[1][3], -0.056F, 1e-6);
    rig.input[0].position[1] -= 0.056F;
    rig.Step(-0.084F);
    EXPECT_TRUE(rig.grip.state.palmCorrected);
    EXPECT_GE(rig.MinimumMargin(), -1e-6);
}

TEST(MotionRigPalm, TravelLimitReportsFailureAndChangingTargetResetsHistory) {
    PalmRig rig;
    rig.grip.settings.palmTravel = 0.019F;
    rig.Step(-0.032F);
    EXPECT_EQ(rig.Step(0.032F), SolveStatus::ClearanceLimited);
    EXPECT_TRUE(rig.grip.state.palmLimited);
    EXPECT_FALSE(rig.grip.state.palmCorrected);
    EXPECT_NEAR(rig.Wrist()[1][3], 0, 1e-6);
    ++rig.motion.entity;
    rig.Step(0.032F);
    EXPECT_FALSE(rig.grip.state.palmLimited);
    EXPECT_FALSE(rig.grip.state.palmCorrected);
}

TEST(MotionRigPalm, EmbeddedStartRecoversWithoutMovingPropAndOptOutPreservesWrist) {
    PalmRig rig;
    rig.Step(-0.004F, 0);
    EXPECT_TRUE(rig.grip.state.palmCorrected);
    EXPECT_FALSE(rig.grip.state.palmLimited);
    EXPECT_GE(rig.MinimumMargin(), -1e-6);
    EXPECT_EQ(rig.plane, -0.004F);
    rig.grip.settings.avoidPalm = false;
    rig.Step(-0.004F);
    EXPECT_FALSE(rig.grip.state.palmCorrected);
    EXPECT_NEAR(rig.Wrist()[1][3], 0, 1e-6);
}

TEST(MotionRigPalm, PreviewZeroDeltaStillClearsContactAndTimedReleaseEases) {
    PalmRig rig;
    rig.grip.settings.response = 12;
    rig.Step(-0.028F, 0);
    rig.Step(0.028F, 0);
    ASSERT_TRUE(rig.grip.state.palmCorrected);
    const double pushed = rig.Wrist()[1][3];
    rig.Step(-0.05F);
    EXPECT_LT(rig.Wrist()[1][3], pushed);
    EXPECT_GT(rig.Wrist()[1][3], 0.0);
    for (int i = 0; i < 70; ++i)
        rig.Step(-0.05F);
    EXPECT_NEAR(rig.Wrist()[1][3], 0, 1e-6);
}

TEST(MotionRigPalm, AFullExtensionPoseSlidesAlongTheReachShellDuringADeepPush) {
    PalmRig rig;
    rig.input[0].position[1] = rig.input[1].position[1] = rig.input[3].position[1] = 0;
    rig.Step(-0.04F);
    for (int i = -39; i <= 70; ++i) {
        rig.Step(static_cast<float>(i) * 0.001F);
        ASSERT_FALSE(rig.grip.state.palmLimited) << i;
        EXPECT_GE(rig.MinimumMargin(), -1e-6) << i;
    }
    EXPECT_GT(rig.Wrist()[1][3], 0.08);
    EXPECT_LT(rig.Wrist()[0][3], 0.46);
}

} // namespace AE::MotionRig
