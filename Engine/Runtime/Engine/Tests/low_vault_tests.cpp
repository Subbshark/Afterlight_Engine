// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "../Internal/low_vault.h"
#include <gtest/gtest.h>
#include <limits>
#include <utility>
#include <vector>

namespace AE::Core {
namespace {
using Math::Aabb;
using Math::Vector3;
using Scene::Entity;
constexpr Entity floorId{10,1}, barrierId{11,1}, ceilingId{12,1}, blockerId{13,1};
class VaultWorld final : public Scene::ICharacterWorldQuery {
public:
    explicit VaultWorld(float depth) {
        boxes = {
            {floorId,{{-2,-.2F,-4},{2,0,2}}},
            {barrierId,{{-.7F,0,-.75F-depth},{.7F,.56F,-.75F}}}
        };
    }
    Vector3 half{.21F,.81F,.21F};
    Vector3 center{0,.811F,0};
    bool footing = true;
    std::vector<std::pair<Entity,Aabb>> boxes;
    Vector3 GetCenter() const override { return center; }
    std::vector<Scene::CharacterSlideCollision> GetOverlapsAt(const Vector3& p) const override {
        std::vector<Scene::CharacterSlideCollision> hits;
        for (const auto& [id,box] : boxes)
            if (Aabb::FromCenterExtents(p,half).Intersects(box)) {
                Scene::CharacterSlideCollision hit;
                hit.entity = id;
                hits.push_back(hit);
            }
        return hits;
    }
    std::optional<Scene::CharacterSlideCollision> Sweep(const Vector3& p,const Vector3& m,float margin) const override {
        std::optional<Scene::CharacterSlideCollision> best;
        for (const auto& [id,box] : boxes) {
            const auto hit = Math::SweepAabb(Aabb::FromCenterExtents(p,half),m,box);
            if (!hit) continue;
            Scene::CharacterSlideCollision c;
            c.entity=id;
            c.normal=-hit->normal;
            c.travel=std::max(0.F,hit->time*std::sqrt(Math::LengthSquared(m))-margin);
            if (!best || c.travel < best->travel) best=c;
        }
        return best;
    }
    Vector3 GetSurfaceVelocity(Entity) const override { return {}; }
    std::optional<Vector3> TryGetEntityCenter(Entity) const override { return std::nullopt; }
    std::optional<Scene::AnimationLowVault> Plan(LowVault::Settings s={}, bool mantle=false) const {
        return LowVault::Plan(*this,half,{0,0,-1},s,[&](Entity e)->std::optional<Aabb>{
            for (const auto& [id,b] : boxes) if (id==e) return b;
            return std::nullopt;
        },[&](Entity e,Vector3,Vector3){ return footing && (e==floorId || (mantle && e==barrierId)); },mantle);
    }
};

TEST(LowVaultTest, TheSameRouteGeneratorAdaptsToTwoObstacleDepths) {
    const auto thin=VaultWorld(.24F).Plan(), deep=VaultWorld(.82F).Plan();
    ASSERT_TRUE(thin);
    ASSERT_TRUE(deep);
    EXPECT_NEAR(thin->landing.z - deep->landing.z,.58F,.001F);
    EXPECT_EQ(thin->support,floorId);
    EXPECT_EQ(thin->obstacle,barrierId);
    EXPECT_NEAR(thin->apexY-.81F,.66F,.001F);
    EXPECT_EQ(LowVault::At(*thin,0),thin->start);
    EXPECT_NEAR(Math::LengthSquared(LowVault::At(*deep,1)-deep->landing),0.F,.00001F);
}

TEST(LowVaultTest, CanLiftWhenStandingRightAgainstTheBarrier) {
    VaultWorld world(.28F);
    world.center.z=-.539F;
    const auto v=world.Plan();
    ASSERT_TRUE(v);
    EXPECT_NEAR(v->landing.z,-1.38F,.001F);
}

TEST(LowVaultTest, RefusesHighWideOrMissingObstacles) {
    VaultWorld tooHigh(.40F);
    tooHigh.boxes[1].second.max.y=1.5F;
    EXPECT_FALSE(tooHigh.Plan());
    EXPECT_FALSE(VaultWorld(1.25F).Plan());
    tooHigh.boxes.pop_back();
    EXPECT_FALSE(tooHigh.Plan());
}

TEST(LowVaultTest, SelectsMantleOnlyWithAnAuthoredClipAndRoomOnTop) {
    VaultWorld ledge(.90F);
    ledge.boxes[1].second.max.y=1.24F;
    EXPECT_FALSE(ledge.Plan());
    const auto up=ledge.Plan({},true);
    ASSERT_TRUE(up);
    EXPECT_EQ(up->support,barrierId);
    EXPECT_NEAR(up->landing.y,.81F+1.24F+2*LowVault::kSkin,.001F);
    ledge.boxes[1].second.max.y=2.1F;
    EXPECT_FALSE(ledge.Plan({},true));
    VaultWorld skinny(.22F);
    skinny.boxes[1].second.max.y=1.24F;
    EXPECT_FALSE(skinny.Plan({},true));
}

TEST(LowVaultTest, RefusesCeilingThatOnlyTheFullBodyWouldTouch) {
    VaultWorld world(.35F);
    world.boxes.push_back({ceilingId,{{-2,1.97F,-3},{2,2.15F,1}}});
    EXPECT_FALSE(world.Plan());
}

TEST(LowVaultTest, RefusesWallOverLandingAndUnstableFootprint) {
    VaultWorld world(.33F);
    world.boxes.push_back({blockerId,{{-.4F,0,-1.8F},{.4F,1.3F,-1.22F}}});
    EXPECT_FALSE(world.Plan());
    world.boxes.pop_back();
    world.footing=false;
    EXPECT_FALSE(world.Plan());
}

TEST(LowVaultTest, LiveRecheckFindsObjectThatEnteredAPreviouslyClearRoute) {
    VaultWorld world(.35F);
    const auto v=world.Plan();
    ASSERT_TRUE(v);
    auto from=LowVault::At(*v,.45F), to=LowVault::At(*v,.52F);
    EXPECT_TRUE(LowVault::Clear(world,from,to));
    world.boxes.push_back({blockerId,{{-.4F,1.2F,to.z-.30F},{.4F,2.2F,to.z-.18F}}});
    EXPECT_FALSE(LowVault::Clear(world,from,to));
}

TEST(LowVaultTest, RefusesInvalidParameters) {
    LowVault::Settings s;
    s.duration=std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(VaultWorld(.4F).Plan(s));
    s={};
    s.minHeight=s.maxHeight+1;
    EXPECT_FALSE(VaultWorld(.4F).Plan(s));
}
}
}
