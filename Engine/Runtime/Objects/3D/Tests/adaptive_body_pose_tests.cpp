// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "adaptive_body_pose.h"

#include <gtest/gtest.h>
#include <limits>
#include <utility>

namespace AE::Scene::Tests {
namespace {
using namespace AdaptiveBodyPose;

Pose Reference() {
    Pose pose{};
    pose[Hips].position={0.F,1.F,0.F};
    for(std::size_t j=S1;j<=S5;++j) pose[j].position={0.F,1.F+.1F*static_cast<float>(j),0.F};
    pose[LC].position={-.12F,1.5F,0.F};
    pose[LU].position={-.22F,1.5F,0.F};
    pose[LF].position={-.36F,1.31F,-.06F};
    pose[LH].position={-.28F,1.27F,-.25F};
    pose[RC].position={.12F,1.5F,0.F};
    pose[RU].position={.22F,1.5F,0.F};
    pose[RF].position={.36F,1.31F,-.06F};
    pose[RH].position={.28F,1.27F,-.25F};
    pose[Neck1].position={0.F,1.6F,0.F};
    pose[Neck2].position={0.F,1.7F,0.F};
    pose[Head].position={0.F,1.8F,0.F};
    return pose;
}
float Distance(const Frame& a,const Frame& b){return Math::Length(a.position-b.position);}
}

TEST(AdaptiveBodyPoseTest, PreservesHipsAndBothArmSegmentLengths) {
    const auto reference=Reference();
    auto base=reference;
    base[Hips].position.x=.015F;
    for(std::size_t j=S1;j<=S5;++j) base[j].position.x=.01F*static_cast<float>(j);
    const auto solved=Solve(base,reference,{},1.F);
    ASSERT_TRUE(solved.has_value());
    EXPECT_EQ(solved->pose[Hips],base[Hips]);
    for(const auto& pair:std::array{std::pair{LU,LF},std::pair{LF,LH},std::pair{RU,RF},std::pair{RF,RH}}){
        EXPECT_NEAR(Distance(solved->pose[pair.first],solved->pose[pair.second]),
                    Distance(reference[pair.first],reference[pair.second]),1.e-4F);
    }
}

TEST(AdaptiveBodyPoseTest, IndependentReferenceFrameAppliesFinitePose) {
    const auto reference=Reference();
    Frame correction{};
    correction.position={.02F,0.F,0.F};
    ASSERT_TRUE(Math::TryMakeAxisAngle({0.F,1.F,0.F},.1F,correction.rotation));
    const auto output=Solve(reference,reference,correction,1.F);
    ASSERT_TRUE(output.has_value());
    EXPECT_EQ(output->pose[Hips],reference[Hips]);
    EXPECT_TRUE(Math::IsFinite(output->pose[Head].rotation));
    EXPECT_GT(std::abs(output->pose[Head].rotation.y),.001F);
}

TEST(AdaptiveBodyPoseTest, RejectsDegenerateAndScaledRig) {
    auto pose=Reference();
    auto bad=pose;
    bad[LF].position=bad[LU].position;
    EXPECT_FALSE(Solve(pose,bad,{},1.F).has_value());
    bad=pose;bad[LC].scale={2.F,1.F,1.F};
    EXPECT_FALSE(Solve(pose,bad,{},1.F).has_value());
    bad=pose;bad[LF].position.x=std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(Solve(pose,bad,{},1.F).has_value());
}
} // namespace AE::Scene::Tests
