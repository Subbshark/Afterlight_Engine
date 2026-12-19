// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "../Internal/airborne_ledge_catch.h"
#include <gtest/gtest.h>
#include <limits>

namespace AE::Core {
namespace {

TEST(AirborneLedgeCatch, ExplicitMarkerIsUniqueAndInsideClip) {
    struct Marker { std::string_view eventId; double timeSeconds; };
    const std::array good{Marker{"Other",.1},Marker{"Catch Hold",.42}};
    EXPECT_FLOAT_EQ(AirborneLedgeCatch::HoldSeconds(good,.81).value(),.42F);
    EXPECT_FALSE(AirborneLedgeCatch::HoldSeconds(std::array{good[0]},.81));
    EXPECT_FALSE(AirborneLedgeCatch::HoldSeconds(std::array{good[1],good[1]},.81));
    EXPECT_FALSE(AirborneLedgeCatch::HoldSeconds(good,.42));
    EXPECT_FALSE(AirborneLedgeCatch::HoldSeconds(
        std::array{Marker{"Catch Hold",std::numeric_limits<double>::quiet_NaN()}},.81));
}

TEST(AirborneLedgeCatch, GroundedAndRisingAreNotCatchCandidates) {
    EXPECT_FALSE(AirborneLedgeCatch::CanAttempt(true,-1.F));
    EXPECT_FALSE(AirborneLedgeCatch::CanAttempt(false,1.F));
    EXPECT_FALSE(AirborneLedgeCatch::CanAttempt(false,std::numeric_limits<float>::infinity()));
    EXPECT_TRUE(AirborneLedgeCatch::CanAttempt(false,-1.F));
}

TEST(AirborneLedgeCatch, HoldCenterStaysOutsideFaceAndRefusesFarLedges) {
    using AirborneLedgeCatch::FitCenter;
    const Math::Vector3 start{0,1.22F,-3.30F};
    const Math::Vector3 facing{0,0,-1};
    const auto center=FitCenter(start,facing,{0,1.84F,-3.80F},.29F,1.95F,.72F);
    ASSERT_TRUE(center);
    EXPECT_NEAR(center->y,1.257F,1.e-5F);
    EXPECT_NEAR(center->z,-3.475F,1.e-5F);
    EXPECT_FALSE(FitCenter(start,facing,{0,1.8F,-4.19F},.29F,1.95F,.72F));
    EXPECT_FALSE(FitCenter(start,facing,{0,2.4F,-3.8F},.29F,2.60F,.72F));
    EXPECT_FALSE(FitCenter(start,facing,{0,1.8F,-3.41F},.29F,1.95F,.72F));
}

TEST(AirborneLedgeCatch, ApproachDoesNotJumpToHoldAndSettlesWithoutOvershoot) {
    Scene::AnimationLowVault v;
    v.start={0,1.3F,-3.3F};
    v.landing={0,1.2F,-3.5F};
    using AirborneLedgeCatch::CenterAt;
    EXPECT_EQ(CenterAt(v,0.F),v.start);
    EXPECT_EQ(CenterAt(v,1.F),v.landing);
    EXPECT_EQ(CenterAt(v,2.F),v.landing);
    EXPECT_LT(Math::Length(CenterAt(v,1.F/12.F)-v.start),.005F);
    EXPECT_LT(Math::Length(CenterAt(v,1.F)-CenterAt(v,11.F/12.F)),.005F);
    EXPECT_NEAR(CenterAt(v,.5F).z,-3.4F,1.e-5F);
}

TEST(AirborneLedgeCatch, ArrivalVelocityKeepsApproachMonotonic) {
    Scene::AnimationLowVault v;
    v.start={0,1.3F,-3.3F};
    v.landing={0,1.3F,-3.5F};
    v.catchEntrySlope=2.5F;
    float previous=v.start.z;
    for (int i=1;i<=100;++i) {
        const float z=AirborneLedgeCatch::CenterAt(v,static_cast<float>(i)/100.F).z;
        EXPECT_LE(z,previous);
        EXPECT_GE(z,v.landing.z);
        previous=z;
    }
    EXPECT_FLOAT_EQ(previous,v.landing.z);
}

TEST(AirborneLedgeCatch, ABlockedBodySweepCannotReachAnOtherwiseValidHold) {
    class World final : public Scene::ICharacterWorldQuery {
    public:
        bool blocked=true;
        Math::Vector3 GetCenter() const override { return {0,1.22F,-3.30F}; }
        std::vector<Scene::CharacterSlideCollision> GetOverlapsAt(const Math::Vector3&) const override {
            return {};
        }
        std::optional<Scene::CharacterSlideCollision> Sweep(
            const Math::Vector3& p,const Math::Vector3& delta,float) const override {
            if (!blocked) return {};
            Scene::CharacterSlideCollision hit;
            hit.position=p+delta*.4F;
            return hit;
        }
        Math::Vector3 GetSurfaceVelocity(Scene::Entity) const override { return {}; }
        std::optional<Math::Vector3> TryGetEntityCenter(Scene::Entity) const override { return {}; }
    } world;
    const auto end=AirborneLedgeCatch::FitCenter(world.GetCenter(),{0,0,-1},{0,1.84F,-3.8F},
        .29F,1.95F,.72F);
    ASSERT_TRUE(end);
    std::optional<Math::Vector3> stop;
    EXPECT_FALSE(LowVault::Clear(world,world.GetCenter(),*end,&stop));
    ASSERT_TRUE(stop);
    EXPECT_GT(stop->z,end->z);
    world.blocked=false;
    EXPECT_TRUE(LowVault::Clear(world,world.GetCenter(),*end));
}

TEST(AirborneLedgeCatch, BothAuthoredWristsHoldAndUnreachableWristFails) {
    Scene::Skeleton3DComponent s;
    s.bones={{"chest",-1,{}},{"left",0,{-.2F,0,0}},{"elbow L",1,{0,0,-.36F}},
             {"wrist L",2,{0,-.18F,-.3F}},{"right",0,{.2F,0,0}},
             {"elbow R",4,{0,0,-.36F}},{"wrist R",5,{0,-.18F,-.3F}}};
    s.pose=Scene::GetSkeletonCurrentPose(s);
    Scene::AnimationLowVault v;
    v.duration=.20F;
    v.time=v.duration;
    for (const auto& b:s.pose) {
        v.catchPose.push_back({b.position,b.rotation,b.scale});
        v.catchEntryPose.push_back({b.position,b.rotation,b.scale});
    }
    v.gripHands={*MantleContact::ResolveHand(s,"wrist L"),*MantleContact::ResolveHand(s,"wrist R")};
    v.gripHands[0].position={-.2F,-.15F,-.54F};
    v.gripHands[1].position={.2F,-.15F,-.54F};
    ASSERT_TRUE(AirborneLedgeCatch::ApplyPose(s,{},v));
    for (const auto& h:v.gripHands) {
        Scene::ObjectWorldFrame wrist;
        ASSERT_TRUE(Scene::TryResolveSkeletonBoneWorldFrame(s,h.wrist,{},wrist));
        EXPECT_LT(Math::Length(wrist.position-h.position),.0001F);
    }
    v.gripHands[1].position.z=-2.F;
    EXPECT_FALSE(AirborneLedgeCatch::ApplyPose(s,{},v));
}
}
}
