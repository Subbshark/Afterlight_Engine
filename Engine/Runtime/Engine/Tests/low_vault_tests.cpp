// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "../Internal/low_vault.h"
#include "../Internal/mantle_contact.h"
#include "../Internal/mantle_root_route.h"
#include "ae_graph.h"
#include "native_plugin_host.h"
#include "plugin_service_registry.h"
#include <gtest/gtest.h>
#include <limits>
#include <utility>
#include <vector>

namespace AE::PluginRuntime { const AeGraphService* GraphServiceTable() noexcept; }

#ifdef AE_MOTIONWARPING_LIBRARY_PATH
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
    Vector3 center{0,.811F,-.46F};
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
            c.position=p+m*hit->time;
            c.travel=std::max(0.F,hit->time*std::sqrt(Math::LengthSquared(m))-margin);
            if (!best || c.travel < best->travel) best=c;
        }
        return best;
    }
    Vector3 GetSurfaceVelocity(Entity) const override { return {}; }
    std::optional<Vector3> TryGetEntityCenter(Entity) const override { return std::nullopt; }
    std::optional<Scene::AnimationLowVault> Plan(
            std::optional<std::pair<const char*,float>> setting={},
            bool mantle=false, Scene::TraversalDebugTrace* trace=nullptr) const {
        Plugins::PluginServiceRegistry services;
        if (!services.Register(AE_SERVICE_GRAPH,PluginRuntime::GraphServiceTable(),AE_CAPABILITY_RUNTIME_GRAPH)) {
            ADD_FAILURE() << "Cannot register runtime graph service"; return std::nullopt;
        }
        Plugins::NativePluginRegistry registry;
        Plugins::NativePluginHost host(registry,&services);
        const auto loaded=host.Load(AE_MOTIONWARPING_LIBRARY_PATH);
        if (!loaded.IsLoaded()) { ADD_FAILURE() << loaded.message; return std::nullopt; }
        auto type=Scene::AnimationExternalNodes().Find("motionwarping.low_vault");
        Scene::AnimationGraphNode node;
        if (!type || !Scene::InitializeAnimationExternalNode(node,"motionwarping.low_vault")) {
            ADD_FAILURE() << "Missing traversal node"; return std::nullopt;
        }
        if (setting) {
            const auto field=std::find_if(node.externalParameters.begin(),node.externalParameters.end(),
                [&](const auto& x){return x.name==setting->first;});
            if (field==node.externalParameters.end()) { ADD_FAILURE() << setting->first; return std::nullopt; }
            field->value=setting->second;
        }
        const auto bounds=[&](Entity e)->std::optional<Aabb>{
            for (const auto& [id,b] : boxes) if (id==e) return b;
            return std::nullopt;
        };
        const auto support=[&](Entity e,Vector3,Vector3){ return footing && (e==floorId || (mantle && e==barrierId)); };
        const Scene::AnimationCharacterRouteRequest request{center,half,{0,0,-1},mantle,
            [&](Vector3 p){return !GetOverlapsAt(p).empty();},
            [&](Vector3 p,Vector3 step,float skin)->std::optional<Scene::AnimationCharacterRouteHit>{
                const auto h=Sweep(p,step,skin);
                return h ? std::optional{Scene::AnimationCharacterRouteHit{h->entity,h->position,h->normal,h->travel}}
                         : std::nullopt;
            },
            [&](Entity e)->std::optional<std::array<Vector3,2>>{
                const auto b=bounds(e); return b ? std::optional{std::array{b->min,b->max}} : std::nullopt;
            },support};
        return LowVault::CheckProposal(*this,request,type->PlanCharacterRoute(node,request),
            type->RouteCurve(node),bounds,support,nullptr,trace);
    }
};

TEST(LowVaultTest, DetectsBeforeStartingAndKeepsTheCharacterOnTheNormalApproach) {
    for (float depth : {.24F,.55F,.82F}) {
        VaultWorld world(depth);
        world.center.z=0.F;
        Scene::TraversalDebugTrace trace;
        EXPECT_FALSE(world.Plan({},false,&trace));
        EXPECT_EQ(trace.state,Scene::TraversalDebugState::Refused);
        ASSERT_TRUE(trace.obstacleCenter);
        EXPECT_NEAR(trace.obstacleCenter->z,-.75F-depth*.5F,.001F);
        EXPECT_TRUE(trace.path.empty());
        world.center.z=-.46F;
        EXPECT_TRUE(world.Plan());
    }
}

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

TEST(LowVaultTest, PluginRouteCurveCanDelayTravelButCannotBypassClearance) {
    const VaultWorld world(.28F);
    const auto preset=world.Plan();
    const auto later=world.Plan(std::pair{"travel_start",.42F});
    ASSERT_TRUE(preset);
    ASSERT_TRUE(later);
    EXPECT_NE(LowVault::At(*preset,.4F).z,preset->start.z);
    EXPECT_EQ(LowVault::At(*later,.4F).z,later->start.z);
    EXPECT_EQ(LowVault::At(*later,1.F),later->landing);

    Scene::TraversalDebugTrace trace;
    EXPECT_FALSE(world.Plan(std::pair{"travel_start",.90F},false,&trace));
    EXPECT_EQ(trace.state,Scene::TraversalDebugState::Refused);
    EXPECT_FALSE(world.Plan(std::pair{"rise_end",.74F}));
}

TEST(LowVaultTest, ContactAndOverlayFollowTheLoadedPlugin) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register(AE_SERVICE_GRAPH,PluginRuntime::GraphServiceTable(),AE_CAPABILITY_RUNTIME_GRAPH));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry,&services);
    ASSERT_TRUE(host.Load(AE_MOTIONWARPING_LIBRARY_PATH).IsLoaded());
    const auto type=Scene::AnimationExternalNodes().Find("motionwarping.low_vault");
    Scene::AnimationGraphNode node;
    ASSERT_TRUE(type && Scene::InitializeAnimationExternalNode(node,"motionwarping.low_vault"));

    int probes=0;
    bool wrongTop=false;
    const Scene::AnimationSurfaceContactRequest request{barrierId,{0,.81F,0},{0,0,-1},{.18F,1.28F,-.7F},1.24F,1.4F,
        [&](Vector3 origin,Vector3 direction,float distance)->std::optional<Scene::AnimationSurfaceHit> {
            ++probes;
            EXPECT_FLOAT_EQ(origin.x,.18F);
            if (direction.y<-.5F) {
                EXPECT_NEAR(origin.z,-.76F,.001F);
                EXPECT_FLOAT_EQ(distance,.08F);
                return Scene::AnimationSurfaceHit{wrongTop ? floorId : barrierId,{origin.x,1.24F,origin.z},{0,1,0}};
            }
            EXPECT_NEAR(origin.y,1.20F,.001F);
            EXPECT_FLOAT_EQ(distance,1.4F);
            return Scene::AnimationSurfaceHit{barrierId,{origin.x,origin.y,-.70F},{0,0,1}};
        }};
    const auto point=type->SurfaceContact(node,request);
    ASSERT_TRUE(point);
    EXPECT_NEAR(point->y,1.28F,.001F);
    EXPECT_EQ(probes,2);
    wrongTop=true;
    EXPECT_FALSE(type->SurfaceContact(node,request));
    EXPECT_EQ(probes,4);

    Scene::TraversalDebugTrace trace;
    trace.state=Scene::TraversalDebugState::Refused;
    trace.reason="Route blocked";
    trace.blockedCenter=Vector3{0,1,0};
    trace.path={{0,0,0},{0,1,0}};
    trace.halfExtents={.3F,.8F,.3F};
    const auto overlay=type->RouteOverlay(trace);
    EXPECT_EQ(overlay.title.text,"TRAVERSAL  /  REFUSED");
    EXPECT_EQ(overlay.title.tone,Scene::AnimationOverlayTone::Error);
    ASSERT_EQ(overlay.labels.size(),1U);
    EXPECT_EQ(overlay.labels.front().text,"Route blocked");
    ASSERT_EQ(overlay.commands.size(),3U);
    EXPECT_EQ(overlay.commands.back().kind,Scene::AnimationOverlayCommand::Kind::Cross);
    EXPECT_TRUE(host.Unload("ae.motionwarping"));
    EXPECT_TRUE(type->RouteOverlay(trace).commands.empty());
    EXPECT_FALSE(type->SurfaceContact(node,request));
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

TEST(LowVaultTest, DebugTraceUsesTheSameMeasuredRoute) {
    VaultWorld world(.50F);
    Scene::TraversalDebugTrace trace;
    const auto plain = world.Plan();
    const auto inspected = world.Plan({},false,&trace);
    ASSERT_TRUE(plain);
    EXPECT_EQ(inspected,plain);
    EXPECT_TRUE(trace.probed);
    EXPECT_EQ(trace.state,Scene::TraversalDebugState::Flying);
    EXPECT_EQ(trace.obstacleCenter,world.boxes[1].second.GetCenter());
    EXPECT_EQ(trace.obstacleHalf,world.boxes[1].second.GetExtents());
    EXPECT_EQ(trace.landingCenter,plain->landing);
    ASSERT_GE(trace.path.size(),33U);
    EXPECT_EQ(trace.path.front(),plain->start);
    EXPECT_NEAR(Math::LengthSquared(trace.path.back()-plain->landing),0.F,.00001F);
    EXPECT_FALSE(trace.blockedCenter.has_value());
}

TEST(LowVaultTest, BlockedTraceKeepsCandidateButDoesNotInventACompletePath) {
    VaultWorld world(.33F);
    world.boxes.push_back({blockerId,{{-.4F,0,-1.8F},{.4F,1.3F,-1.22F}}});
    Scene::TraversalDebugTrace trace;
    EXPECT_FALSE(world.Plan({},false,&trace));
    EXPECT_EQ(trace.state,Scene::TraversalDebugState::Refused);
    EXPECT_EQ(trace.obstacleCenter,world.boxes[1].second.GetCenter());
    EXPECT_TRUE(trace.blockedCenter.has_value());
    EXPECT_FALSE(trace.reason.empty());
    EXPECT_LT(trace.path.size(),37U);
}

TEST(LowVaultTest, UnsupportedLandingDoesNotDrawUnqueriedRouteSegments) {
    VaultWorld world(.33F);
    world.footing = false;
    Scene::TraversalDebugTrace trace;
    EXPECT_FALSE(world.Plan({},false,&trace));
    EXPECT_EQ(trace.state,Scene::TraversalDebugState::Refused);
    EXPECT_TRUE(trace.landingCenter.has_value());
    EXPECT_TRUE(trace.blockedCenter.has_value());
    EXPECT_TRUE(trace.path.empty());
}

TEST(LowVaultTest, BlockedSweepCanReturnTheLastActualQueryLocation) {
    VaultWorld world(.35F);
    const auto v=world.Plan();
    ASSERT_TRUE(v);
    const auto a=LowVault::At(*v,.43F), b=LowVault::At(*v,.64F);
    world.boxes.push_back({blockerId,{{-.4F,1.2F,b.z-.26F},{.4F,2.4F,b.z-.12F}}});
    std::optional<Vector3> stop;
    ASSERT_FALSE(LowVault::Clear(world,a,b,&stop));
    ASSERT_TRUE(stop);
    EXPECT_LE(stop->z,a.z);
    EXPECT_GE(stop->z,b.z);
}

TEST(LowVaultTest, RefusesInvalidParameters) {
    EXPECT_FALSE(VaultWorld(.4F).Plan(std::pair{"duration",std::numeric_limits<float>::quiet_NaN()}));
    EXPECT_FALSE(VaultWorld(.4F).Plan(std::pair{"min_height",1.85F}));
}
}
}

namespace AE::Core {
namespace {

TEST(MantleContactTest, SmoothBlendKeepsWorldContactUntilRelease) {
    const MantleContact::Window w{.2F,.4F,.1F};
    EXPECT_FLOAT_EQ(w.Weight(.05F),0.F);
    EXPECT_NEAR(w.Weight(.15F),.5F,.0001F);
    EXPECT_FLOAT_EQ(w.Weight(.2F),1.F);
    EXPECT_FLOAT_EQ(w.Weight(.4F),1.F);
    EXPECT_NEAR(w.Weight(.45F),.5F,.0001F);
    EXPECT_FLOAT_EQ(w.Weight(.51F),0.F);
}

TEST(MantleContactTest, CapsuleDoesNotBeginLiftingUntilFullPlant) {
    auto v = VaultWorld(.25F).Plan();
    ASSERT_TRUE(v);
    const auto old = *v;
    v->gripStart = .25F;
    EXPECT_EQ(LowVault::At(*v,.25F),v->start);
    EXPECT_GT(LowVault::At(*v,.30F).y,v->start.y);
    EXPECT_NEAR(Math::Length(LowVault::At(*v,.625F)-LowVault::At(old,.5F)),0.F,.0001F);
    EXPECT_EQ(LowVault::At(*v,1.F),LowVault::At(old,1.F));
}

Scene::Skeleton3DComponent TwoArms() {
    Scene::Skeleton3DComponent s;
    s.bones = {{"chest",-1,{}}, {"left",0,{-.2F,0,0}}, {"elbow L",1,{0,0,-.36F}},
               {"wrist L",2,{0,-.18F,-.3F}}, {"right",0,{.2F,0,0}},
               {"elbow R",4,{0,0,-.36F}}, {"wrist R",5,{0,-.18F,-.3F}}};
    s.pose = Scene::GetSkeletonCurrentPose(s);
    return s;
}

TEST(PoseContactTest, GenericSolverSupportsOneContactAndRejectsCompetingEdits) {
    auto bones=TwoArms();
    const auto original=bones.pose;
    const PoseContact::Lock first{1,2,3,{-.2F,-.15F,-.54F},{}};
    const std::array duplicate{first,first};
    float error=0;
    EXPECT_FALSE(PoseContact::Apply(bones,{},duplicate,1.F,&error));
    EXPECT_FLOAT_EQ(error,0.F);
    for (std::size_t i=0;i<original.size();++i) EXPECT_EQ(bones.pose[i].rotation,original[i].rotation);
    const std::array single{first};
    ASSERT_TRUE(PoseContact::Apply(bones,{},single,1.F,&error));
    Scene::ObjectWorldFrame tip;
    ASSERT_TRUE(Scene::TryResolveSkeletonBoneWorldFrame(bones,3,{},tip));
    EXPECT_NEAR(Math::Length(tip.position-first.position),0.F,1.e-4F);
    EXPECT_EQ(bones.pose[4].rotation,original[4].rotation);
}

TEST(MantleContactTest, ContactsStayFixedAsBodyRisesWithoutAlteringArmLengths) {
    const auto base = TwoArms();
    Scene::AnimationLowVault v;
    v.gripStart = .2F; v.gripEnd = .45F; v.gripBlend = .12F;
    const auto left = MantleContact::ResolveHand(base,"wrist L");
    const auto right = MantleContact::ResolveHand(base,"wrist R");
    ASSERT_TRUE(left && right);
    v.gripHands = {*left,*right};
    v.gripHands[0].position = {-.2F,-.15F,-.54F};
    v.gripHands[1].position = {.2F,-.15F,-.54F};
    for (float n : {0.F,.06F,.15F,.25F}) {
        auto arm = base;
        const Scene::ObjectWorldFrame body{{0,n,0}};
        ASSERT_TRUE(MantleContact::Apply(arm,body,v,.35F));
        for (const auto& hand : v.gripHands) {
            Scene::ObjectWorldFrame wrist, elbow, shoulder;
            ASSERT_TRUE(Scene::TryResolveSkeletonBoneWorldFrame(arm,hand.wrist,body,wrist));
            ASSERT_TRUE(Scene::TryResolveSkeletonBoneWorldFrame(arm,hand.elbow,body,elbow));
            ASSERT_TRUE(Scene::TryResolveSkeletonBoneWorldFrame(arm,hand.shoulder,body,shoulder));
            EXPECT_NEAR(Math::Length(wrist.position-hand.position),0.F,1.e-4F);
            EXPECT_NEAR(Math::Length(elbow.position-shoulder.position),.36F,1.e-4F);
            EXPECT_NEAR(Math::Length(wrist.position-elbow.position),std::hypot(.18F,.3F),1.e-4F);
        }
    }
}

TEST(MantleContactTest, UnreachableHandDoesNotPartiallyWritePoseAndReleaseRestoresClip) {
    auto arms = TwoArms();
    const auto original = arms.pose;
    Scene::AnimationLowVault v;
    v.gripStart = .2F; v.gripEnd = .45F; v.gripBlend = .12F;
    v.gripHands = {*MantleContact::ResolveHand(arms,"wrist L"),*MantleContact::ResolveHand(arms,"wrist R")};
    v.gripHands[0].position = {-.2F,-.15F,-.55F};
    v.gripHands[1].position = {.2F,0,-5.F};
    EXPECT_FALSE(MantleContact::Apply(arms,{},v,.25F));
    EXPECT_TRUE(MantleContact::Apply(arms,{},v,.6F));
    for (std::size_t i = 0; i < original.size(); ++i) EXPECT_EQ(arms.pose[i].rotation,original[i].rotation);
}
} // namespace
} // namespace AE::Core

namespace AE::Core {
namespace {
TEST(MantleRootRouteTest, FitsAuthoredTimingToLandingWithoutAddingApex) {
    Scene::AnimationLowVault v;
    v.start = {0,.81F,0};
    v.landing = {0,2.06F,-.8F};
    v.apexY = 5.F; // the authored route must not use the legacy apex
    v.mantleRoute = {{0,v.start},{.2F,v.start},{.4F,{0,.81F+.35F*(1.25F/1.2F),-.05F}},
        {.65F,{0,2.06F,-.2F}},{1.F,v.landing}};
    EXPECT_EQ(LowVault::At(v,.2F),v.start);
    EXPECT_NEAR(LowVault::At(v,.3F).y,.81F+.35F*(1.25F/1.2F)*.5F,1.e-4F);
    EXPECT_EQ(LowVault::At(v,1.F),v.landing);
    for (int i=0;i<=100;++i) EXPECT_LE(LowVault::At(v,i/100.F).y,v.landing.y);
    EXPECT_TRUE(MantleRootRoute::NoEarlyLift(v,.2F));
    EXPECT_FALSE(MantleRootRoute::NoEarlyLift(v,.3F));
}

TEST(MantleRootRouteTest, SweepsTheClipTrajectoryAndRefusesIfItMovesForwardTooSoon) {
    VaultWorld ledge(.90F);
    ledge.boxes[1].second.max.y=1.24F;
    auto v = ledge.Plan({},true);
    ASSERT_TRUE(v);
    const auto travel = v->landing-v->start;
    const Math::Vector3 up{0,travel.y,0};
    const Math::Vector3 across{0,0,travel.z};
    v->mantleRoute = {{0,v->start},{.55F,v->start+up},{1,v->landing}};
    EXPECT_TRUE(LowVault::VerifyPath(ledge,*v,nullptr));
    v->mantleRoute = {{0,v->start},{.55F,v->start+across},{1,v->landing}};
    Scene::TraversalDebugTrace trace;
    EXPECT_FALSE(LowVault::VerifyPath(ledge,*v,&trace));
    EXPECT_TRUE(trace.blockedCenter);
    EXPECT_EQ(trace.path.size(),1U);
}
} // namespace
} // namespace AE::Core

#endif // AE_MOTIONWARPING_LIBRARY_PATH

#include "../Internal/low_vault_handoff.h"
namespace AE::Core {
namespace {
using Scene::LowVaultPhase;
TEST(LowVaultHandoffClock, KeepsLegacyParkedClock) {
    const auto parked = LowVault::HandoffClock(LowVaultPhase::Landed, false, .86F, .86F, .016F);
    EXPECT_FLOAT_EQ(parked.deltaSeconds, 0.F);
}
TEST(LowVaultHandoffClock, CompletesFinalSampleBeforeGivingTimeToLocomotion) {
    const auto first = LowVault::HandoffClock(LowVaultPhase::Flying, true, 0.F, 0.F, .016F);
    EXPECT_TRUE(first.takeTraversalPose);
    EXPECT_FLOAT_EQ(first.deltaSeconds, 0.F);
    const auto fly = LowVault::HandoffClock(LowVaultPhase::Flying, true, .25F, .375F, .016F);
    EXPECT_TRUE(fly.takeTraversalPose);
    EXPECT_FLOAT_EQ(fly.deltaSeconds, .125F);
    const auto touchdown = LowVault::HandoffClock(LowVaultPhase::Landed, true, .75F, .875F, .016F);
    EXPECT_TRUE(touchdown.takeTraversalPose);
    EXPECT_FLOAT_EQ(touchdown.deltaSeconds, .125F);
    const auto grounded = LowVault::HandoffClock(LowVaultPhase::Landed, true, .875F, .875F, .016F);
    EXPECT_FALSE(grounded.takeTraversalPose);
    EXPECT_FLOAT_EQ(grounded.deltaSeconds, .016F);
}
TEST(LowVaultHandoffClock, RefusedOrInterruptedTraversalDoesNotStallMovement) {
    for (auto phase : {LowVaultPhase::Idle, LowVaultPhase::Blocked}) {
        const auto result = LowVault::HandoffClock(phase, true, .25F, 0.F, .016F);
        EXPECT_FALSE(result.takeTraversalPose);
        EXPECT_FLOAT_EQ(result.deltaSeconds, .016F);
    }
}
} // namespace
} // namespace AE::Core
