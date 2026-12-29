// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <gtest/gtest.h>

#include <chrono>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "matrix4x4.h"
#include "particle_system_asset.h"
#include "vfx_templates.h"
#include "vfx_world.h"
#include "vfx_simulation_ownership.h"

namespace AE::VFX::Tests {
namespace {

using Asset::ParticleModuleType;
using Asset::ParticleSystemAsset;
using Asset::ParticleUserParameterType;
using Asset::ParticleUserParameter;

class ScopedTempDir final {
public:
    explicit ScopedTempDir(const std::string& suffix) {
        m_path = std::filesystem::temp_directory_path() / ("ae_vfx_world_test_" + suffix);
        std::filesystem::remove_all(m_path);
        std::filesystem::create_directories(m_path);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(m_path, ec);
    }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_path; }

private:
    std::filesystem::path m_path;
};

[[nodiscard]] ParticleSystemAsset BuildConfigurableRateSystem(const float rateValue,
                                                                   const bool looping = true,
                                                                   const float cullDistance = 0.0F) {
    ParticleSystemAsset sys = CreateParticleTemplate(ParticleTemplateKind::Empty);
    sys.looping = looping;
    sys.duration = 0.5F;
    sys.emitters[0].maxParticles = 5000U;
    sys.emitters[0].emitterUpdate[0].floats["Rate"].constant = rateValue;
    for (Asset::ParticleScalability& row : sys.scalability) {
        row.spawnScale = 1.0F;
        row.maxParticlesCap = 0U;
        row.cullDistance = cullDistance;
    }
    sys.scalability[0].spawnScale = 0.25F;
    sys.scalability[0].maxParticlesCap = 120U;
    sys.parameters.push_back(ParticleUserParameter{
        "Tint", ParticleUserParameterType::Color, {1.0F, 0.5F, 0.25F}, 1.0F});
    return sys;
}

[[nodiscard]] VfxFrameView BuildLookForwardView(const Math::Vector3& camPos) noexcept {
    VfxFrameView view;
    view.hasCamera = true;
    view.cameraPosition = camPos;
    const Math::Matrix4x4 viewMat =
        Math::Matrix4x4::ViewFromPositionAndRotation(camPos, Math::Quaternion{});
    const Math::Matrix4x4 projMat =
        Math::Matrix4x4::Perspective(1.04719755F, 16.0F / 9.0F, 0.1F, 100.0F);
    view.frustum = Math::Frustum::FromViewProjection(projMat * viewMat);
    return view;
}

TEST(VfxWorldTest, FluidFlowWorldCapAndProfileDowngradeReleaseFields) {
    auto sys=BuildConfigurableRateSystem(120.F);
    sys.emitters[0].particleUpdate.push_back(Asset::MakeDefaultParticleModule(20U,ParticleModuleType::FluidFlow));
    VfxWorld world;
    std::vector<VfxHandle> handles;
    for(int i=0;i<10;++i){auto h=world.SpawnFromAsset("fluid-budget",sys);ASSERT_TRUE(h.IsValid());handles.push_back(h);}
    world.SetQualityLevel(2);world.Tick(1.F/30.F);
    std::size_t cells=0;for(auto h:handles)cells+=world.TryGetInstance(h)->GetFluidCellCount();
    EXPECT_EQ(cells,8U*1728U);
    world.SetQualityLevel(1);world.Tick(1.F/30.F);cells=0;
    for(auto h:handles)cells+=world.TryGetInstance(h)->GetFluidCellCount();EXPECT_EQ(cells,4U*512U);
    world.SetQualityLevel(0);cells=0;for(auto h:handles)cells+=world.TryGetInstance(h)->GetFluidCellCount();EXPECT_EQ(cells,0U);
}

TEST(VfxWorldTest, FluidFlowVisiblePlumeWinsFieldBudgetRegardlessOfCreationOrder) {
    const auto run=[](bool visibleFirst) {
        auto sys=BuildConfigurableRateSystem(120.F);
        sys.emitters[0].particleUpdate.push_back(Asset::MakeDefaultParticleModule(20U,ParticleModuleType::FluidFlow));
        VfxWorld world;world.SetQualityLevel(2);
        std::vector<VfxHandle> handles;VfxHandle center{};
        const auto spawn=[&](bool visible){VfxOwner owner{};owner.position={visible?0.F:100.F,0.F,-5.F};
            const auto h=world.SpawnFromAsset("fluid-visible",sys,owner);handles.push_back(h);if(visible)center=h;};
        if(visibleFirst)spawn(true);for(int i=0;i<8;++i)spawn(false);if(!visibleFirst)spawn(true);
        const auto view=BuildLookForwardView({0,0,0});
        for(int i=0;i<8;++i)world.Tick(1.F/30.F,view);
        ASSERT_TRUE(center.IsValid());const auto* instance=world.TryGetInstance(center);ASSERT_NE(instance,nullptr);
        EXPECT_EQ(instance->GetFluidCellCount(),1728U);
        std::size_t cells=0;for(auto h:handles){const auto* v=world.TryGetInstance(h);ASSERT_NE(v,nullptr);cells+=v->GetFluidCellCount();}
        EXPECT_LE(cells,8U*1728U);
    };
    run(false);run(true);
}

TEST(VfxWorldTest, HandleGenerationPreventsStaleAliasAfterKillAndSlotReuse) {
    ScopedTempDir tempDir("handles");
    const std::filesystem::path assetPath = tempDir.Path() / "VFX" / "test_loop.aefx";
    std::filesystem::create_directories(assetPath.parent_path());
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(BuildConfigurableRateSystem(20.0F), assetPath));

    VfxWorld world;
    world.SetProjectRoot(tempDir.Path());

    const VfxHandle first = world.Spawn("VFX/test_loop.aefx");
    ASSERT_TRUE(first.IsValid());
    EXPECT_TRUE(world.IsAlive(first));
    EXPECT_TRUE(world.Kill(first));
    EXPECT_FALSE(world.IsAlive(first));
    EXPECT_FALSE(world.Stop(first));

    const VfxHandle second = world.Spawn("VFX/test_loop.aefx");
    ASSERT_TRUE(second.IsValid());
    EXPECT_EQ(second.index, first.index);
    EXPECT_NE(second.generation, first.generation);
    EXPECT_FALSE(world.IsAlive(first));
    EXPECT_TRUE(world.IsAlive(second));
    EXPECT_EQ(VfxHandle::FromPackedInt64(second.ToPackedInt64()), second);
}

TEST(VfxWorldTest, ResolvesConfiguredContentRootBeforeLegacyDirectories) {
    ScopedTempDir tempDir("custom_content");
    const auto custom = tempDir.Path() / "GameContent" / "VFX";
    const auto legacy = tempDir.Path() / "content" / "VFX";
    std::filesystem::create_directories(custom);
    std::filesystem::create_directories(legacy);
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(BuildConfigurableRateSystem(80.0F), custom / "Effect.asset"));
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(BuildConfigurableRateSystem(1.0F), legacy / "Effect.asset"));
    VfxWorld world;
    world.SetProjectRoot(tempDir.Path());
    world.SetContentRoot(custom.parent_path());
    const auto handle = world.Spawn("VFX/Effect.asset");
    ASSERT_TRUE(handle.IsValid());
    world.Tick(0.1F);
    EXPECT_GT(world.GetStats().totalLiveParticles, 1U);
}

TEST(VfxWorldTest, ProfilingToggleRequiresLiveHandleAndForwardsToInstance) {
    VfxWorld world;
    const ParticleSystemAsset asset = BuildConfigurableRateSystem(40.0F);
    const VfxHandle handle = world.SpawnFromAsset("profile_test", asset);
    ASSERT_TRUE(handle.IsValid());

    EXPECT_FALSE(world.SetProfilingEnabled(kInvalidVfxHandle, true));
    EXPECT_TRUE(world.SetProfilingEnabled(handle, true));
    const VfxInstance* instance = world.TryGetInstance(handle);
    ASSERT_NE(instance, nullptr);
    EXPECT_TRUE(instance->IsProfilingEnabled());

    // VfxWorld splits 0.25s into three bounded instance ticks; profiling must aggregate
    // all eight internal emitter substeps instead of retaining only the final Tick call.
    world.Tick(0.25F);
    instance = world.TryGetInstance(handle);
    ASSERT_NE(instance, nullptr);
    ASSERT_EQ(instance->GetEmitterProfileSamples().size(), 8U);
    EXPECT_GE(instance->GetLastTickCpuMs(), 0.0F);
    for (const VfxEmitterProfileSample& sample : instance->GetEmitterProfileSamples()) {
        EXPECT_EQ(sample.emitterIndex, 0U);
        EXPECT_GE(sample.startMs, 0.0F);
        EXPECT_GE(sample.durationMs, 0.0F);
        EXPECT_LE(sample.startMs + sample.durationMs, instance->GetLastTickCpuMs() + 0.1F);
    }

    ASSERT_TRUE(world.Kill(handle));
    EXPECT_FALSE(world.SetProfilingEnabled(handle, false));
}

TEST(VfxWorldTest, StopAllowsExistingParticlesToExpireThenRetiresSlot) {
    VfxWorld world;
    ParticleSystemAsset asset = BuildConfigurableRateSystem(50.0F);
    const VfxHandle handle = world.SpawnFromAsset("stop_test", asset);
    ASSERT_TRUE(handle.IsValid());

    for (int i = 0; i < 10; ++i) {
        world.Tick(0.05F);
    }
    const VfxInstance* inst = world.TryGetInstance(handle);
    ASSERT_NE(inst, nullptr);
    EXPECT_GT(inst->GetLiveCount(), 0U);

    EXPECT_TRUE(world.Stop(handle));
    for (int i = 0; i < 30; ++i) {
        world.Tick(0.05F);
    }
    EXPECT_FALSE(world.IsAlive(handle));
    EXPECT_EQ(world.GetStats().activeInstanceCount, 0U);
}

TEST(VfxWorldTest, TickContinuesActiveInstancesAfterOtherSlotsAreRetired) {
    VfxWorld world;
    const ParticleSystemAsset asset = BuildConfigurableRateSystem(120.0F);
    const VfxHandle retired = world.SpawnFromAsset("sparse_slots", asset, {}, 1ULL, 11U);
    const VfxHandle active = world.SpawnFromAsset("sparse_slots", asset, {}, 2ULL, 22U);
    ASSERT_TRUE(retired.IsValid());
    ASSERT_TRUE(active.IsValid());

    ASSERT_TRUE(world.Kill(retired));
    ASSERT_FALSE(world.IsAlive(retired));
    ASSERT_TRUE(world.IsAlive(active));

    for (int frame = 0; frame < 4; ++frame) {
        world.Tick(1.0F / 60.0F);
    }

    const VfxInstance* instance = world.TryGetInstance(active);
    ASSERT_NE(instance, nullptr);
    EXPECT_GT(instance->GetLiveCount(), 0U);
    EXPECT_EQ(world.GetStats().activeInstanceCount, 1U);
}

TEST(VfxWorldTest, HardBudgetDeniesGrowthAndLetsExistingParticlesExpire) {
    VfxWorld world;world.SetGlobalParticleBudget(100U);
    auto asset=BuildConfigurableRateSystem(400.F);
    const auto handle=world.SpawnFromAsset("budget_test",asset);
    ASSERT_TRUE(handle.IsValid());
    for(int i=0;i<10;++i){world.Tick(.05F);EXPECT_LE(world.GetStats().chargedParticles,100U);}
    ASSERT_EQ(world.GetStats().chargedParticles,100U);
    EXPECT_GT(world.GetStats().budgetDeniedBirths,0U);
    world.SetGlobalParticleBudget(40U);
    world.Tick(1.F/60.F);
    EXPECT_EQ(world.GetStats().chargedParticles,100U); // lowering a cap does not kill live particles
    EXPECT_LT(world.GetStats().lastBudgetScale,1.F);
    EXPECT_GT(world.GetStats().lastBudgetScale,0.F);
    for(int i=0;i<100;++i)world.Tick(.05F);
    EXPECT_LE(world.GetStats().chargedParticles,40U);
    world.SetGlobalParticleBudget(100U);
    for(int i=0;i<10;++i)world.Tick(.05F);
    EXPECT_GT(world.GetStats().chargedParticles,40U);
    EXPECT_LE(world.GetStats().chargedParticles,100U);
}

TEST(VfxWorldTest, WarmupAndBurstUseSharedBudgetAcrossInstances) {
    VfxWorld world;world.SetGlobalParticleBudget(30U);
    auto asset=BuildConfigurableRateSystem(2000.F);
    asset.warmUpSeconds=.25F;
    auto burst=Asset::MakeDefaultParticleModule(500U,ParticleModuleType::SpawnBurst);
    burst.ints["Count"]=100;burst.ints["Cycles"]=1;
    asset.emitters[0].emitterUpdate.push_back(burst);
    auto a=world.SpawnFromAsset("warm-a",asset),b=world.SpawnFromAsset("warm-b",asset);
    ASSERT_TRUE(a.IsValid());ASSERT_TRUE(b.IsValid());
    EXPECT_EQ(world.GetStats().chargedParticles,30U);
    EXPECT_EQ(world.TryGetInstance(b)->GetLiveCount(),0U);
    EXPECT_GT(world.GetStats().budgetDeniedBirths,0U);
    for(int i=0;i<50;++i){world.Tick(.05F);EXPECT_LE(world.GetStats().chargedParticles,30U);}
}

TEST(VfxWorldTest, EventBirthsCannotExceedGlobalBudget) {
    auto asset=BuildConfigurableRateSystem(120.F);
    asset.emitters[0].name="Source";
    asset.emitters[0].particleSpawn[1].floats["Lifetime"].constant=.01F;
    auto event=Asset::MakeDefaultParticleModule(501U,ParticleModuleType::EventOnDeath);
    event.ints["Count"]=100;event.strings["TargetEmitter"]="Receiver";
    asset.emitters[0].particleUpdate.push_back(event);
    auto receiver=CreateParticleTemplate(ParticleTemplateKind::Empty).emitters[0];
    receiver.name="Receiver";receiver.emitterUpdate.clear();
    receiver.particleSpawn[1].floats["Lifetime"].constant=5.F;
    asset.emitters.push_back(receiver);
    VfxWorld world;world.SetGlobalParticleBudget(10U);
    auto handle=world.SpawnFromAsset("event-budget",asset);ASSERT_TRUE(handle.IsValid());
    for(int i=0;i<15;++i){world.Tick(.05F);EXPECT_LE(world.GetStats().chargedParticles,10U);}
    EXPECT_EQ(world.TryGetInstance(handle)->GetEmitterState(1U).liveCount,10U);
    EXPECT_GT(world.GetStats().budgetDeniedBirths,0U);
}

TEST(VfxWorldTest, EqualRelevanceRotatesAdmissionAndFarSpawnFadesSmoothly) {
    auto asset=BuildConfigurableRateSystem(1800.F);
    asset.emitters[0].particleSpawn[1].floats["Lifetime"].constant=.045F;
    VfxWorld pressured;pressured.SetGlobalParticleBudget(12U);
    auto a=pressured.SpawnFromAsset("fair-a",asset),b=pressured.SpawnFromAsset("fair-b",asset);
    ASSERT_TRUE(a.IsValid());ASSERT_TRUE(b.IsValid());
    for(int i=0;i<40;++i){pressured.Tick(1.F/60.F);EXPECT_LE(pressured.GetStats().chargedParticles,12U);}
    EXPECT_GT(pressured.TryGetInstance(a)->GetEmitterState(0U).nextId,0U);
    EXPECT_GT(pressured.TryGetInstance(b)->GetEmitterState(0U).nextId,0U);

    auto lod=BuildConfigurableRateSystem(120.F,true,10.F);
    VfxWorld viewWorld;
    VfxOwner near{},mid{},edge{};near.position={0,0,-2};mid.position={0,0,-8};edge.position={0,0,-10};
    auto n=viewWorld.SpawnFromAsset("lod-near",lod,near),m=viewWorld.SpawnFromAsset("lod-mid",lod,mid);
    auto e=viewWorld.SpawnFromAsset("lod-edge",lod,edge);
    ASSERT_TRUE(n.IsValid());ASSERT_TRUE(m.IsValid());ASSERT_TRUE(e.IsValid());
    auto view=BuildLookForwardView({0,0,0});
    for(int i=0;i<6;++i)viewWorld.Tick(.05F,view);
    const auto nLive=viewWorld.TryGetInstance(n)->GetLiveCount(),mLive=viewWorld.TryGetInstance(m)->GetLiveCount();
    EXPECT_GT(nLive,mLive);EXPECT_GT(mLive,0U);EXPECT_NEAR(float(mLive)/float(nLive),.5F,.1F);
    EXPECT_EQ(viewWorld.TryGetInstance(e)->GetLiveCount(),0U);
}

TEST(VfxWorldTest, QualityLevelAndDistanceLodCullFarSpawns) {
    VfxWorld world;
    world.SetQualityLevel(0U); // Low -> cap 120, scale 0.25

    const ParticleSystemAsset farCulled = BuildConfigurableRateSystem(200.0F, true, 10.0F);
    VfxOwner owner;
    owner.position = Math::Vector3{0.0F, 0.0F, -25.0F}; // 25m away > cullDistance 10m
    const VfxHandle farHandle = world.SpawnFromAsset("far_cull", farCulled, owner);
    ASSERT_TRUE(farHandle.IsValid());

    const VfxFrameView view = BuildLookForwardView(Math::Vector3{0.0F, 0.0F, 0.0F});
    for (int i = 0; i < 10; ++i) {
        world.Tick(0.05F, view);
    }
    const VfxInstance* inst = world.TryGetInstance(farHandle);
    ASSERT_NE(inst, nullptr);
    EXPECT_EQ(inst->GetLiveCount(), 0U);
    EXPECT_GT(world.GetStats().distanceCulledSpawns, 0U);
}

TEST(VfxWorldTest, LowCrowdedSceneKeepsMovingWakeAndStaticFloor) {
    ParticleSystemAsset sys;
    sys.duration = 4.0F;
    sys.looping = false;
    sys.fixedBounds = {{-0.1F,-0.1F,-0.1F},{0.1F,0.1F,0.1F}};
    Asset::ParticleEmitterAsset emitter;
    emitter.name = "Wake and floor";
    auto burst = Asset::MakeDefaultParticleModule(1U, ParticleModuleType::SpawnBurst);
    burst.ints["Count"] = 1;
    emitter.emitterUpdate.push_back(burst);
    auto life = Asset::MakeDefaultParticleModule(2U, ParticleModuleType::InitialLifetime);
    life.floats["Lifetime"].constant = 3.0F;
    emitter.particleSpawn.push_back(life);
    auto gravity = Asset::MakeDefaultParticleModule(3U, ParticleModuleType::Gravity);
    gravity.vectors["Acceleration"].constant = {0.0F,-2.0F,0.0F};
    emitter.particleUpdate.push_back(gravity);
    emitter.particleUpdate.push_back(Asset::MakeDefaultParticleModule(4U, ParticleModuleType::ObjectWake));
    auto collision = Asset::MakeDefaultParticleModule(5U, ParticleModuleType::CollisionPhysics);
    collision.floats["Bounce"].constant = 0.0F;
    collision.floats["Friction"].constant = 0.0F;
    emitter.particleUpdate.push_back(collision);
    emitter.render.push_back(Asset::MakeDefaultParticleModule(6U, ParticleModuleType::SpriteRenderer));
    sys.emitters.push_back(emitter);
    for (auto& tier : sys.scalability) { tier.spawnScale = 1.0F; tier.maxParticlesCap = 0U; }
    VfxColliderVolume floor{};
    floor.kind = VfxColliderShapeKind::Box;
    floor.center = {0.0F,-0.2F,0.0F}; floor.halfExtents = {2.0F,0.1F,2.0F};
    std::vector<VfxColliderVolume> volumes{floor};
    for (int i = 0; i < 7; ++i) {
        VfxColliderVolume still{}; still.kind = VfxColliderShapeKind::Sphere;
        still.center = {-0.16F,0.1F,0.01F * i}; still.radius = 0.03F;
        volumes.push_back(still);
    }
    VfxColliderVolume mover{}; mover.kind = VfxColliderShapeKind::Sphere;
    mover.center = {0.6F,0.0F,0.0F}; mover.radius = 0.1F; mover.velocity = {3.0F,0.0F,0.0F};
    VfxWorld wake, still;
    wake.SetQualityLevel(0U); still.SetQualityLevel(0U);
    const auto a = wake.SpawnFromAsset("wake", sys, {}, 0U, 17U);
    const auto b = still.SpawnFromAsset("still", sys, {}, 0U, 17U);
    ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid());
    still.SetSceneColliders(volumes);
    volumes.push_back(mover);
    wake.SetSceneColliders(volumes);
    for (int frame = 0; frame < 15; ++frame) { wake.Tick(1.0F/30.0F); still.Tick(1.0F/30.0F); }
    const auto& wa = wake.TryGetInstance(a)->GetEmitterState(0U);
    const auto& st = still.TryGetInstance(b)->GetEmitterState(0U);
    ASSERT_EQ(wa.liveCount, 1U); ASSERT_EQ(st.liveCount, 1U);
    EXPECT_GT(wa.posX[0], st.posX[0] + 0.025F);
    EXPECT_GE(wa.posY[0], -0.105F); EXPECT_GE(st.posY[0], -0.105F);
}

TEST(VfxWorldTest, SpillFireWaitsForRealContactThenSpreadsAndSmokes) {
    const auto sys = CreateParticleTemplate(ParticleTemplateKind::SpillFire);
    VfxColliderVolume floor{};
    floor.kind = VfxColliderShapeKind::Box;
    floor.center = {0.0F,-0.1F,0.0F}; floor.halfExtents={4.0F,0.1F,4.0F};
    VfxOwner owner{}; owner.position={0.0F,2.0F,0.0F};
    for (const std::uint8_t tier : {std::uint8_t(0),std::uint8_t(2)}) {
        VfxWorld withFloor, withoutFloor;
        withFloor.SetQualityLevel(tier); withoutFloor.SetQualityLevel(tier);
        withFloor.SetSceneColliders({floor});
        const auto a=withFloor.SpawnFromAsset("spill",sys,owner,0U,8U);
        const auto b=withoutFloor.SpawnFromAsset("spill",sys,owner,0U,8U);
        ASSERT_TRUE(a.IsValid()); ASSERT_TRUE(b.IsValid());
        for (int i=0;i<7;++i) { withFloor.Tick(1.0F/30.0F); withoutFloor.Tick(1.0F/30.0F); }
        auto* instance=withFloor.TryGetInstance(a);
        ASSERT_NE(instance,nullptr); ASSERT_EQ(instance->GetEmitterCount(),3U);
        EXPECT_GT(instance->GetEmitterState(0U).liveCount,0U);
        EXPECT_EQ(instance->GetEmitterState(1U).liveCount,0U);
        EXPECT_EQ(instance->GetEmitterState(2U).liveCount,0U);
        for (int i=0;i<60;++i) { withFloor.Tick(1.0F/30.0F); withoutFloor.Tick(1.0F/30.0F); }
        const auto& flames=instance->GetEmitterState(1U);
        const auto& smoke=instance->GetEmitterState(2U);
        EXPECT_GT(flames.liveCount,0U); EXPECT_GT(smoke.liveCount,0U);
        ASSERT_GT(flames.liveCount,0U); ASSERT_GT(smoke.liveCount,0U);
        float widest=0.0F, highest=0.0F;
        for (std::size_t i=0;i<flames.liveCount;++i) {
            widest=std::max(widest,std::abs(flames.posX[i])+std::abs(flames.posZ[i]));
            EXPECT_GE(flames.posY[i],-0.01F);
            EXPECT_LE(flames.posY[i],0.6F);
        }
        for (std::size_t i=0;i<smoke.liveCount;++i) highest=std::max(highest,smoke.posY[i]);
        EXPECT_GT(widest,0.6F); EXPECT_GT(highest,0.5F);
        const auto* noFloor=withoutFloor.TryGetInstance(b);
        ASSERT_NE(noFloor,nullptr);
        EXPECT_EQ(noFloor->GetEmitterState(1U).liveCount,0U);
        EXPECT_EQ(noFloor->GetEmitterState(2U).liveCount,0U);
    }
}

TEST(VfxWorldTest, OutOfFrustumInstanceUpdatesAtQuarterRateAndPreservesDt) {
    VfxWorld world;
    const ParticleSystemAsset sys = BuildConfigurableRateSystem(100.0F);

    VfxOwner inViewOwner;
    inViewOwner.position = Math::Vector3{0.0F, 0.0F, -5.0F}; // in front of camera (-Z)
    VfxOwner behindOwner;
    behindOwner.position = Math::Vector3{0.0F, 0.0F, 25.0F}; // behind camera (+Z), outside frustum

    const VfxHandle inHandle = world.SpawnFromAsset("quarter_test", sys, inViewOwner, 1ULL, 77U);
    const VfxHandle outHandle = world.SpawnFromAsset("quarter_test", sys, behindOwner, 2ULL, 77U);

    const VfxFrameView view = BuildLookForwardView(Math::Vector3{0.0F, 0.0F, 0.0F});

    world.Tick(0.05F, view);
    const VfxInstance* inInst = world.TryGetInstance(inHandle);
    const VfxInstance* outInst = world.TryGetInstance(outHandle);
    ASSERT_NE(inInst, nullptr);
    ASSERT_NE(outInst, nullptr);
    EXPECT_GT(inInst->GetLiveCount(), 0U);
    EXPECT_EQ(outInst->GetLiveCount(), 0U); // skipped frame 1/3

    world.Tick(0.05F, view);
    EXPECT_EQ(outInst->GetLiveCount(), 0U); // skipped frame 2/3

    world.Tick(0.05F, view);
    EXPECT_EQ(outInst->GetLiveCount(), 0U); // skipped frame 3/3

    world.Tick(0.05F, view); // frame 4 catches up full accumulated 0.20s!
    EXPECT_EQ(outInst->GetLiveCount(), inInst->GetLiveCount());
    EXPECT_GE(world.GetStats().quarterRateSkippedTicks, 3U);
}

TEST(VfxWorldTest, AuthoredOverridesApplyBeforeWarmupAndResetWithoutRestart) {
    ScopedTempDir tempDir("authored-override-warmup");
    auto system=BuildConfigurableRateSystem(20.F);
    system.warmUpSeconds=.25F;
    system.parameters.push_back({"BirthRate",ParticleUserParameterType::Float,{20,0,0},1});
    auto& rate=system.emitters[0].emitterUpdate[0].floats["Rate"];
    rate.kind=Asset::ParticleValueKind::UserParameter;rate.parameter="BirthRate";rate.scale=1;
    auto color=Asset::MakeDefaultParticleModule(100U,ParticleModuleType::InitialColor);
    color.colors["Color"].kind=Asset::ParticleValueKind::UserParameter;
    color.colors["Color"].parameter="Tint";
    system.emitters[0].particleSpawn.push_back(color);
    const auto path=tempDir.Path()/"shared.asset";
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(system,path));
    for(const std::uint8_t quality:{std::uint8_t{0},std::uint8_t{2}}) {
        VfxWorld world;world.SetContentRoot(tempDir.Path());world.SetQualityLevel(quality);
        const std::vector<ParticleUserParameter> overrides{
            {"BirthRate",ParticleUserParameterType::Float,{80,0,0},1},
            {"Tint",ParticleUserParameterType::Color,{0,1,0},1}};
        const auto a=world.Spawn("shared.asset",{},1,10);
        const auto b=world.Spawn("shared.asset",{},2,10,overrides);
        ASSERT_TRUE(a.IsValid());ASSERT_TRUE(b.IsValid());
        auto* inherited=world.TryGetInstance(a);
        auto* changed=world.TryGetInstance(b);
        ASSERT_NE(inherited,nullptr);ASSERT_NE(changed,nullptr);
        ASSERT_GT(inherited->GetLiveCount(),0U);
        ASSERT_GT(changed->GetLiveCount(),inherited->GetLiveCount());
        ASSERT_FALSE(inherited->GetEmitterState(0).colG.empty());
        ASSERT_FALSE(changed->GetEmitterState(0).colG.empty());
        EXPECT_NEAR(inherited->GetEmitterState(0).colG.front(),.5F,1e-5F);
        EXPECT_NEAR(changed->GetEmitterState(0).colG.front(),1.F,1e-5F);
        EXPECT_EQ(world.GetStats().chargedParticles,inherited->GetLiveCount()+changed->GetLiveCount());
        // Script override wins; rebuilding must run the warm-up with BOTH layers.
        ASSERT_TRUE(world.SetParameterColor(b,"Tint",{0,0,1},1));
        std::error_code ec;
        const auto time=std::filesystem::last_write_time(path,ec);
        ASSERT_FALSE(ec);
        std::filesystem::last_write_time(path,time+std::chrono::seconds(2),ec);
        ASSERT_FALSE(ec);
        ASSERT_EQ(world.PollHotReload(),1U);
        inherited=world.TryGetInstance(a);changed=world.TryGetInstance(b);
        ASSERT_NE(inherited,nullptr);ASSERT_NE(changed,nullptr);
        ASSERT_GT(changed->GetLiveCount(),inherited->GetLiveCount());
        EXPECT_NEAR(changed->GetEmitterState(0).colB.front(),1.F,1e-5F);
        EXPECT_NEAR(inherited->GetEmitterState(0).colG.front(),.5F,1e-5F);
        const auto count=changed->GetLiveCount();
        const auto births=changed->GetEmitterState(0).nextId;
        ASSERT_TRUE(world.SetAuthoredParameters(b,{}));
        ASSERT_EQ(world.TryGetInstance(b),changed);
        EXPECT_EQ(changed->GetLiveCount(),count);
        EXPECT_EQ(changed->GetEmitterState(0).nextId,births);
        ASSERT_EQ(changed->GetParameters().size(),2U);
        EXPECT_FLOAT_EQ(changed->GetParameters()[1].vector.x,20.F);
        EXPECT_FLOAT_EQ(changed->GetParameters()[0].vector.z,1.F);
        EXPECT_FLOAT_EQ(inherited->GetParameters()[0].vector.y,.5F);
        auto invalid=overrides;invalid.push_back(overrides.front());
        EXPECT_FALSE(world.SetAuthoredParameters(b,invalid));
        EXPECT_FLOAT_EQ(changed->GetParameters()[1].vector.x,20.F);
        // Stale type/name is ignored rather than binding a different shader input.
        const std::vector<ParticleUserParameter> stale{
            {"BirthRate",ParticleUserParameterType::Vector,{999,0,0},1}};
        EXPECT_TRUE(world.SetAuthoredParameters(b,stale));
        EXPECT_FLOAT_EQ(changed->GetParameters()[1].vector.x,20.F);
        ParticleSystemAsset disk;ASSERT_TRUE(Asset::LoadParticleSystemAsset(path,disk));
        EXPECT_EQ(disk.parameters,system.parameters);
    }
}

TEST(VfxWorldTest, HotReloadRecompilesAndPreservesOverridesSafely) {
    ScopedTempDir tempDir("hotreload");
    const std::filesystem::path assetPath = tempDir.Path() / "VFX" / "hot.aefx";
    std::filesystem::create_directories(assetPath.parent_path());
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(BuildConfigurableRateSystem(10.0F), assetPath));

    VfxWorld world;
    world.SetProjectRoot(tempDir.Path());
    const VfxHandle handle = world.Spawn("VFX/hot.aefx", {}, 42ULL, 1234U);
    ASSERT_TRUE(handle.IsValid());
    EXPECT_TRUE(world.SetParameterColor(handle, "Tint", Math::Color{0.1F, 0.9F, 0.2F}, 0.75F));

    world.Tick(0.05F);
    EXPECT_EQ(world.GetStats().hotReloadCount, 0U);

    // Ensure distinct filesystem modification time.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(BuildConfigurableRateSystem(120.0F), assetPath));
    // Bump last_write_time explicitly in case coarse filesystem clocks coincide.
    std::error_code ec;
    const auto oldTime = std::filesystem::last_write_time(assetPath, ec);
    if (!ec) {
        std::filesystem::last_write_time(assetPath, oldTime + std::chrono::seconds(2), ec);
    }

    EXPECT_EQ(world.PollHotReload(), 1U);
    EXPECT_EQ(world.GetStats().hotReloadCount, 1U);
    ASSERT_TRUE(world.IsAlive(handle));

    const VfxInstance* reloaded = world.TryGetInstance(handle);
    ASSERT_NE(reloaded, nullptr);
    EXPECT_EQ(reloaded->GetInstanceSeed(), 1234U);
    ASSERT_EQ(reloaded->GetParameters().size(), 1U);
    EXPECT_NEAR(reloaded->GetParameters()[0].vector.y, 0.9F, 1e-5F);
    EXPECT_NEAR(reloaded->GetParameters()[0].alpha, 0.75F, 1e-5F);

    // Corrupt reload leaves the running instance intact.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    {
        std::ofstream bad(assetPath, std::ios::binary | std::ios::trunc);
        bad << "not valid aefx";
    }
    EXPECT_EQ(world.PollHotReload(), 0U);
    EXPECT_TRUE(world.IsAlive(handle));
}


TEST(VfxSimulationOwnershipTest, DefaultsEveryEmitterToCpuOwner) {
    VfxSimulationOwnershipManager manager;
    manager.Reset(3U);
    ASSERT_EQ(manager.GetEmitterCount(), 3U);
    for (std::size_t i = 0U; i < manager.GetEmitterCount(); ++i) {
        const VfxEmitterOwnership* entry = manager.TryGet(i);
        ASSERT_NE(entry, nullptr);
        EXPECT_TRUE(entry->CanSimulateCpu());
        EXPECT_FALSE(entry->CanSimulateGpu());
    }
    EXPECT_EQ(manager.TryGet(3U), nullptr);
}

TEST(VfxSimulationOwnershipTest, TransferBlocksBothSimulatorsUntilCommitted) {
    VfxSimulationOwnershipManager manager;
    manager.Reset(1U);
    ASSERT_TRUE(manager.BeginTransfer(0U, VfxSimulationOwner::Gpu, 17U));
    const VfxEmitterOwnership* pending = manager.TryGet(0U);
    ASSERT_NE(pending, nullptr);
    EXPECT_EQ(pending->phase, VfxOwnershipPhase::TransferPending);
    EXPECT_FALSE(pending->CanSimulateCpu());
    EXPECT_FALSE(pending->CanSimulateGpu());

    EXPECT_FALSE(manager.CompleteTransfer(0U, 16U, true));
    EXPECT_TRUE(manager.CompleteTransfer(0U, 17U, true));
    const VfxEmitterOwnership* committed = manager.TryGet(0U);
    ASSERT_NE(committed, nullptr);
    EXPECT_TRUE(committed->CanSimulateGpu());
    EXPECT_FALSE(committed->CanSimulateCpu());
}

TEST(VfxSimulationOwnershipTest, FailedMigrationDoesNotResumeStaleCpuOrGpuState) {
    VfxSimulationOwnershipManager manager;
    manager.Reset(1U);
    ASSERT_TRUE(manager.BeginTransfer(0U, VfxSimulationOwner::Gpu, 21U));
    ASSERT_TRUE(manager.CompleteTransfer(0U, 21U, false));
    const VfxEmitterOwnership* failed = manager.TryGet(0U);
    ASSERT_NE(failed, nullptr);
    EXPECT_EQ(failed->phase, VfxOwnershipPhase::Unavailable);
    EXPECT_FALSE(failed->CanSimulateCpu());
    EXPECT_FALSE(failed->CanSimulateGpu());
}

TEST(VfxSimulationOwnershipTest, AbortedTransferRestoresPreviousOwner) {
    VfxSimulationOwnershipManager manager;
    manager.Reset(1U);
    ASSERT_TRUE(manager.BeginTransfer(0U, VfxSimulationOwner::Gpu, 31U));
    EXPECT_FALSE(manager.AbortTransfer(0U, 30U));
    ASSERT_TRUE(manager.AbortTransfer(0U, 31U));
    const VfxEmitterOwnership* restored = manager.TryGet(0U);
    ASSERT_NE(restored, nullptr);
    EXPECT_TRUE(restored->CanSimulateCpu());
    EXPECT_FALSE(restored->CanSimulateGpu());
}

TEST(VfxSimulationOwnershipTest, GpuDeviceLossNeverFallsBackToStaleCpuState) {
    VfxSimulationOwnershipManager manager;
    manager.Reset(1U);
    ASSERT_TRUE(manager.BeginTransfer(0U, VfxSimulationOwner::Gpu, 41U));
    ASSERT_TRUE(manager.CompleteTransfer(0U, 41U, true));
    ASSERT_TRUE(manager.MarkGpuUnavailable(0U));
    const VfxEmitterOwnership* lost = manager.TryGet(0U);
    ASSERT_NE(lost, nullptr);
    EXPECT_EQ(lost->phase, VfxOwnershipPhase::Unavailable);
    EXPECT_FALSE(lost->CanSimulateCpu());
    EXPECT_FALSE(lost->CanSimulateGpu());
}


TEST(VfxSimulationOwnershipTest, UnsupportedRequestedBackendCanBeHeldUnavailable) {
    VfxSimulationOwnershipManager manager;
    manager.Reset(1U);
    ASSERT_TRUE(manager.MarkUnavailable(0U));
    const VfxEmitterOwnership* entry = manager.TryGet(0U);
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->phase, VfxOwnershipPhase::Unavailable);
    EXPECT_FALSE(entry->CanSimulateCpu());
    EXPECT_FALSE(entry->CanSimulateGpu());
}

} // namespace
} // namespace AE::VFX::Tests
