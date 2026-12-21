// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "trajectory_ribbon.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

namespace AE::Editor {
namespace {

using Vec3=Math::Vector3;

AE::Scene::SwingFloorOverlay Path() {
    AE::Scene::SwingFloorOverlay path;
    path.valid=true;
    path.pastCount=3;
    for(std::size_t i=0;i<path.points.size();++i) {
        const float z=-.3F*static_cast<float>(i+1);
        path.points[i]={.15F*z*z,0,z};
        path.query[i]={.10F*static_cast<float>(i+1),path.points[i].x,-z,-8.F*static_cast<float>(i)};
        path.stageRows[i]=static_cast<int>(i+30);
    }
    for(std::size_t i=0;i<path.pastCount;++i) path.past[i]={0,0,.3F*static_cast<float>(i+1)};
    return path;
}

TEST(TrajectoryRibbon, DrawsOneContinuousPastAndKeepsAllFiveStageMarkers) {
    const auto path=Path();
    auto input=path;
    std::vector<TrajectoryRibbonTriangle> mesh;
    AppendTrajectoryRibbon(input,[](Vec3 p) -> std::optional<TrajectoryFloorHit> {
        return TrajectoryFloorHit{{p.x,0,p.z},{0,1,0}};
    },mesh);
    EXPECT_EQ(input,path);
    for(const auto& t:mesh) if(t.color.x==.24F) {
        const float width=std::max({t.a.x,t.b.x,t.c.x})-std::min({t.a.x,t.b.x,t.c.x});
        EXPECT_NEAR(width,.010F,.0001F);
    }
    for(const auto& point:path.points) {
        EXPECT_EQ(std::ranges::count_if(mesh,[&](const auto& t) {
            if (t.color.x!=.99F) return false;
            const auto inside=[&](Vec3 p) {
                const float d=std::hypot(p.x-point.x,p.z-point.z);
                return d>=.051F && d<=.071F;
            };
            return inside(t.a) && inside(t.b) && inside(t.c);
        }),24);
    }
    for (float z=.02F;z<.9F;z+=.02F) {
        EXPECT_TRUE(std::ranges::any_of(mesh,[&](const auto& t) {
            return t.color.x==.24F && std::min({t.a.z,t.b.z,t.c.z})<=z &&
                std::max({t.a.z,t.b.z,t.c.z})>=z;
        })) << z;
    }
}

TEST(TrajectoryRibbon, DrapesEachRailOnTheRampAndBreaksOverMissingSupport) {
    const auto path=Path();
    std::vector<TrajectoryRibbonTriangle> mesh;
    AppendTrajectoryRibbon(path,[](Vec3 p) -> std::optional<TrajectoryFloorHit> {
        if(p.z<-.49F && p.z>-.83F) return std::nullopt;
        return TrajectoryFloorHit{{p.x,p.z*.25F,p.z},Math::Normalize(Vec3{0,1,-.25F})};
    },mesh);
    ASSERT_FALSE(mesh.empty());
    for(const auto& t:mesh) {
        for(const Vec3 p:{t.a,t.b,t.c}) EXPECT_NEAR(p.y-p.z*.25F,.01855F,.001F);
        EXPECT_FALSE(std::min({t.a.z,t.b.z,t.c.z})<-.83F && std::max({t.a.z,t.b.z,t.c.z})>-.49F);
    }
}

TEST(TrajectoryRibbon, LeavesFlaggedNoFloorPointUnmarkedAndRejectsVerticalSurfaces) {
    auto path=Path();
    path.kinds[2]=AE::Scene::SwingFloorKind::NoFloor;
    std::vector<TrajectoryRibbonTriangle> mesh;
    AppendTrajectoryRibbon(path,[](Vec3 p) -> std::optional<TrajectoryFloorHit> {
        return TrajectoryFloorHit{{p.x,0,p.z},{0,1,0}};
    },mesh);
    const auto skipped=path.points[2];
    EXPECT_FALSE(std::ranges::any_of(mesh,[&](const auto& t) {
        return t.color.x==.99F && std::hypot(t.a.x-skipped.x,t.a.z-skipped.z)<.071F;
    }));
    mesh.clear();
    AppendTrajectoryRibbon(path,[](Vec3 p) -> std::optional<TrajectoryFloorHit> {
        return TrajectoryFloorHit{p,{1,0,0}};
    },mesh);
    EXPECT_TRUE(mesh.empty());
}
TEST(TrajectoryRibbon, AmberIsReservedForTheBlockedCross) {
    auto path=Path();
    path.kinds[2]=AE::Scene::SwingFloorKind::Blocked;
    std::vector<TrajectoryRibbonTriangle> mesh;
    AppendTrajectoryRibbon(path,[](Vec3 p) -> std::optional<TrajectoryFloorHit> {
        return TrajectoryFloorHit{{p.x,0,p.z},{0,1,0}};
    },mesh);
    const auto p=path.points[2];
    int crosses=0;
    for(const auto& t:mesh) {
        if(t.color.x!=1.F || t.color.z!=.27F) continue;
        ++crosses;
        for(Vec3 v:{t.a,t.b,t.c}) EXPECT_LT(std::hypot(v.x-p.x,v.z-p.z),.11F);
    }
    EXPECT_EQ(crosses,4);
}
} // namespace
} // namespace AE::Editor
