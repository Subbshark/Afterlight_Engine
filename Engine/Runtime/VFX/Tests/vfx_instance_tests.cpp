// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "vfx_instance.h"
#include "vfx_templates.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace AE::VFX::Tests {
namespace {

using namespace Asset;

[[nodiscard]] ParticleFloatInput ConstFloat(const float value) {
    ParticleFloatInput input;
    input.kind = ParticleValueKind::Constant;
    input.constant = value;
    return input;
}

[[nodiscard]] ParticleSystemAsset MakeTestSystem(const float duration = 2.0F, const bool looping = true) {
    ParticleSystemAsset sys;
    sys.duration = duration;
    sys.looping = looping;
    ParticleEmitterAsset em;
    em.name = "Main";
    em.maxParticles = 5000U;
    em.render.push_back(MakeDefaultParticleModule(100U, ParticleModuleType::SpriteRenderer));
    sys.emitters.push_back(std::move(em));
    return sys;
}

[[nodiscard]] ParticleSystemAsset MakeForceSystem(ParticleModuleType module) {
    auto sys = MakeTestSystem(4.0F, false);
    auto burst = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnBurst);
    burst.ints["Count"] = 1;
    sys.emitters[0].emitterUpdate.push_back(burst);
    auto life = MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"] = ConstFloat(3.0F);
    sys.emitters[0].particleSpawn.push_back(life);
    sys.emitters[0].particleUpdate.push_back(MakeDefaultParticleModule(3U, module));
    return sys;
}

TEST(VfxInstanceTest, WindAndCurlNoiseActuallyMoveParticlesWithDeterministicReplay) {
    auto sys = MakeForceSystem(ParticleModuleType::Wind);
    auto& wind = sys.emitters[0].particleUpdate.front();
    wind.vectors["Velocity"].constant = {4.0F,0.0F,0.0F};
    VfxInstance a, b;
    ASSERT_TRUE(a.Initialize(sys));
    ASSERT_TRUE(b.Initialize(sys));
    for (int i=0; i<30; ++i) { a.Tick(1.0F/30.0F, {}); b.Tick(1.0F/30.0F, {}); }
    const auto& sa = a.GetEmitterState(0U);
    const auto& sb = b.GetEmitterState(0U);
    ASSERT_EQ(sa.liveCount, 1U);
    EXPECT_GT(sa.velX[0], 1.0F);
    EXPECT_GT(sa.posX[0], 0.1F);
    EXPECT_EQ(sa.posX, sb.posX);
    EXPECT_EQ(sa.velX, sb.velX);

    auto curlSys = MakeForceSystem(ParticleModuleType::CurlNoise);
    VfxInstance curl;
    VfxOwner low{}; low.qualityLevel = 0;
    ASSERT_TRUE(curl.Initialize(curlSys, low));
    for (int i=0; i<30; ++i) curl.Tick(1.0F/30.0F, low);
    const auto& sc = curl.GetEmitterState(0U);
    ASSERT_EQ(sc.liveCount, 1U);
    EXPECT_GT(std::abs(sc.posX[0])+std::abs(sc.posY[0])+std::abs(sc.posZ[0]), 1.0e-4F);
    EXPECT_TRUE(std::isfinite(sc.velX[0]));
}

TEST(VfxInstanceTest, VortexAndAttractorUseOwnerRelativeCenterAndOrbitIsContinuous) {
    auto sys = MakeForceSystem(ParticleModuleType::Vortex);
    auto& op = sys.emitters[0].particleUpdate.front();
    op.vectors["Center"].constant = {-1.0F,0.0F,0.0F};
    VfxOwner owner{}; owner.position = {8.0F,0.0F,0.0F};
    VfxInstance vortex;
    ASSERT_TRUE(vortex.Initialize(sys, owner));
    for (int i=0; i<15; ++i) vortex.Tick(1.0F/30.0F, owner);
    const auto& state = vortex.GetEmitterState(0U);
    ASSERT_EQ(state.liveCount, 1U);
    EXPECT_LT(state.velZ[0], -0.1F);
    EXPECT_LT(state.posZ[0], -0.01F);

    auto attract = MakeForceSystem(ParticleModuleType::PointAttractor);
    attract.emitters[0].particleUpdate.front().vectors["Position"].constant = {2.0F,0.0F,0.0F};
    VfxInstance point;
    ASSERT_TRUE(point.Initialize(attract, owner));
    for (int i=0; i<15; ++i) point.Tick(1.0F/30.0F, owner);
    ASSERT_EQ(point.GetLiveCount(), 1U);
    EXPECT_GT(point.GetEmitterState(0U).posX[0], 8.1F);

    auto orbit = MakeForceSystem(ParticleModuleType::Orbit);
    VfxInstance orbiting;
    ASSERT_TRUE(orbiting.Initialize(orbit, owner));
    orbiting.Tick(1.0F/30.0F, owner);
    const auto& early = orbiting.GetEmitterState(0U);
    ASSERT_EQ(early.liveCount, 1U);
    EXPECT_LT(std::abs(early.posX[0]-8.0F)+std::abs(early.posZ[0]), 0.1F);
    for (int i=0; i<15; ++i) orbiting.Tick(1.0F/30.0F, owner);
    const auto& later = orbiting.GetEmitterState(0U);
    EXPECT_GT(std::abs(later.posX[0]-8.0F)+std::abs(later.posZ[0]), 0.1F);
}

TEST(VfxInstanceTest, ObjectWakeMovesOnlyWithinRadiusAndClampsAcceleration) {
    const auto sys = MakeForceSystem(ParticleModuleType::ObjectWake);
    VfxColliderVolume mover{};
    mover.kind = VfxColliderShapeKind::Sphere; mover.radius = 0.2F;
    mover.center = {0.4F,0.0F,0.0F}; mover.velocity = {5.0F,0.0F,0.0F};
    VfxColliderVolume distant = mover; distant.center = {20.0F,0.0F,0.0F};
    VfxColliderVolume still = mover; still.velocity = {};
    VfxInstance near, far, stationary;
    ASSERT_TRUE(near.Initialize(sys));
    ASSERT_TRUE(far.Initialize(sys));
    ASSERT_TRUE(stationary.Initialize(sys));
    for (int i=0; i<15; ++i) {
        near.Tick(1.0F/30.0F, {}, 1.0F, std::span<const VfxColliderVolume>{&mover,1});
        far.Tick(1.0F/30.0F, {}, 1.0F, std::span<const VfxColliderVolume>{&distant,1});
        stationary.Tick(1.0F/30.0F, {}, 1.0F, std::span<const VfxColliderVolume>{&still,1});
    }
    ASSERT_EQ(near.GetLiveCount(), 1U);
    EXPECT_GT(near.GetEmitterState(0U).posX[0], 0.05F);
    EXPECT_LE(near.GetEmitterState(0U).velX[0], 5.0F + 1.0e-4F);
    EXPECT_FLOAT_EQ(far.GetEmitterState(0U).posX[0], 0.0F);
    EXPECT_FLOAT_EQ(stationary.GetEmitterState(0U).posX[0], 0.0F);
}

TEST(VfxInstanceTest, FluidFlowHighAndAnalyticLowUseAuthoredWindAndPreserveCollision) {
    auto sys=MakeForceSystem(ParticleModuleType::FluidFlow);
    auto& flow=sys.emitters[0].particleUpdate.front();
    flow.vectors["WindVelocity"].constant={4,0,0};
    flow.floats["Turbulence"]=ConstFloat(0);flow.floats["Buoyancy"]=ConstFloat(0);
    VfxInstance a,b,low; VfxOwner owner{},lowOwner{};lowOwner.qualityLevel=0U;
    ASSERT_TRUE(a.Initialize(sys,owner));ASSERT_TRUE(b.Initialize(sys,owner));ASSERT_TRUE(low.Initialize(sys,lowOwner));
    for(int i=0;i<30;++i){a.Tick(1.F/30.F,owner);b.Tick(1.F/30.F,owner);low.Tick(1.F/30.F,lowOwner);}
    ASSERT_EQ(a.GetLiveCount(),1U); ASSERT_EQ(low.GetLiveCount(),1U);
    EXPECT_GT(a.GetEmitterState(0).posX[0],0.05F); EXPECT_GT(low.GetEmitterState(0).posX[0],0.05F);
    EXPECT_EQ(a.GetEmitterState(0).posX,b.GetEmitterState(0).posX);
    EXPECT_EQ(a.GetFluidCellCount(),1728U); EXPECT_EQ(low.GetFluidCellCount(),0U);
    a.Tick(1.F/30.F,lowOwner);EXPECT_EQ(a.GetFluidCellCount(),0U);
    a.Reset(owner); EXPECT_EQ(a.GetFluidCellCount(),0U);
    sys.emitters[0].particleUpdate.push_back(MakeDefaultParticleModule(5U,ParticleModuleType::CollisionPhysics));
    VfxColliderVolume wall{};wall.center={0.6F,0,0};wall.halfExtents={0.05F,3,3};
    VfxInstance blocked; ASSERT_TRUE(blocked.Initialize(sys,owner));
    for(int i=0;i<45;++i) blocked.Tick(1.F/30.F,owner,1.F,std::span<const VfxColliderVolume>(&wall,1));
    ASSERT_EQ(blocked.GetLiveCount(),1U);EXPECT_LT(blocked.GetEmitterState(0).posX[0],0.6F);
}

TEST(VfxInstanceTest, FluidFlowWorldWindIsConsistentForRotatedLocalEmitter) {
    auto worldSys=MakeForceSystem(ParticleModuleType::FluidFlow);
    auto& flow=worldSys.emitters[0].particleUpdate.front();
    flow.vectors["WindVelocity"].constant={3,0,0};
    flow.floats["Buoyancy"]=ConstFloat(0);flow.floats["Turbulence"]=ConstFloat(0);
    auto localSys=worldSys;localSys.emitters[0].space=ParticleSimSpace::Local;
    VfxOwner owner{};owner.position={5,1,-2};owner.rotation={0,0.70710678F,0,0.70710678F};
    VfxInstance world,local;ASSERT_TRUE(world.Initialize(worldSys,owner));ASSERT_TRUE(local.Initialize(localSys,owner));
    for(int i=0;i<20;++i){world.Tick(1.F/30.F,owner);local.Tick(1.F/30.F,owner);}
    ASSERT_EQ(world.GetLiveCount(),1U);ASSERT_EQ(local.GetLiveCount(),1U);
    const auto& ws=world.GetEmitterState(0);const auto& ls=local.GetEmitterState(0);
    const auto localWorld=owner.position+Math::RotateVector(owner.rotation,{ls.posX[0],ls.posY[0],ls.posZ[0]});
    EXPECT_NEAR(localWorld.x,ws.posX[0],0.03F);EXPECT_NEAR(localWorld.z,ws.posZ[0],0.03F);
}

TEST(VfxInstanceTest, FastParticlesSweepBoxSphereAndRotatedCapsuleWithoutPassingThrough) {
    auto sys=MakeForceSystem(ParticleModuleType::CollisionPhysics);
    auto velocity=MakeDefaultParticleModule(4U,ParticleModuleType::InitialVelocity);
    velocity.vectors["Velocity"].constant={180.0F,0.0F,0.0F};
    sys.emitters[0].particleSpawn.push_back(velocity);
    auto& collision=sys.emitters[0].particleUpdate[0];
    collision.floats["Bounce"]=ConstFloat(0.0F);
    collision.floats["RadiusScale"]=ConstFloat(0.5F);
    VfxOwner owner{}; owner.position={-2.0F,0.0F,0.0F};
    for (const auto kind : {VfxColliderShapeKind::Box,VfxColliderShapeKind::Sphere,VfxColliderShapeKind::Capsule}) {
        VfxColliderVolume col{}; col.kind=kind;
        col.halfExtents={0.03F,0.8F,0.8F}; col.height=1.4F; col.radius=0.22F;
        if (kind==VfxColliderShapeKind::Capsule) col.rotation={0.0F,0.0F,0.38268343F,0.92387953F};
        VfxInstance hit, clear;
        ASSERT_TRUE(hit.Initialize(sys,owner)); ASSERT_TRUE(clear.Initialize(sys,owner));
        hit.Tick(1.0F/30.0F,owner,1.0F,std::span<const VfxColliderVolume>(&col,1));
        clear.Tick(1.0F/30.0F,owner);
        const auto& a=hit.GetEmitterState(0U); const auto& b=clear.GetEmitterState(0U);
        ASSERT_EQ(a.liveCount,1U); ASSERT_EQ(b.liveCount,1U);
        EXPECT_LT(a.posX[0],-0.02F); EXPECT_GT(b.posX[0],1.0F);
    }
}

TEST(VfxInstanceTest, InitialOverlapRejectsInwardCrossingButAllowsOutwardEscape) {
    for (const auto kind : {VfxColliderShapeKind::Box,VfxColliderShapeKind::Sphere,VfxColliderShapeKind::Capsule}) {
        VfxColliderVolume col{}; col.kind=kind;
        col.halfExtents={0.5F,0.1F,0.5F}; col.radius=0.1F; col.height=0.6F;
        for (const bool inward : {true,false}) {
            auto sys=MakeForceSystem(ParticleModuleType::CollisionPhysics);
            auto velocity=MakeDefaultParticleModule(4U,ParticleModuleType::InitialVelocity);
            const float speed=inward ? -12.0F : 12.0F;
            VfxOwner owner{};
            if (kind==VfxColliderShapeKind::Box) { owner.position={0.0F,0.09F,0.0F}; velocity.vectors["Velocity"].constant={0.0F,speed,0.0F}; }
            else { owner.position={0.09F,0.0F,0.0F}; velocity.vectors["Velocity"].constant={speed,0.0F,0.0F}; }
            sys.emitters[0].particleSpawn.push_back(velocity);
            sys.emitters[0].particleUpdate[0].floats["Bounce"]=ConstFloat(0.0F);
            VfxInstance instance;
            ASSERT_TRUE(instance.Initialize(sys,owner));
            instance.Tick(1.0F/30.0F,owner,1.0F,std::span<const VfxColliderVolume>(&col,1));
            const auto& state=instance.GetEmitterState(0U);
            ASSERT_EQ(state.liveCount,1U);
            const float p=kind==VfxColliderShapeKind::Box?state.posY[0]:state.posX[0];
            const float v=kind==VfxColliderShapeKind::Box?state.velY[0]:state.velX[0];
            if (inward) { EXPECT_GE(p,0.10F); EXPECT_NEAR(v,0.0F,1.0e-4F); }
            else { EXPECT_GT(p,0.45F); EXPECT_NEAR(v,12.0F,1.0e-4F); }
        }
    }
}

TEST(VfxInstanceTest, CollisionSelectsEarliestEntryAndLowSpawnsOnlyCollisionableParticles) {
    auto sys=MakeForceSystem(ParticleModuleType::CollisionPhysics);
    sys.emitters[0].emitterUpdate[0].ints["Count"]=3000;
    auto velocity=MakeDefaultParticleModule(4U,ParticleModuleType::InitialVelocity);
    velocity.vectors["Velocity"].constant={180.0F,0.0F,0.0F};
    sys.emitters[0].particleSpawn.push_back(velocity);
    sys.emitters[0].particleUpdate[0].floats["Bounce"]=ConstFloat(0.0F);
    VfxOwner owner{}; owner.position={-2.0F,0.0F,0.0F}; owner.qualityLevel=0U;
    std::array<VfxColliderVolume,2> colliders{};
    colliders[0].kind=colliders[1].kind=VfxColliderShapeKind::Sphere;
    colliders[0].center={1.0F,0.0F,0.0F}; colliders[1].center={-0.8F,0.0F,0.0F};
    colliders[0].radius=colliders[1].radius=0.15F;
    VfxInstance inst;
    ASSERT_TRUE(inst.Initialize(sys,owner));
    inst.Tick(1.0F/30.0F,owner,1.0F,colliders);
    const auto& state=inst.GetEmitterState(0U);
    ASSERT_EQ(state.liveCount,2000U);
    for (std::size_t j=0;j<state.liveCount;++j) EXPECT_LT(state.posX[j],-0.9F);
}

TEST(VfxInstanceTest, ReservesBoundedWarmStartStorageOnlyForRequiredAttributes) {
    auto sys = MakeTestSystem(2.0F, true);
    sys.emitters[0].maxParticles = 1000000U;

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));

    const auto& state = instance.GetEmitterState(0U);
    EXPECT_GE(state.id.capacity(), 128U);
    EXPECT_GE(state.seed.capacity(), 128U);
    EXPECT_GE(state.age.capacity(), 128U);
    EXPECT_GE(state.lifetime.capacity(), 128U);
    EXPECT_GE(state.posX.capacity(), 128U);
    EXPECT_GE(state.normalizedAge.capacity(), 128U);

    // The basic sprite emitter does not need velocity integration or collision bookkeeping.
    EXPECT_EQ(state.velX.capacity(), 0U);
    EXPECT_EQ(state.accX.capacity(), 0U);
    EXPECT_EQ(state.collidedThisStep.capacity(), 0U);

    instance.Tick(1.0F / 60.0F, VfxOwner{});
    EXPECT_TRUE(instance.GetEmitterState(0U).collidedThisStep.empty());
    EXPECT_EQ(instance.GetEmitterState(0U).collidedThisStep.capacity(), 0U);

    // Reset must preserve the warm-start allocation rather than forcing another allocation burst.
    instance.Reset();
    const auto& resetState = instance.GetEmitterState(0U);
    EXPECT_GE(resetState.id.capacity(), 128U);
    EXPECT_GE(resetState.posX.capacity(), 128U);
    EXPECT_EQ(resetState.collidedThisStep.capacity(), 0U);
}

TEST(VfxInstanceTest, SpawnRateCarriesFractions) {
    auto sys = MakeTestSystem(2.0F, true);
    auto rate = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnRate);
    rate.floats["Rate"] = ConstFloat(100.5F);
    sys.emitters[0].emitterUpdate.push_back(std::move(rate));

    auto life = MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"] = ConstFloat(20.0F);
    sys.emitters[0].particleSpawn.push_back(std::move(life));

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));

    const VfxOwner owner{};
    for (int i = 0; i < 600; ++i) {
        instance.Tick(1.0F / 60.0F, owner);
    }

    const std::size_t live = instance.GetLiveCount();
    EXPECT_GE(live, 1004U);
    EXPECT_LE(live, 1006U);
}

TEST(VfxInstanceTest, RejectsNonFiniteFrameDeltaAndSanitizesSpawnScale) {
    auto sys = MakeTestSystem(2.0F, true);
    auto rate = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnRate);
    rate.floats["Rate"] = ConstFloat(60.0F);
    sys.emitters[0].emitterUpdate.push_back(std::move(rate));
    auto life = MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"] = ConstFloat(5.0F);
    sys.emitters[0].particleSpawn.push_back(std::move(life));

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));
    const VfxOwner owner{};

    instance.Tick(std::numeric_limits<float>::quiet_NaN(), owner);
    instance.Tick(std::numeric_limits<float>::infinity(), owner);
    instance.Tick(-1.0F, owner);
    EXPECT_EQ(instance.GetLiveCount(), 0U);

    instance.Tick(1.0F / 60.0F, owner,
                  std::numeric_limits<float>::quiet_NaN());
    EXPECT_EQ(instance.GetLiveCount(), 0U);

    instance.Tick(1.0F / 60.0F, owner,
                  std::numeric_limits<float>::infinity());
    EXPECT_EQ(instance.GetLiveCount(), 0U);

    instance.Tick(1.0F / 60.0F, owner, 1.0F);
    EXPECT_EQ(instance.GetLiveCount(), 1U);
    const auto& state = instance.GetEmitterState(0U);
    ASSERT_EQ(state.liveCount, 1U);
    EXPECT_TRUE(std::isfinite(state.posX[0]));
    EXPECT_TRUE(std::isfinite(state.posY[0]));
    EXPECT_TRUE(std::isfinite(state.posZ[0]));
    EXPECT_TRUE(std::isfinite(state.age[0]));
    EXPECT_TRUE(std::isfinite(state.lifetime[0]));
}

TEST(VfxInstanceTest, RejectsInvalidOwnerTransformWithoutPoisoningParticles) {
    auto sys = MakeTestSystem(2.0F, true);
    auto rate = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnRate);
    rate.floats["Rate"] = ConstFloat(60.0F);
    sys.emitters[0].emitterUpdate.push_back(std::move(rate));
    auto life = MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"] = ConstFloat(5.0F);
    sys.emitters[0].particleSpawn.push_back(std::move(life));

    VfxOwner invalidInitialOwner{};
    invalidInitialOwner.rotation = {0.0F, 0.0F, 0.0F, 0.0F};
    VfxInstance rejectedInstance;
    std::vector<ParticleCompileMessage> initMessages;
    EXPECT_FALSE(rejectedInstance.Initialize(sys, invalidInitialOwner, 1U, VfxCompileContext{}, &initMessages));
    ASSERT_FALSE(initMessages.empty());
    EXPECT_EQ(initMessages.front().severity, ParticleCompileMessage::Severity::Error);

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));

    VfxOwner owner{};
    owner.position.x = std::numeric_limits<float>::quiet_NaN();
    instance.Tick(1.0F / 60.0F, owner);
    EXPECT_EQ(instance.GetLiveCount(), 0U);

    owner = VfxOwner{};
    owner.velocity.y = std::numeric_limits<float>::infinity();
    instance.Tick(1.0F / 60.0F, owner);
    EXPECT_EQ(instance.GetLiveCount(), 0U);

    owner = VfxOwner{};
    owner.rotation = {0.0F, 0.0F, 0.0F, 0.0F};
    instance.Tick(1.0F / 60.0F, owner);
    EXPECT_EQ(instance.GetLiveCount(), 0U);

    owner = VfxOwner{};
    instance.Tick(1.0F / 60.0F, owner);
    ASSERT_EQ(instance.GetLiveCount(), 1U);
    const auto& state = instance.GetEmitterState(0U);
    EXPECT_TRUE(std::isfinite(state.posX[0]));
    EXPECT_TRUE(std::isfinite(state.posY[0]));
    EXPECT_TRUE(std::isfinite(state.posZ[0]));

    VfxOwner invalidResetOwner{};
    invalidResetOwner.position.z = std::numeric_limits<float>::infinity();
    instance.Reset(invalidResetOwner);
    EXPECT_EQ(instance.GetLiveCount(), 1U);
}

TEST(VfxInstanceTest, BurstFiresOncePerCycle) {
    auto sys = MakeTestSystem(2.0F, true);
    auto burst = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnBurst);
    burst.floats["Time"] = ConstFloat(0.2F);
    burst.floats["Interval"] = ConstFloat(0.4F);
    burst.ints["Count"] = 10;
    burst.ints["Cycles"] = 3; // 0.2, 0.6, 1.0 within each 2s loop
    sys.emitters[0].emitterUpdate.push_back(std::move(burst));

    auto life = MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"] = ConstFloat(10.0F);
    sys.emitters[0].particleSpawn.push_back(std::move(life));

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));

    const VfxOwner owner{};
    for (int i = 0; i < 60; ++i) {
        instance.Tick(1.0F / 60.0F, owner);
    }
    // 1.0s elapsed: bursts at 0.2 and 0.6 fired; 1.0 boundary fires on crossing [1.0, ...) or on 1.0
    EXPECT_GE(instance.GetLiveCount(), 20U);
    EXPECT_LE(instance.GetLiveCount(), 30U);

    for (int i = 0; i < 60; ++i) {
        instance.Tick(1.0F / 60.0F, owner);
    }
    // At t = 2.0s (full loop 0 complete): exactly 3 bursts * 10 = 30 particles!
    EXPECT_EQ(instance.GetLiveCount(), 30U);

    // Run Loop 1: another 30 bursts -> 60 total.
    for (int i = 0; i < 120; ++i) {
        instance.Tick(1.0F / 60.0F, owner);
    }
    EXPECT_EQ(instance.GetLiveCount(), 60U);
}

TEST(VfxInstanceTest, PerDistanceSpawnsAlongThePath) {
    auto sys = MakeTestSystem(2.0F, true);
    auto perDist = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnPerDistance);
    perDist.floats["PerUnit"] = ConstFloat(2.0F);
    sys.emitters[0].emitterUpdate.push_back(std::move(perDist));
    sys.emitters[0].particleSpawn.push_back(MakeDefaultParticleModule(2U, ParticleModuleType::ShapePoint));
    auto life = MakeDefaultParticleModule(3U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"] = ConstFloat(5.0F);
    sys.emitters[0].particleSpawn.push_back(std::move(life));

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));

    VfxOwner owner;
    owner.position = {10.0F, 0.0F, 0.0F};
    instance.Tick(1.0F / 60.0F, owner);

    const auto& state = instance.GetEmitterState(0U);
    ASSERT_EQ(state.liveCount, 20U);
    float minX = state.posX[0];
    float maxX = state.posX[0];
    for (std::size_t i = 0U; i < state.liveCount; ++i) {
        EXPECT_NEAR(state.posY[i], 0.0F, 1e-5F);
        EXPECT_NEAR(state.posZ[i], 0.0F, 1e-5F);
        EXPECT_GE(state.posX[i], 0.0F);
        EXPECT_LE(state.posX[i], 10.0F);
        minX = std::min(minX, state.posX[i]);
        maxX = std::max(maxX, state.posX[i]);
    }
    EXPECT_LT(minX, 1.0F);
    EXPECT_GT(maxX, 9.0F);
}

TEST(VfxInstanceTest, MaxParticlesIsNeverExceeded) {
    auto sys = MakeTestSystem(2.0F, true);
    sys.emitters[0].maxParticles = 45U;
    auto rate = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnRate);
    rate.floats["Rate"] = ConstFloat(5000.0F);
    sys.emitters[0].emitterUpdate.push_back(std::move(rate));
    auto burst = MakeDefaultParticleModule(2U, ParticleModuleType::SpawnBurst);
    burst.ints["Count"] = 200;
    sys.emitters[0].emitterUpdate.push_back(std::move(burst));

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));
    const VfxOwner owner{};
    for (int i = 0; i < 60; ++i) {
        instance.Tick(0.05F, owner);
        EXPECT_LE(instance.GetLiveCount(), 45U);
    }
}

TEST(VfxInstanceTest, EmitterProfilingIsOptInAndReportsMeasuredSlices) {
    ParticleSystemAsset sys = MakeTestSystem(2.0F, true);
    ParticleEmitterAsset second;
    second.name = "Secondary";
    second.maxParticles = 5000U;
    second.render.push_back(MakeDefaultParticleModule(200U, ParticleModuleType::SpriteRenderer));
    sys.emitters.push_back(std::move(second));

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));
    const VfxOwner owner{};

    instance.Tick(1.0F / 60.0F, owner);
    EXPECT_TRUE(instance.GetEmitterProfileSamples().empty());
    EXPECT_FLOAT_EQ(instance.GetLastTickCpuMs(), 0.0F);

    instance.SetProfilingEnabled(true);
    EXPECT_TRUE(instance.IsProfilingEnabled());
    instance.Tick(1.0F / 60.0F, owner);

    const auto& samples = instance.GetEmitterProfileSamples();
    ASSERT_EQ(samples.size(), 2U);
    EXPECT_EQ(samples[0].emitterIndex, 0U);
    EXPECT_EQ(samples[1].emitterIndex, 1U);
    for (const VfxEmitterProfileSample& sample : samples) {
        EXPECT_GE(sample.startMs, 0.0F);
        EXPECT_GE(sample.durationMs, 0.0F);
        EXPECT_LE(sample.startMs + sample.durationMs, instance.GetLastTickCpuMs() + 0.1F);
    }
    EXPECT_GE(instance.GetLastTickCpuMs(), 0.0F);

    instance.SetProfilingEnabled(false);
    EXPECT_FALSE(instance.IsProfilingEnabled());
    EXPECT_TRUE(instance.GetEmitterProfileSamples().empty());
    EXPECT_FLOAT_EQ(instance.GetLastTickCpuMs(), 0.0F);
    instance.Tick(1.0F / 60.0F, owner);
    EXPECT_TRUE(instance.GetEmitterProfileSamples().empty());
}

TEST(VfxInstanceTest, SameSeedSameState) {
    const ParticleSystemAsset sparks = CreateParticleTemplate(ParticleTemplateKind::Sparks);
    VfxInstance a;
    VfxInstance b;
    ASSERT_TRUE(a.Initialize(sparks, VfxOwner{}, 777U));
    ASSERT_TRUE(b.Initialize(sparks, VfxOwner{}, 777U));

    VfxOwner owner;
    for (int step = 0; step < 1000; ++step) {
        const float t = static_cast<float>(step) * 0.01F;
        owner.position = {std::sin(t), 0.0F, std::cos(t)};
        a.Tick(0.01F, owner);
        b.Tick(0.01F, owner);
    }

    const auto& sa = a.GetEmitterState(0U);
    const auto& sb = b.GetEmitterState(0U);
    ASSERT_GT(sa.liveCount, 0U);
    EXPECT_EQ(sa.liveCount, sb.liveCount);
    EXPECT_EQ(sa.id, sb.id);
    EXPECT_EQ(sa.seed, sb.seed);
    EXPECT_EQ(sa.posX, sb.posX);
    EXPECT_EQ(sa.posY, sb.posY);
    EXPECT_EQ(sa.posZ, sb.posZ);
    EXPECT_EQ(sa.velX, sb.velX);
    EXPECT_EQ(sa.velY, sb.velY);
    EXPECT_EQ(sa.velZ, sb.velZ);
    EXPECT_EQ(sa.age, sb.age);
    EXPECT_EQ(sa.lifetime, sb.lifetime);
}

TEST(VfxInstanceTest, DifferentSeedDifferentState) {
    const ParticleSystemAsset sparks = CreateParticleTemplate(ParticleTemplateKind::Sparks);
    VfxInstance a;
    VfxInstance b;
    ASSERT_TRUE(a.Initialize(sparks, VfxOwner{}, 101U));
    ASSERT_TRUE(b.Initialize(sparks, VfxOwner{}, 202U));

    const VfxOwner owner{};
    for (int step = 0; step < 20; ++step) {
        a.Tick(1.0F / 60.0F, owner);
        b.Tick(1.0F / 60.0F, owner);
    }

    const auto& sa = a.GetEmitterState(0U);
    const auto& sb = b.GetEmitterState(0U);
    ASSERT_GT(sa.liveCount, 0U);
    EXPECT_NE(sa.posX, sb.posX);
    EXPECT_NE(sa.seed, sb.seed);
}

TEST(VfxInstanceTest, KillByAgeRemovesExactlyTheExpired) {
    auto sys = MakeTestSystem(4.0F, false);
    auto burst = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnBurst);
    burst.floats["Time"] = ConstFloat(0.0F);
    burst.ints["Count"] = 100;
    sys.emitters[0].emitterUpdate.push_back(std::move(burst));

    auto life = MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"].kind = ParticleValueKind::RandomRange;
    life.floats["Lifetime"].min = 0.2F;
    life.floats["Lifetime"].max = 1.2F;
    sys.emitters[0].particleSpawn.push_back(std::move(life));

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys, VfxOwner{}, 55U));
    const VfxOwner owner{};

    // First frame spawns all 100 particles (lifetimes in [0.2, 1.2), age = 0.025).
    instance.Tick(0.025F, owner);
    const auto& initial = instance.GetEmitterState(0U);
    ASSERT_EQ(initial.liveCount, 100U);

    // Count how many have lifetime > 0.6s (strictly surviving at t = 0.6s).
    std::size_t expectedSurvivors = 0U;
    for (const float lt : initial.lifetime) {
        if (0.6F < lt) {
            ++expectedSurvivors;
        }
    }
    ASSERT_GT(expectedSurvivors, 0U);
    ASSERT_LT(expectedSurvivors, 100U);

    // Advance remainder up to 0.6s total.
    for (int step = 0; step < 23; ++step) {
        instance.Tick(0.025F, owner);
    }

    const auto& after = instance.GetEmitterState(0U);
    EXPECT_EQ(after.liveCount, expectedSurvivors);
    for (std::size_t i = 0U; i < after.liveCount; ++i) {
        EXPECT_LT(after.age[i], after.lifetime[i]);
    }
}

TEST(VfxInstanceTest, WorldVsLocalSpace) {
    ParticleSystemAsset sys;
    sys.duration = 2.0F;

    auto buildEmitter = [](const std::string& name, const ParticleSimSpace space) {
        ParticleEmitterAsset em;
        em.name = name;
        em.space = space;
        em.maxParticles = 100U;
        auto burst = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnBurst);
        burst.ints["Count"] = 1;
        em.emitterUpdate.push_back(std::move(burst));
        em.particleSpawn.push_back(MakeDefaultParticleModule(2U, ParticleModuleType::ShapePoint));
        auto life = MakeDefaultParticleModule(3U, ParticleModuleType::InitialLifetime);
        life.floats["Lifetime"] = ConstFloat(5.0F);
        em.particleSpawn.push_back(std::move(life));
        em.render.push_back(MakeDefaultParticleModule(4U, ParticleModuleType::SpriteRenderer));
        return em;
    };
    sys.emitters.push_back(buildEmitter("WorldEm", ParticleSimSpace::World));
    sys.emitters.push_back(buildEmitter("LocalEm", ParticleSimSpace::Local));

    VfxInstance instance;
    VfxOwner owner;
    owner.position = {5.0F, 2.0F, 0.0F};
    ASSERT_TRUE(instance.Initialize(sys, owner));
    instance.Tick(1.0F / 60.0F, owner);

    owner.position = {25.0F, 2.0F, 0.0F};
    instance.Tick(1.0F / 60.0F, owner);

    const auto& worldState = instance.GetEmitterState(0U);
    const auto& localState = instance.GetEmitterState(1U);
    ASSERT_EQ(worldState.liveCount, 1U);
    ASSERT_EQ(localState.liveCount, 1U);
    EXPECT_NEAR(worldState.posX[0], 5.0F, 1e-4F);
    EXPECT_NEAR(worldState.posY[0], 2.0F, 1e-4F);
    EXPECT_NEAR(localState.posX[0], 0.0F, 1e-4F);
    EXPECT_NEAR(localState.posY[0], 0.0F, 1e-4F);
}

TEST(VfxInstanceTest, NonLoopingCompletes) {
    auto sys = MakeTestSystem(0.5F, false);
    auto rate = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnRate);
    rate.floats["Rate"] = ConstFloat(20.0F);
    sys.emitters[0].emitterUpdate.push_back(std::move(rate));
    auto life = MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"] = ConstFloat(0.25F);
    sys.emitters[0].particleSpawn.push_back(std::move(life));

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));
    const VfxOwner owner{};

    EXPECT_TRUE(instance.IsAlive());
    for (int i = 0; i < 10; ++i) {
        instance.Tick(0.025F, owner); // 0.25s
    }
    EXPECT_TRUE(instance.IsAlive());
    EXPECT_GT(instance.GetLiveCount(), 0U);

    // Run past duration + lifetime.
    for (int i = 0; i < 30; ++i) {
        instance.Tick(0.025F, owner);
    }
    EXPECT_EQ(instance.GetLiveCount(), 0U);
    EXPECT_FALSE(instance.IsAlive());
}

TEST(VfxInstanceTest, WarmUpAdvancesBeforeTheFirstFrame) {
    auto sys = CreateParticleTemplate(ParticleTemplateKind::Fountain);
    sys.warmUpSeconds = 1.0F;

    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));
    EXPECT_GT(instance.GetLiveCount(), 50U);
    EXPECT_TRUE(instance.IsAlive());
}

TEST(VfxInstanceTest, SpawnTransformRotatesVelocityAndOffsetsPosition) {
    auto sys=MakeForceSystem(ParticleModuleType::Drag);
    sys.emitters[0].particleUpdate.clear();
    auto velocity=MakeDefaultParticleModule(8U,ParticleModuleType::InitialVelocity);
    velocity.vectors["Velocity"].constant={1,0,0};sys.emitters[0].particleSpawn.push_back(velocity);
    auto transform=MakeDefaultParticleModule(9U,ParticleModuleType::SpawnTransform);
    transform.vectors["Offset"].constant={2,0,0};transform.vectors["Axis"].constant={0,0,1};transform.floats["Angle"].constant=90.F;
    sys.emitters[0].particleSpawn.push_back(transform);VfxInstance i;ASSERT_TRUE(i.Initialize(sys));i.Tick(1.F/30.F,{});
    const auto& state=i.GetEmitterState(0);ASSERT_EQ(state.liveCount,1U);EXPECT_NEAR(state.posX[0],2.F,0.001F);EXPECT_GT(state.posY[0],0.03F);EXPECT_NEAR(state.velY[0],1.F,0.001F);
}
TEST(VfxInstanceTest, CinderRingsKeepThreeCriticalBurstsInHighAndLowAndReset) {
    const auto asset=CreateParticleTemplate(ParticleTemplateKind::CinderRings);ASSERT_FALSE(asset.looping);
    for(std::uint8_t quality:{0U,2U}) {
        VfxOwner owner{};owner.qualityLevel=quality;VfxInstance instance;ASSERT_TRUE(instance.Initialize(asset,owner));
        for(int i=0;i<16;++i)instance.Tick(1.F/30.F,owner);
        EXPECT_EQ(instance.GetEmitterState(0).liveCount,1U);EXPECT_EQ(instance.GetEmitterState(2).liveCount,0U);
        for(int i=16;i<58;++i)instance.Tick(1.F/30.F,owner);
        const auto& wheels=instance.GetEmitterState(2);ASSERT_EQ(wheels.liveCount,3U);EXPECT_GT(wheels.posX.front(),1.F);
        const auto first=wheels.posX;
        for(int i=58;i<210;++i)instance.Tick(1.F/30.F,owner);
        EXPECT_FALSE(instance.IsAlive());EXPECT_EQ(instance.GetLiveCount(),0U);
        instance.Reset(owner);for(int i=0;i<58;++i)instance.Tick(1.F/30.F,owner);
        EXPECT_EQ(instance.GetEmitterState(2).posX,first);
    }
}


TEST(VfxInstanceTest, AstralRuptureHasTimedCoreStreamImpactAndRetires) {
    const auto asset=CreateParticleTemplate(ParticleTemplateKind::AstralRupture);
    ASSERT_FALSE(asset.looping);
    const auto index=[&](std::string_view name) {
        for (std::size_t i=0;i<asset.emitters.size();++i)if(asset.emitters[i].name==name)return i;
        return asset.emitters.size();
    };
    const auto seal=index("Astral Seal"),core=index("Luminous Core"),stream=index("Directed Stream 1"),impact=index("Impact Wave 1");
    ASSERT_LT(impact,asset.emitters.size());ASSERT_LT(stream,asset.emitters.size());ASSERT_LT(core,asset.emitters.size());ASSERT_LT(seal,asset.emitters.size());
    for(std::uint8_t quality:{0U,2U}) {
        VfxOwner owner{};owner.qualityLevel=quality;VfxInstance instance;ASSERT_TRUE(instance.Initialize(asset,owner));
        for(int i=0;i<15;++i)instance.Tick(1.F/30.F,owner);
        EXPECT_EQ(instance.GetEmitterState(seal).liveCount,1U);EXPECT_EQ(instance.GetEmitterState(core).liveCount,0U);
        for(int i=15;i<60;++i)instance.Tick(1.F/30.F,owner);
        EXPECT_EQ(instance.GetEmitterState(core).liveCount,1U);EXPECT_EQ(instance.GetEmitterState(stream).liveCount,0U);
        for(int i=60;i<99;++i)instance.Tick(1.F/30.F,owner);
        EXPECT_EQ(instance.GetEmitterState(stream).liveCount,1U);EXPECT_EQ(instance.GetEmitterState(impact).liveCount,0U);
        for(int i=99;i<114;++i)instance.Tick(1.F/30.F,owner);
        EXPECT_EQ(instance.GetEmitterState(impact).liveCount,1U);
        for(int i=114;i<270;++i)instance.Tick(1.F/30.F,owner);
        EXPECT_FALSE(instance.IsAlive());EXPECT_EQ(instance.GetLiveCount(),0U);
        instance.Reset(owner);for(int i=0;i<15;++i)instance.Tick(1.F/30.F,owner);
        EXPECT_EQ(instance.GetEmitterState(seal).liveCount,1U);
    }
}
TEST(VfxInstanceTest, EachTemplateCompilesAndRunsTenSeconds) {
    const VfxOwner owner{};
    for (const ParticleTemplateInfo& info : GetParticleTemplates()) {
        const ParticleSystemAsset asset = CreateParticleTemplate(info.kind);
        EXPECT_TRUE(IsParticleSystemAssetValid(asset)) << info.name;

        VfxInstance instance;
        std::vector<ParticleCompileMessage> messages;
        ASSERT_TRUE(instance.Initialize(asset, owner, 1U, VfxCompileContext{}, &messages)) << info.name;
        EXPECT_TRUE(messages.empty()) << info.name;

        if (info.kind == ParticleTemplateKind::Fountain) {
            std::cout << "[V2a Fountain 10s live count log]\n";
        }
        for (int second = 1; second <= 10; ++second) {
            for (int frame = 0; frame < 60; ++frame) {
                instance.Tick(1.0F / 60.0F, owner);
            }
            if(asset.looping || second==1) EXPECT_GT(instance.GetLiveCount(), 0U) << info.name << " at s=" << second;
            for (std::size_t emitterIndex = 0U; emitterIndex < asset.emitters.size(); ++emitterIndex) {
                const auto& state = instance.GetEmitterState(emitterIndex);
                EXPECT_LE(state.liveCount, asset.emitters[emitterIndex].maxParticles)
                    << info.name << " emitter=" << asset.emitters[emitterIndex].name << " at s=" << second;
                ASSERT_GE(state.posX.size(), state.liveCount);
                ASSERT_GE(state.posY.size(), state.liveCount);
                ASSERT_GE(state.posZ.size(), state.liveCount);
                const bool usesVelocity = HasVfxAttribute(
                    instance.GetProgram(emitterIndex).attributeMask, VfxAttributeBit::Velocity);
                const auto velocityCount = usesVelocity ? state.liveCount : 0U;
                ASSERT_EQ(state.velX.size(), velocityCount);
                ASSERT_EQ(state.velY.size(), velocityCount);
                ASSERT_EQ(state.velZ.size(), velocityCount);
                ASSERT_GE(state.age.size(), state.liveCount);
                ASSERT_GE(state.lifetime.size(), state.liveCount);
                for (std::size_t particleIndex = 0U; particleIndex < state.liveCount; ++particleIndex) {
                    EXPECT_TRUE(std::isfinite(state.posX[particleIndex]));
                    EXPECT_TRUE(std::isfinite(state.posY[particleIndex]));
                    EXPECT_TRUE(std::isfinite(state.posZ[particleIndex]));
                    if (usesVelocity) {
                        EXPECT_TRUE(std::isfinite(state.velX[particleIndex]));
                        EXPECT_TRUE(std::isfinite(state.velY[particleIndex]));
                        EXPECT_TRUE(std::isfinite(state.velZ[particleIndex]));
                    }
                    EXPECT_TRUE(std::isfinite(state.age[particleIndex]));
                    EXPECT_TRUE(std::isfinite(state.lifetime[particleIndex]));
                    EXPECT_GT(state.lifetime[particleIndex], 0.0F);
                    EXPECT_GE(state.age[particleIndex], 0.0F);
                }
            }
            if (info.kind == ParticleTemplateKind::Fountain) {
                std::cout << "  t=" << second << "s live=" << instance.GetLiveCount() << "\n";
            }
        }
        EXPECT_EQ(instance.IsAlive(), asset.looping) << info.name;
    }
}

TEST(VfxInstanceTest, EventOnDeathSpawnsTargetEmitterParticles) {
    ParticleSystemAsset sys = MakeTestSystem(2.0F, true);
    sys.emitters[0].name = "Parent";
    auto parentRate = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnRate);
    parentRate.floats["Rate"] = ConstFloat(120.0F);
    sys.emitters[0].emitterUpdate.push_back(std::move(parentRate));
    auto parentLife = MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
    parentLife.floats["Lifetime"] = ConstFloat(0.05F);
    sys.emitters[0].particleSpawn.push_back(std::move(parentLife));

    auto ev = MakeDefaultParticleModule(3U, ParticleModuleType::EventOnDeath);
    ev.strings["TargetEmitter"] = "Child";
    ev.ints["Count"] = 3;
    sys.emitters[0].particleUpdate.push_back(std::move(ev));

    ParticleEmitterAsset child;
    child.name = "Child";
    child.maxParticles = 64U;
    auto spawn = MakeDefaultParticleModule(101U, ParticleModuleType::SpawnRate);
    spawn.floats["Rate"] = ConstFloat(0.0F);
    child.emitterUpdate.push_back(std::move(spawn));
    auto life = MakeDefaultParticleModule(102U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"] = ConstFloat(2.0F);
    child.particleSpawn.push_back(std::move(life));
    child.render.push_back(MakeDefaultParticleModule(103U, ParticleModuleType::SpriteRenderer));
    sys.emitters.push_back(std::move(child));

    VfxInstance instance;
    const VfxOwner owner{};
    std::vector<ParticleCompileMessage> messages;
    ASSERT_TRUE(instance.Initialize(sys, owner, 1U, VfxCompileContext{}, &messages));
    for (int i = 0; i < 12; ++i) {
        instance.Tick(1.0F / 60.0F, owner);
    }
    ASSERT_GE(instance.GetEmitterCount(), 2U);
    EXPECT_GT(instance.GetEmitterState(1U).liveCount, 0U);
}

TEST(VfxInstanceTest, EventOnCollisionSpawnsTargetEmitterParticles) {
    ParticleSystemAsset sys = MakeTestSystem(2.0F, true);
    sys.emitters[0].name = "Parent";
    auto parentRate = MakeDefaultParticleModule(1U, ParticleModuleType::SpawnRate);
    parentRate.floats["Rate"] = ConstFloat(120.0F);
    sys.emitters[0].emitterUpdate.push_back(std::move(parentRate));
    auto parentLife = MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
    parentLife.floats["Lifetime"] = ConstFloat(2.0F);
    sys.emitters[0].particleSpawn.push_back(std::move(parentLife));

    auto vel = MakeDefaultParticleModule(3U, ParticleModuleType::InitialVelocity);
    ParticleVectorInput downVel;
    downVel.kind = ParticleValueKind::Constant;
    downVel.constant = Math::Vector3{0.0F, -10.0F, 0.0F};
    vel.vectors["Velocity"] = downVel;
    sys.emitters[0].particleSpawn.push_back(std::move(vel));

    auto col = MakeDefaultParticleModule(4U, ParticleModuleType::CollisionPlane);
    ParticleVectorInput planePoint;
    planePoint.kind = ParticleValueKind::Constant;
    planePoint.constant = Math::Vector3{0.0F, -0.05F, 0.0F};
    col.vectors["Point"] = planePoint;
    col.floats["Bounce"] = ConstFloat(0.5F);
    sys.emitters[0].particleUpdate.push_back(std::move(col));

    auto ev = MakeDefaultParticleModule(5U, ParticleModuleType::EventOnCollision);
    ev.strings["TargetEmitter"] = "Splash";
    ev.ints["Count"] = 2;
    sys.emitters[0].particleUpdate.push_back(std::move(ev));

    ParticleEmitterAsset child;
    child.name = "Splash";
    child.maxParticles = 64U;
    auto spawn = MakeDefaultParticleModule(201U, ParticleModuleType::SpawnRate);
    spawn.floats["Rate"] = ConstFloat(0.0F);
    child.emitterUpdate.push_back(std::move(spawn));
    auto life = MakeDefaultParticleModule(202U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"] = ConstFloat(2.0F);
    child.particleSpawn.push_back(std::move(life));
    child.render.push_back(MakeDefaultParticleModule(203U, ParticleModuleType::SpriteRenderer));
    sys.emitters.push_back(std::move(child));

    VfxInstance instance;
    const VfxOwner owner{};
    std::vector<ParticleCompileMessage> messages;
    ASSERT_TRUE(instance.Initialize(sys, owner, 1U, VfxCompileContext{}, &messages));
    for (int i = 0; i < 12; ++i) {
        instance.Tick(1.0F / 60.0F, owner);
    }
    ASSERT_GE(instance.GetEmitterCount(), 2U);
    EXPECT_GT(instance.GetEmitterState(1U).liveCount, 0U);
}


TEST(VfxInstanceTest, CpuOwnedEmittersExposeStableCpuOwnershipAndContinueTicking) {
    ParticleSystemAsset sys = CreateParticleTemplate(ParticleTemplateKind::Fountain);
    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(sys));
    ASSERT_EQ(instance.GetSimulationOwnership().GetEmitterCount(), instance.GetEmitterCount());

    for (std::size_t i = 0U; i < instance.GetEmitterCount(); ++i) {
        const VfxEmitterOwnership* ownership = instance.GetSimulationOwnership().TryGet(i);
        ASSERT_NE(ownership, nullptr);
        EXPECT_TRUE(ownership->CanSimulateCpu());
        EXPECT_FALSE(ownership->CanSimulateGpu());
    }

    const VfxOwner owner{};
    for (int frame = 0; frame < 6; ++frame) {
        instance.Tick(1.0F / 60.0F, owner);
    }
    EXPECT_GT(instance.GetLiveCount(), 0U);
}


TEST(VfxInstanceTest, CpuSimulationPausesDuringGpuOwnershipAndResumesAfterHandoff) {
    const ParticleSystemAsset asset = CreateParticleTemplate(ParticleTemplateKind::Fountain);
    VfxInstance instance;
    const VfxOwner owner{};
    ASSERT_TRUE(instance.Initialize(asset, owner));
    for (int frame = 0; frame < 8; ++frame) {
        instance.Tick(1.0F / 60.0F, owner);
    }
    ASSERT_GT(instance.GetEmitterCount(), 0U);
    ASSERT_GT(instance.GetEmitterState(0U).liveCount, 0U);

    ASSERT_TRUE(instance.BeginEmitterSimulationTransfer(0U, VfxSimulationOwner::Gpu, 77U));
    ASSERT_TRUE(instance.CompleteEmitterSimulationTransfer(0U, 77U, true));
    const VfxEmitterState& gpuOwnedBefore = instance.GetEmitterState(0U);
    ASSERT_GT(gpuOwnedBefore.liveCount, 0U);
    const float frozenAge = gpuOwnedBefore.age[0U];
    const std::size_t frozenCount = gpuOwnedBefore.liveCount;

    for (int frame = 0; frame < 8; ++frame) {
        instance.Tick(1.0F / 60.0F, owner);
    }
    EXPECT_EQ(instance.GetEmitterState(0U).liveCount, frozenCount);
    EXPECT_FLOAT_EQ(instance.GetEmitterState(0U).age[0U], frozenAge);

    ASSERT_TRUE(instance.BeginEmitterSimulationTransfer(0U, VfxSimulationOwner::Cpu, 78U));
    ASSERT_TRUE(instance.CompleteEmitterSimulationTransfer(0U, 78U, true));
    instance.Tick(1.0F / 60.0F, owner);
    EXPECT_GT(instance.GetEmitterState(0U).age[0U], frozenAge);
}

TEST(VfxInstanceTest, GpuOwnedEmitterWaitsForBackendCompletionAfterStop) {
    const auto asset = CreateParticleTemplate(ParticleTemplateKind::Sparks);
    VfxInstance instance;
    ASSERT_TRUE(instance.Initialize(asset));
    ASSERT_GT(instance.GetEmitterCount(), 0U);
    ASSERT_TRUE(instance.BeginEmitterSimulationTransfer(0U, VfxSimulationOwner::Gpu, 901U));
    ASSERT_TRUE(instance.CompleteEmitterSimulationTransfer(0U, 901U, true));

    instance.Stop();
    EXPECT_TRUE(instance.IsAlive())
        << "CPU-side zero particles cannot prove that the GPU buffer is empty";
    EXPECT_TRUE(instance.UpdateGpuEmitterLiveCount(0U, 3U, true));
    EXPECT_TRUE(instance.IsAlive());
    EXPECT_EQ(instance.GetLiveCount(), 3U);

    EXPECT_TRUE(instance.UpdateGpuEmitterLiveCount(0U, 0U, true));
    EXPECT_FALSE(instance.IsAlive());
    EXPECT_EQ(instance.GetLiveCount(), 0U);
}

} // namespace
} // namespace AE::VFX::Tests
