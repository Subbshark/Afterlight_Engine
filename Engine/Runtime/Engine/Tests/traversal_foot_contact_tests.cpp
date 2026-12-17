// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "../Internal/traversal_foot_contact.h"
#include <gtest/gtest.h>
#include <limits>

namespace AE::Core {
namespace {
using namespace TraversalFootContact;
constexpr Scene::Entity floor{1,1}, otherFloor{2,1};
constexpr Chain left{1,2,3,4};
constexpr Window first{.20,.51};
constexpr Window second{.70,1.};

struct Marker { std::string_view eventId; double timeSeconds; };

TEST(TraversalFootContact, SourceWindowsRespectSwingAndSecondPlant) {
    const std::array events{Marker{"Plant",.20},Marker{"Release",.51},Marker{"Plant",.70}};
    EXPECT_FALSE(WindowAt(events,1.,.19,"Plant","Release"));
    EXPECT_EQ(WindowAt(events,1.,.20,"Plant","Release"),first);
    EXPECT_FALSE(WindowAt(events,1.,.51,"Plant","Release"));
    EXPECT_EQ(WindowAt(events,1.,.70,"Plant","Release"),second);
    EXPECT_EQ(WindowAt(events,1.,1.,"Plant","Release"),second);
}

TEST(TraversalFootContact, MalformedTrackDoesNotPartiallyEnable) {
    const std::array repeated{Marker{"Plant",.2},Marker{"Plant",.7}};
    const std::array orphan{Marker{"Release",.4}};
    const std::array backwards{Marker{"Plant",.2},Marker{"Release",.1}};
    const std::array badTime{Marker{"Plant",std::numeric_limits<double>::infinity()}};
    EXPECT_FALSE(WindowAt(repeated,1.,.3,"Plant","Release"));
    EXPECT_FALSE(WindowAt(orphan,1.,.3,"Plant","Release"));
    EXPECT_FALSE(WindowAt(backwards,1.,.3,"Plant","Release"));
    EXPECT_FALSE(WindowAt(badTime,1.,.3,"Plant","Release"));
}

class TraversalFootPose : public testing::Test {
protected:
    Scene::Skeleton3DComponent character;
    Scene::ObjectWorldFrame root;
    State state;
    Scene::Entity floorEntity = floor;
    float floorY = .04F;
    Math::Vector3 normal{0,1,0};
    bool found = true;

    TraversalFootPose() {
        root.position = {0,1,0};
        character.bones={{"pelvis",-1,{}},{"thigh",0,{}},{"shin",1,{0,-.45F,.2F}},
            {"ankle",2,{0,-.45F,-.2F}},{"toe",3,{0,-.05F,.1F}}};
        ResetPose();
    }

    void ResetPose() { character.pose.clear(); character.pose=Scene::GetSkeletonCurrentPose(character); }

    Math::Vector3 Toe() const {
        Scene::ObjectWorldFrame toe;
        EXPECT_TRUE(Scene::TryResolveSkeletonBoneWorldFrame(character,left.toe,root,toe));
        return toe.position;
    }

    bool Solve(std::optional<Window> stance, double t, bool active = true, Scene::Entity support = floor) {
        return Apply(character,root,left,state,stance,t,support,active,
            [&](Math::Vector3 point,float depth)->std::optional<SupportHit>{
                if (!found || floorY > point.y || floorY < point.y-depth) return {};
                return SupportHit{floorEntity,{point.x,floorY,point.z},normal};
            });
    }
};

TEST_F(TraversalFootPose, VerifiedToeLocksWithoutMovingRootOrChangingLengths) {
    const auto before = Toe();
    ASSERT_TRUE(Solve(first,.2));
    EXPECT_EQ(Toe(),before);
    root.position.z = -.17F;
    ResetPose();
    const auto kneeOffset = character.pose[2].position;
    const auto ankleOffset = character.pose[3].position;
    const auto capsule = root.position;
    EXPECT_GT(Math::Length(Toe()-before),.16F);
    ASSERT_TRUE(Solve(first,.3));
    EXPECT_LT(Math::Length(Toe()-before),.0001F);
    EXPECT_EQ(root.position,capsule);
    EXPECT_EQ(character.pose[2].position,kneeOffset);
    EXPECT_EQ(character.pose[3].position,ankleOffset);
}

TEST_F(TraversalFootPose, ActiveMarkersDoNotLockAnAirborneOrWallContact) {
    const auto before = Toe();
    found = false;
    EXPECT_FALSE(Solve(first,.2));
    found = true;
    normal = {0,0,1};
    EXPECT_FALSE(Solve(first,.25));
    normal = {0,1,0};
    floorY = -1.F;
    EXPECT_FALSE(Solve(first,.30));
    EXPECT_EQ(Toe(),before);
}

TEST_F(TraversalFootPose, ReleaseAndReplantDoNotReusePriorAnchor) {
    ASSERT_TRUE(Solve(first,.2));
    root.position.z = -.24F;
    ResetPose();
    EXPECT_FALSE(Solve({},.55));
    const auto newToe = Toe();
    ASSERT_TRUE(Solve(second,.70));
    EXPECT_EQ(Toe(),newToe);
    root.position.z = -.33F;
    ResetPose();
    ASSERT_TRUE(Solve(second,.75));
    EXPECT_LT(Math::Length(Toe()-newToe),.0001F);
    ResetPose();
    const auto firstStep = Toe();
    EXPECT_FALSE(Solve(second,.76,false));
    EXPECT_EQ(Toe(),firstStep);
}

TEST_F(TraversalFootPose, LostContactCannotReanchorSameWindowButNextPlantWorks) {
    ASSERT_TRUE(Solve(first,.2));
    root.position.z = -.12F;
    ResetPose();
    const auto authored = Toe();
    found = false; // one-frame loss
    EXPECT_FALSE(Solve(first,.22));
    EXPECT_EQ(Toe(),authored);
    found = true;
    EXPECT_FALSE(Solve(first,.24));
    EXPECT_EQ(Toe(),authored);
    EXPECT_TRUE(state.released);
    EXPECT_FALSE(Solve({},.55));
    ASSERT_TRUE(Solve(second,.70));
    root.position.z -= .05F;
    ResetPose();
    ASSERT_TRUE(Solve(second,.75));
    EXPECT_LT(Math::Length(Toe()-authored),.0001F);
}

TEST_F(TraversalFootPose, EarlyMissBeforeCaptureCanAcquireLaterInSameWindow) {
    found = false;
    EXPECT_FALSE(Solve(first,.20));
    EXPECT_FALSE(state.released);
    found = true;
    EXPECT_TRUE(Solve(first,.24));
    EXPECT_EQ(state.previousSample,.24);
}

TEST_F(TraversalFootPose, DifferentColliderCannotReplaceTheAlreadyCapturedSupport) {
    ASSERT_TRUE(Solve(first,.2));
    root.position.z = -.12F;
    ResetPose();
    const auto authored = Toe();
    floorEntity = otherFloor;
    EXPECT_FALSE(Solve(first,.22, true, otherFloor));
    EXPECT_EQ(Toe(),authored);
    EXPECT_TRUE(state.released);
}

TEST_F(TraversalFootPose, ShrinkingSupportDoesNotPullLeg) {
    ASSERT_TRUE(Solve(first,.2));
    root.position.z = -.12F;
    ResetPose();
    const auto authored = Toe();
    floorY -= .015F;
    ASSERT_TRUE(Solve(first,.26));
    ResetPose();
    floorY -= .015F;
    EXPECT_FALSE(Solve(first,.28)); // cumulative support change, not per-frame drift
    EXPECT_EQ(Toe(),authored);
}

TEST_F(TraversalFootPose, ExcessiveCorrectionLeavesAuthoredPose) {
    ASSERT_TRUE(Solve(first,.2));
    root.position.z = -.40F;
    ResetPose();
    const auto authored = Toe();
    EXPECT_FALSE(Solve(first,.23));
    EXPECT_EQ(Toe(),authored);
    EXPECT_TRUE(state.released);
    root.position.z = -.12F;
    ResetPose();
    EXPECT_FALSE(Solve(first,.24));
}
} // namespace
} // namespace AE::Core
