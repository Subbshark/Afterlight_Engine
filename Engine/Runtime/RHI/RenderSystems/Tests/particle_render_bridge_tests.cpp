// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "particle_render_bridge.h"
#include "compute_system.h"
#include "null_render_device.h"
#include "render_queue.h"
#include "scalar.h"
#include "particle_system_asset.h"
#include "vfx_templates.h"
#include "vfx_flipbook.h"
#include "vfx_gpu_compute_shaders.h"
#include "vfx_world.h"

#include <limits>
#include <cmath>

#include <gtest/gtest.h>

namespace AE::Render::Tests {

TEST(ParticleRenderBridgeTest, ArcRendererBuildsAllCriticalCinderRingsWithBoundedLowTessellation) {
    const auto system=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::CinderRings);
    const auto run=[&](std::uint8_t quality){VFX::VfxWorld world;world.SetQualityLevel(quality);
        const auto h=world.SpawnFromAsset("cinder-ring-test",system);EXPECT_TRUE(h.IsValid());
        for(int i=0;i<58;++i)world.Tick(1.F/30.F);
        VfxDrawList draw;ParticleRenderBridge::ExtractVfx(world,draw,{3,3,8},{0,0,-1});
        EXPECT_GE(draw.ribbonBatches.size(),6U); // two planar arcs for each of three rolling rings
        for(const auto& b:draw.ribbonBatches)EXPECT_FALSE(b.connectedTrail);
        EXPECT_GT(draw.lightCandidates.size(),0U);
        return draw.stats.ribbonVerticesExtracted;};
    EXPECT_GT(run(2U),run(0U));
}
TEST(ParticleRenderBridgeTest, CastRelativeArcOrientationIsCapturedForEachWorldSpaceBirth) {
    auto system = VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& em = system.emitters[0];
    em.space = Asset::ParticleSimSpace::World;
    em.emitterUpdate.clear();
    auto burst = Asset::MakeDefaultParticleModule(17U, Asset::ParticleModuleType::SpawnBurst);
    burst.ints["Count"] = 1;
    burst.ints["Cycles"] = 2;
    burst.floats["Interval"].constant = 0.3F;
    em.emitterUpdate.push_back(burst);
    auto arc = Asset::MakeDefaultParticleModule(18U, Asset::ParticleModuleType::ArcRenderer);
    arc.vectors["Axis"].constant = {0.F, 0.F, 1.F};
    arc.ints["AxisSpace"] = 1;
    em.render = {arc};
    VFX::VfxOwner owner{};
    ASSERT_TRUE(Math::TryMakeAxisAngle({0.F, 1.F, 0.F}, Math::kPi / 2.F, owner.rotation));
    VFX::VfxWorld world;
    const auto h = world.SpawnFromAsset("cast-axis",system,owner);
    ASSERT_TRUE(h.IsValid());
    world.Tick(0.1F);
    const auto* instance = world.TryGetInstance(h);
    ASSERT_NE(instance,nullptr);
    ASSERT_EQ(instance->GetEmitterState(0).spawnOrientation.size(),1U);
    owner.rotation = {};
    ASSERT_TRUE(world.SetOwner(h,owner));
    for (int i=0;i<3;++i) world.Tick(0.1F);
    VfxDrawList draw;
    ParticleRenderBridge::ExtractVfx(world,draw,{0,0,6},{0,0,-1});
    ASSERT_EQ(draw.ribbonBatches.size(),2U);
    bool xPlane=false,zPlane=false;
    for (const auto& batch:draw.ribbonBatches) {
        float minX=100.F,maxX=-100.F,minZ=100.F,maxZ=-100.F;
        for (const auto& v:batch.vertices) {
            minX=std::min(minX,v.position.x);maxX=std::max(maxX,v.position.x);
            minZ=std::min(minZ,v.position.z);maxZ=std::max(maxZ,v.position.z);
        }
        xPlane |= (maxX-minX<1e-4F && maxZ-minZ>1.F);
        zPlane |= (maxZ-minZ<1e-4F && maxX-minX>1.F);
    }
    EXPECT_TRUE(xPlane) << "first world-space arc keeps its birth orientation";
    EXPECT_TRUE(zPlane) << "subsequent birth follows the new heading";

    // Existing assets use simulation axes and must neither allocate nor rotate the new attribute.
    em.render[0].ints["AxisSpace"] = 0;
    VFX::VfxWorld legacy;
    ASSERT_TRUE(Math::TryMakeAxisAngle({0.F,1.F,0.F},Math::kPi/2.F,owner.rotation));
    const auto legacyHandle = legacy.SpawnFromAsset("legacy-axis",system,owner);
    ASSERT_TRUE(legacyHandle.IsValid());
    legacy.Tick(0.1F);
    ASSERT_NE(legacy.TryGetInstance(legacyHandle),nullptr);
    EXPECT_TRUE(legacy.TryGetInstance(legacyHandle)->GetEmitterState(0).spawnOrientation.empty());
    ParticleRenderBridge::ExtractVfx(legacy,draw,{0,0,6},{0,0,-1});
    ASSERT_EQ(draw.ribbonBatches.size(),1U);
    for (const auto& v:draw.ribbonBatches.front().vertices) EXPECT_NEAR(v.position.z,0.F,1e-5F);
}

TEST(ParticleRenderBridgeTest, ArcCandidatesAreBoundedAndPreferCenteredOverOffscreen) {
    auto system=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);system.emitters[0].emitterUpdate.clear();
    auto burst=Asset::MakeDefaultParticleModule(17U,Asset::ParticleModuleType::SpawnBurst);burst.ints["Count"]=1;system.emitters[0].emitterUpdate.push_back(burst);
    system.emitters[0].render={Asset::MakeDefaultParticleModule(18U,Asset::ParticleModuleType::ArcRenderer)};
    VFX::VfxWorld world;world.SetQualityLevel(0);for(int i=0;i<28;++i){VFX::VfxOwner owner;owner.position={100.F+static_cast<float>(i),0,-5};ASSERT_TRUE(world.SpawnFromAsset("arc-budget",system,owner).IsValid());}
    VFX::VfxOwner center;center.position={0,0,-5};ASSERT_TRUE(world.SpawnFromAsset("arc-budget",system,center).IsValid());world.Tick(1.F/30.F);
    VfxDrawList draw;ParticleRenderBridge::ExtractVfx(world,draw,{0,0,0},{0,0,-1});EXPECT_EQ(draw.ribbonBatches.size(),24U);
    bool near=false;for(const auto& batch:draw.ribbonBatches)for(const auto& v:batch.vertices)if(std::abs(v.position.x)<2.F)near=true;EXPECT_TRUE(near);
}


TEST(ParticleRenderBridgeTest, BeamUsesCapturedOrientationAndSharedLowBudget) {
    auto system=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& em=system.emitters[0];em.space=Asset::ParticleSimSpace::World;
    em.emitterUpdate.clear();
    auto burst=Asset::MakeDefaultParticleModule(17U,Asset::ParticleModuleType::SpawnBurst);
    burst.ints["Count"]=1;em.emitterUpdate.push_back(burst);
    auto beam=Asset::MakeDefaultParticleModule(18U,Asset::ParticleModuleType::BeamRenderer);
    beam.vectors["Axis"].constant={1,0,0};beam.floats["Length"].constant=5.F;beam.ints["AxisSpace"]=1;em.render={beam};
    VFX::VfxWorld world;world.SetQualityLevel(0);VFX::VfxOwner owner{};
    ASSERT_TRUE(Math::TryMakeAxisAngle({0,1,0},Math::kPi/2,owner.rotation));
    const auto h=world.SpawnFromAsset("beam-axis",system,owner);ASSERT_TRUE(h.IsValid());world.Tick(1.F/30.F);
    const auto* instance=world.TryGetInstance(h);ASSERT_NE(instance,nullptr);
    ASSERT_EQ(instance->GetEmitterState(0).spawnOrientation.size(),1U);
    owner.rotation={};ASSERT_TRUE(world.SetOwner(h,owner));world.Tick(1.F/30.F);
    VfxDrawList draw;ParticleRenderBridge::ExtractVfx(world,draw,{0,3,6},{0,0,-1});
    ASSERT_EQ(draw.ribbonBatches.size(),1U);
    EXPECT_EQ(draw.ribbonBatches[0].vertices.size(),8U*24U*3U);
    EXPECT_FALSE(draw.ribbonBatches[0].connectedTrail);
    float minZ=100.F,maxX=-100.F,minX=100.F;
    for(const auto& v:draw.ribbonBatches[0].vertices){minZ=std::min(minZ,v.position.z);minX=std::min(minX,v.position.x);maxX=std::max(maxX,v.position.x);}
    EXPECT_NEAR(minZ,-5.F,1e-4F);EXPECT_LT(maxX-minX,1.5F);
}
TEST(ParticleRenderBridgeTest, AstralRuptureKeepsCriticalStagesWithinSharedBudget) {
    const auto system=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::AstralRupture);
    for(std::uint8_t q:{0U,2U}) {
        VFX::VfxWorld world;world.SetQualityLevel(q);
        ASSERT_TRUE(world.SpawnFromAsset("astral-stress",system).IsValid());
        std::size_t peak=0;
        for(int i=0;i<255;++i){
            world.Tick(1.F/30.F);
            if(i%10!=0)continue;
            VfxDrawList draw;ParticleRenderBridge::ExtractVfx(world,draw,{3,5,12},{0,0,-1});
            EXPECT_LE(draw.ribbonBatches.size(),q==0?24U:64U);
            for(const auto& b:draw.ribbonBatches)EXPECT_FALSE(b.connectedTrail);
            EXPECT_LE(draw.stats.ribbonVerticesExtracted,(q==0?24U*24U*24U:64U*72U*24U));
            if(i>=105&&i<=125){EXPECT_GE(draw.ribbonBatches.size(),9U);EXPECT_FALSE(draw.lightCandidates.empty());}
            peak=std::max(peak,draw.ribbonBatches.size());
        }
        EXPECT_GE(peak,10U);
    }
}
TEST(ParticleRenderBridgeTest, ConnectedRibbonAloneOptsIntoTiledTrailShader) {
    auto system=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& em=system.emitters[0];em.emitterUpdate.clear();
    auto burst=Asset::MakeDefaultParticleModule(17U,Asset::ParticleModuleType::SpawnBurst);
    burst.ints["Count"]=4;em.emitterUpdate.push_back(burst);
    for(auto& m:em.particleSpawn)if(m.type==Asset::ParticleModuleType::ShapePoint)
        m=Asset::MakeDefaultParticleModule(m.id,Asset::ParticleModuleType::ShapeBox);
    em.render={Asset::MakeDefaultParticleModule(18U,Asset::ParticleModuleType::RibbonRenderer)};
    VFX::VfxWorld world;
    ASSERT_TRUE(world.SpawnFromAsset("connected-ribbon",system).IsValid());world.Tick(.1F);
    VfxDrawList draw;ParticleRenderBridge::ExtractVfx(world,draw,{0,0,6},{0,0,-1});
    ASSERT_EQ(draw.ribbonBatches.size(),1U);
    EXPECT_TRUE(draw.ribbonBatches[0].connectedTrail);
    EXPECT_EQ(draw.ribbonBatches[0].vertices.size(),18U);
}
TEST(ParticleRenderBridgeTest, ExtractVfx_EmitsParticleColoredPointLightsInWorldSpace) {
    Asset::ParticleSystemAsset asset = VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    asset.looping = true;
    asset.duration = 1.0F;
    asset.emitters[0].maxParticles = 64U;
    asset.emitters[0].emitterUpdate[0].floats["Rate"].constant = 20.0F;

    auto initialColor = Asset::MakeDefaultParticleModule(501U, Asset::ParticleModuleType::InitialColor);
    initialColor.colors["Color"].constant = Math::Color{0.25F, 0.5F, 0.75F};
    initialColor.colors["Color"].alpha = 0.5F;
    asset.emitters[0].particleSpawn.push_back(std::move(initialColor));

    auto lightRenderer = Asset::MakeDefaultParticleModule(502U, Asset::ParticleModuleType::LightRenderer);
    lightRenderer.floats["Radius"].constant = 6.0F;
    lightRenderer.floats["Intensity"].constant = 4.0F;
    asset.emitters[0].render[0] = std::move(lightRenderer);

    VFX::VfxWorld world;
    const VFX::VfxHandle handle = world.SpawnFromAsset("light_renderer_test", asset);
    ASSERT_TRUE(handle.IsValid());
    world.Tick(0.25F);

    VfxDrawList drawList;
    ParticleRenderBridge::ExtractVfx(world, drawList, Math::Vector3{}, Math::Vector3{0.0F, 0.0F, -1.0F});
    ASSERT_FALSE(drawList.lightCandidates.empty());
    EXPECT_EQ(drawList.stats.lightCandidatesExtracted, drawList.lightCandidates.size());
    EXPECT_EQ(drawList.stats.lightCandidatesTruncated, 0U);
    const VfxLightInstance& light = drawList.lightCandidates.front();
    EXPECT_NEAR(light.color.x, 0.25F, 1.0e-5F);
    EXPECT_NEAR(light.color.y, 0.5F, 1.0e-5F);
    EXPECT_NEAR(light.color.z, 0.75F, 1.0e-5F);
    EXPECT_NEAR(light.intensity, 2.0F, 1.0e-5F) << "particle alpha scales emitted light energy";
    EXPECT_FLOAT_EQ(light.range, 6.0F);
}

TEST(ParticleRenderBridgeTest, GasTemplatesEmitFractionalAtlasFramesAndBoundedLightAtLow) {
    VFX::VfxWorld world;
    world.SetQualityLevel(0U);
    const auto fire = world.SpawnFromAsset("fire",VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Fire));
    const auto smoke = world.SpawnFromAsset("smoke",VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Smoke));
    ASSERT_TRUE(fire.IsValid()); ASSERT_TRUE(smoke.IsValid());
    for (int i=0;i<25;++i) world.Tick(1.0F/30.0F);
    VfxDrawList draw;
    ParticleRenderBridge::ExtractVfx(world,draw,{}, {0.0F,0.0F,-1.0F});
    unsigned int seen=0;
    for (const auto& batch:draw.batches) {
        if (VFX::ParseBuiltinFlipbook(batch.texturePath)==VFX::BuiltinFlipbook::None) continue;
        EXPECT_EQ(batch.rows,VFX::kBuiltinFlipbookGrid);
        EXPECT_EQ(batch.cols,VFX::kBuiltinFlipbookGrid);
        EXPECT_EQ(batch.frameBlend,1);
        bool fractional=false;
        for (const auto& sprite:batch.instances) {
            EXPECT_GE(sprite.frame,0.0F); EXPECT_LE(sprite.frame,15.0F);
            fractional |= std::abs(sprite.frame-std::round(sprite.frame))>0.01F;
        }
        EXPECT_TRUE(fractional);
        ++seen;
    }
    EXPECT_EQ(seen,2U);
    EXPECT_EQ(draw.lightCandidates.size(),1U);
}

TEST(ParticleRenderBridgeTest, HeatHazeExtractsLocalRefractionWithoutColoredSprite) {
    auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::HeatHaze);
    ASSERT_EQ(asset.emitters.size(),1U);
    VFX::VfxWorld world;
    const auto heat=world.SpawnFromAsset("heat",asset);
    ASSERT_TRUE(heat.IsValid());
    for (int i=0;i<30;++i) world.Tick(1.0F/30.0F);
    VfxDrawList draw;
    ParticleRenderBridge::ExtractVfx(world,draw,{}, {0.0F,0.0F,-1.0F});
    ASSERT_FALSE(draw.heatCandidates.empty());
    EXPECT_TRUE(draw.batches.empty());
    EXPECT_EQ(draw.stats.heatCandidatesExtracted,draw.heatCandidates.size());
    for (const auto& candidate:draw.heatCandidates) {
        EXPECT_FLOAT_EQ(candidate.radius,0.55F);
        EXPECT_FLOAT_EQ(candidate.intensity,8.0F);
        EXPECT_GT(candidate.opacity,0.0F);
    }
    asset.emitters.front().render.front().floats["Intensity"].constant=0.0F;
    VFX::VfxWorld off;
    ASSERT_TRUE(off.SpawnFromAsset("heat_off",asset).IsValid());
    for (int i=0;i<30;++i) off.Tick(1.0F/30.0F);
    ParticleRenderBridge::ExtractVfx(off,draw,{}, {0.0F,0.0F,-1.0F});
    EXPECT_TRUE(draw.heatCandidates.empty());
    EXPECT_EQ(draw.stats.heatCandidatesExtracted,0U);
}

TEST(ParticleRenderBridgeTest, HeatOverflowRetainsCenteredSourceRegardlessOfSpawnOrder) {
    auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::HeatHaze);
    asset.emitters.front().space=Asset::ParticleSimSpace::Local;
    const auto run=[&](bool centeredFirst) {
        VFX::VfxWorld world;
        world.SetQualityLevel(2U);
        const auto add=[&](float x, std::uint32_t seed) {
            VFX::VfxOwner owner{};
            owner.position={x,0.0F,-4.0F};
            EXPECT_TRUE(world.SpawnFromAsset("heat_overflow",asset,owner,0U,seed).IsValid());
        };
        if (centeredFirst) add(0.0F,99U);
        for (std::uint32_t i=0U;i<40U;++i) add(i%2U==0U ? 20.0F : -20.0F,i+1U);
        if (!centeredFirst) add(0.0F,99U);
        for (int i=0;i<45;++i) world.Tick(1.0F/30.0F);
        VfxDrawList draw;
        ParticleRenderBridge::ExtractVfx(world,draw,{}, {0.0F,0.0F,-1.0F});
        EXPECT_EQ(draw.heatCandidates.size(),kMaximumVfxHeatCandidatesPerFrame);
        EXPECT_EQ(draw.stats.heatCandidatesExtracted,draw.heatCandidates.size());
        EXPECT_GT(draw.stats.heatCandidatesTruncated,0U);
        return std::count_if(draw.heatCandidates.begin(),draw.heatCandidates.end(),
            [](const auto& h){return std::abs(h.position.x)<2.0F;});
    };
    const auto first=run(true);
    const auto last=run(false);
    EXPECT_GT(first,0);
    EXPECT_EQ(first,last);
}

TEST(ParticleRenderBridgeTest, BuildGpuParticleSeed_PacksCpuSoaAndPreservesIdentity) {
    VFX::VfxEmitterState state;
    state.liveCount = 2U;
    state.posX = {1.0F, 2.0F};
    state.posY = {3.0F, 4.0F};
    state.posZ = {5.0F, 6.0F};
    state.velX = {0.1F, 0.2F};
    state.velY = {0.3F, 0.4F};
    state.velZ = {0.5F, 0.6F};
    state.age = {0.25F, 0.5F};
    state.lifetime = {2.0F, 3.0F};
    state.colR = {1.0F, 0.5F};
    state.colG = {0.75F, 0.25F};
    state.colB = {0.5F, 1.0F};
    state.colA = {1.0F, 0.8F};
    state.sizeX = {1.0F, 2.0F};
    state.sizeY = {1.5F, 2.5F};
    state.rotation = {45.0F, 90.0F};
    state.spin = {90.0F, 180.0F};
    state.id = {17U, 29U};
    state.seed = {101U, 202U};

    std::vector<VfxGpuParticleState> gpuParticles;
    std::string error;
    ASSERT_TRUE(ParticleRenderBridge::BuildGpuParticleSeed(state, gpuParticles, &error)) << error;
    ASSERT_EQ(gpuParticles.size(), 2U);
    EXPECT_FLOAT_EQ(gpuParticles[1].positionZ, 6.0F);
    EXPECT_FLOAT_EQ(gpuParticles[0].velocityY, 0.3F);
    EXPECT_FLOAT_EQ(gpuParticles[1].ageSeconds, 0.5F);
    EXPECT_FLOAT_EQ(gpuParticles[0].lifetimeSeconds,1.75F);
    EXPECT_FLOAT_EQ(gpuParticles[1].lifetimeSeconds,2.5F);
    EXPECT_FLOAT_EQ(gpuParticles[1].colorG, 0.25F);
    EXPECT_FLOAT_EQ(gpuParticles[0].sizeY, 1.5F);
    EXPECT_FLOAT_EQ(gpuParticles[1].rotationRadians, Math::kPi / 2.0F);
    EXPECT_FLOAT_EQ(gpuParticles[1].spinRadiansPerSecond, Math::kPi);
    EXPECT_EQ(gpuParticles[0].id, 17U);
    EXPECT_EQ(gpuParticles[1].seed, 202U);
    EXPECT_EQ(gpuParticles[0].flags, kVfxGpuParticleAlive);
    EXPECT_TRUE(error.empty());
}

TEST(ParticleRenderBridgeTest, GpuMigrationReservesProgramCapacityBeforeOwnershipTransfer) {
    Asset::ParticleSystemAsset asset =
        VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    asset.emitters[0].maxParticles = 257U;
    asset.emitters[0].emitterUpdate.clear();
    asset.emitters[0].particleSpawn.clear();
    asset.emitters[0].particleUpdate.clear();

    VFX::VfxWorld world;
    const VFX::VfxHandle handle = world.SpawnFromAsset("gpu-capacity-migration", asset);
    ASSERT_TRUE(handle.IsValid());
    VFX::VfxInstance* const instance = world.TryGetInstance(handle);
    ASSERT_NE(instance, nullptr);
    ASSERT_EQ(instance->GetProgram(0U).maxParticles, 257U);

    NullRenderDevice device;
    VfxGpuEmitterBuffers buffers(device);
    ASSERT_TRUE(buffers.Initialize(1U));
    ASSERT_LT(buffers.GetCapacity(), instance->GetProgram(0U).maxParticles);

    std::string error;
    ASSERT_TRUE(ParticleRenderBridge::MigrateEmitterToGpu(
        *instance, 0U, 73U, buffers, &error)) << error;
    EXPECT_GE(buffers.GetCapacity(), instance->GetProgram(0U).maxParticles);
    EXPECT_TRUE(instance->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu());
}

TEST(ParticleRenderBridgeTest, GpuMigrationDoesNotOverwriteAnAlreadySeededResourceSet) {
    Asset::ParticleSystemAsset asset =
        VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    asset.emitters[0].emitterUpdate.clear();
    asset.emitters[0].particleSpawn.clear();
    asset.emitters[0].particleUpdate.clear();

    VFX::VfxWorld world;
    const VFX::VfxHandle handle = world.SpawnFromAsset("gpu-seeded-migration", asset);
    ASSERT_TRUE(handle.IsValid());
    VFX::VfxInstance* const instance = world.TryGetInstance(handle);
    ASSERT_NE(instance, nullptr);

    NullRenderDevice device;
    VfxGpuEmitterBuffers buffers(device);
    ASSERT_TRUE(buffers.UploadInitialState(std::span<const VfxGpuParticleState>{}));
    const BufferHandle seededBuffer = buffers.GetCurrentParticleBuffer();

    std::string error;
    EXPECT_FALSE(ParticleRenderBridge::MigrateEmitterToGpu(
        *instance, 0U, 74U, buffers, &error));
    EXPECT_NE(error.find("unseeded"), std::string::npos);
    EXPECT_EQ(buffers.GetCurrentParticleBuffer(), seededBuffer);
    EXPECT_TRUE(buffers.HasSeedState());
    EXPECT_TRUE(instance->GetSimulationOwnership().TryGet(0U)->CanSimulateCpu());
}

TEST(ParticleRenderBridgeTest, BuildGpuParticleSeed_RejectsInvalidStateWithoutOverwritingOutput) {
    VFX::VfxEmitterState state;
    state.liveCount = 1U;
    state.posX = {1.0F};
    state.posY = {2.0F};
    state.posZ = {3.0F};
    state.velX = {0.0F};
    state.velY = {0.0F};
    state.velZ = {0.0F};
    state.age = {0.0F};
    state.lifetime = {1.0F};
    state.colR = {1.0F};
    state.colG = {1.0F};
    state.colB = {1.0F};
    state.colA = {1.0F};
    state.sizeX = {1.0F};
    state.sizeY = {1.0F};
    state.rotation = {0.0F};
    state.spin = {0.0F};
    state.id = {7U};
    state.seed = {}; // Deliberately incomplete required lane.

    std::vector<VfxGpuParticleState> output{VfxGpuParticleState{}};
    output[0].id = 999U;
    std::string error;
    EXPECT_FALSE(ParticleRenderBridge::BuildGpuParticleSeed(state, output, &error));
    ASSERT_EQ(output.size(), 1U);
    EXPECT_EQ(output[0].id, 999U);
    EXPECT_FALSE(error.empty());

    state.seed = {1U};
    state.posY[0] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(ParticleRenderBridge::BuildGpuParticleSeed(state, output, &error));
    EXPECT_EQ(output[0].id, 999U);
}

TEST(ParticleRenderBridgeTest, ValidateParticleRenderSnapshot_AcceptsValidAndTruncatedBatches) {
    ParticleRenderSnapshot valid;
    valid.sourceParticleCount = 1U;
    valid.items.push_back({Scene::Entity{2U, 1U}, Math::Vector3{1.0F, 2.0F, 3.0F}, 1.0F, 3.0F, 7U});
    EXPECT_TRUE(ValidateParticleRenderSnapshot(valid));
    valid.truncated = true;
    valid.sourceParticleCount = 3U;
    EXPECT_TRUE(ValidateParticleRenderSnapshot(valid, 1U));
}

TEST(ParticleRenderBridgeTest, ValidateParticleRenderSnapshot_RejectsInconsistentOrUnsafeBatches) {
    ParticleRenderSnapshot snapshot;
    snapshot.sourceParticleCount = 1U;
    snapshot.items.push_back({Scene::Entity{2U, 1U}, {}, 1.0F, 0.0F, 1U});
    EXPECT_FALSE(ValidateParticleRenderSnapshot(snapshot, 0U));
    snapshot.items[0].sequence = 0U;
    EXPECT_FALSE(ValidateParticleRenderSnapshot(snapshot));
    snapshot.items[0].sequence = 1U;
    snapshot.items[0].entity = Scene::kInvalidEntity;
    EXPECT_FALSE(ValidateParticleRenderSnapshot(snapshot));
    snapshot.items[0].entity = Scene::Entity{2U, 1U};
    snapshot.sourceParticleCount = 0U;
    EXPECT_FALSE(ValidateParticleRenderSnapshot(snapshot));
}

TEST(ParticleRenderBridgeTest, Extract_CopiesEnabledParticlesWithStableOrdering) {
    Scene::ParticleRuntime runtime;
    const Scene::Entity first{2U, 1U};
    const Scene::Entity second{1U, 1U};
    ASSERT_TRUE(runtime.Attach(first, Scene::ParticleEmitterComponent{4U}));
    ASSERT_TRUE(runtime.Attach(second, Scene::ParticleEmitterComponent{4U}));
    ASSERT_TRUE(runtime.EmitDetailed(
                       first, Scene::ParticleEmission{1U, Math::Vector3{0.0F, 0.0F, 3.0F}, {}, 2.0F})
                    .IsAccepted());
    ASSERT_TRUE(runtime.EmitDetailed(
                       second, Scene::ParticleEmission{1U, Math::Vector3{0.0F, 0.0F, 5.0F}, {}, 2.0F})
                    .IsAccepted());

    const ParticleRenderSnapshot snapshot = ParticleRenderBridge::Extract(runtime);
    ASSERT_EQ(snapshot.sourceParticleCount, 2U);
    ASSERT_EQ(snapshot.items.size(), 2U);
    EXPECT_FALSE(snapshot.truncated);
    EXPECT_EQ(snapshot.items[0].entity, second);
    EXPECT_EQ(snapshot.items[0].sortDepth, 5.0F);
    EXPECT_EQ(snapshot.items[1].entity, first);
    EXPECT_EQ(snapshot.items[1].sortDepth, 3.0F);
}

TEST(ParticleRenderBridgeTest, Extract_FiltersDisabledAndHonorsHardCap) {
    Scene::ParticleRuntime runtime;
    const Scene::Entity enabled{3U, 1U};
    const Scene::Entity disabled{4U, 1U};
    ASSERT_TRUE(runtime.Attach(enabled, Scene::ParticleEmitterComponent{4U}));
    ASSERT_TRUE(runtime.Attach(disabled, Scene::ParticleEmitterComponent{4U}));
    ASSERT_TRUE(runtime.EmitDetailed(enabled, Scene::ParticleEmission{3U, {}, {}, 2.0F}).IsAccepted());
    ASSERT_TRUE(runtime.EmitDetailed(disabled, Scene::ParticleEmission{2U, {}, {}, 2.0F}).IsAccepted());
    ASSERT_EQ(runtime.SetEnabledDetailed(disabled, false).code, Scene::ParticleRuntimeCode::Applied);

    const ParticleRenderSnapshot snapshot = ParticleRenderBridge::Extract(runtime, 2U);
    EXPECT_EQ(snapshot.sourceParticleCount, 3U);
    EXPECT_EQ(snapshot.items.size(), 2U);
    EXPECT_TRUE(snapshot.truncated);
    for (const ParticleRenderItem& item : snapshot.items) {
        EXPECT_EQ(item.entity, enabled);
    }
}

TEST(ParticleRenderBridgeTest, Extract_ZeroCapDoesNotCopyState) {
    Scene::ParticleRuntime runtime;
    ASSERT_TRUE(runtime.Attach({5U, 1U}, Scene::ParticleEmitterComponent{2U}));
    ASSERT_TRUE(runtime.EmitDetailed({5U, 1U}, Scene::ParticleEmission{1U, {}, {}, 2.0F}).IsAccepted());

    const ParticleRenderSnapshot snapshot = ParticleRenderBridge::Extract(runtime, 0U);
    EXPECT_TRUE(snapshot.items.empty());
    EXPECT_EQ(snapshot.sourceParticleCount, 0U);
    EXPECT_TRUE(snapshot.truncated);
}

TEST(ParticleRenderBridgeTest, RenderQueue_RejectsInvalidSnapshotWithoutMutatingExistingItems) {
    RenderQueue queue;
    queue.particleItems = {{{8U, 1U}, {}, 1.0F, 2.0F, 1U}};
    const RenderQueue before = queue;

    ParticleRenderSnapshot invalidSnapshot;
    invalidSnapshot.sourceParticleCount = 1U;
    invalidSnapshot.items = {{{9U, 1U}, Math::Vector3{std::numeric_limits<float>::infinity(), 0.0F, 0.0F},
                               1.0F, 2.0F, 2U}};

    queue.AppendParticleSnapshot(invalidSnapshot);

    EXPECT_EQ(queue.particleItems, before.particleItems);
    EXPECT_TRUE(queue.particleItemsTruncated);
}

TEST(ParticleRenderBridgeTest, RenderQueue_AppendsCopiesAndSortsParticleItemsDeterministically) {
    RenderQueue queue;
    ParticleRenderSnapshot snapshot;
    snapshot.sourceParticleCount = 3U;
    snapshot.items = {
        {{9U, 1U}, {}, 1.0F, 1.0F, 2U},
        {{8U, 1U}, {}, 1.0F, 3.0F, 1U},
        {{8U, 1U}, {}, 1.0F, 3.0F, 2U},
    };
    snapshot.truncated = true;

    queue.AppendParticleSnapshot(snapshot);
    queue.Sort();
    ASSERT_EQ(queue.particleItems.size(), 3U);
    EXPECT_TRUE(queue.particleItemsTruncated);
    EXPECT_EQ(queue.particleItems[0].sequence, 1U);
    EXPECT_EQ(queue.particleItems[1].sequence, 2U);
    EXPECT_EQ(queue.particleItems[2].entity, (Scene::Entity{9U, 1U}));
}

TEST(ParticleRenderBridgeTest, GpuProgramCompatibility_AcceptsRateBurstAndBoundedRandomSpawnRejectsDistance) {
    VFX::ParticleProgram program;
    program.enabled = true;
    program.space = Asset::ParticleSimSpace::World;
    program.renderers.push_back(VFX::VfxRendererDesc{});
    std::string error;

    EXPECT_TRUE(IsVfxGpuEmitterProgramCompatible(program, &error)) << error;
    VFX::VfxEmitterUpdateOp rate;
    rate.type = Asset::ParticleModuleType::SpawnRate;
    program.emitterUpdateOps.push_back(rate);
    EXPECT_TRUE(IsVfxGpuEmitterProgramCompatible(program, &error)) << error;

    VFX::VfxEmitterUpdateOp burst;
    burst.type = Asset::ParticleModuleType::SpawnBurst;
    program.emitterUpdateOps.push_back(burst);
    EXPECT_TRUE(IsVfxGpuEmitterProgramCompatible(program, &error)) << error;

    VFX::VfxEmitterUpdateOp distance;
    distance.type = Asset::ParticleModuleType::SpawnPerDistance;
    program.emitterUpdateOps.push_back(distance);
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program, &error));
    EXPECT_NE(error.find("Per Distance"), std::string::npos);
    program.emitterUpdateOps.pop_back();

    VFX::VfxParticleSpawnOp spawn;
    spawn.type = Asset::ParticleModuleType::InitialLifetime;
    spawn.floatA.constant=2.5F;
    program.particleSpawnOps.push_back(spawn);
    EXPECT_TRUE(IsVfxGpuEmitterProgramCompatible(program,&error)) << error;
    program.particleSpawnOps.back().floatA.kind=Asset::ParticleValueKind::RandomRange;
    program.particleSpawnOps.back().floatA.min=0.5F;
    program.particleSpawnOps.back().floatA.max=2.5F;
    EXPECT_TRUE(IsVfxGpuEmitterProgramCompatible(program,&error))<<error;
    program.particleSpawnOps.back().floatA.min=-1.F;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program, &error));
    EXPECT_NE(error.find("particle-spawn"), std::string::npos);
}

TEST(ParticleRenderBridgeTest, LiteralFluidFlowUsesGpuAndUnsupportedControlsRetainCpu) {
    auto sys=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    sys.emitters[0].target=Asset::ParticleSimTarget::Auto;
    sys.emitters[0].particleUpdate.push_back(Asset::MakeDefaultParticleModule(99U,Asset::ParticleModuleType::FluidFlow));
    VFX::ParticleProgram program;std::vector<VFX::ParticleCompileMessage> messages;
    ASSERT_TRUE(VFX::CompileParticleEmitter(sys,0U,program,messages));
    std::string reason;ASSERT_TRUE(IsVfxGpuEmitterProgramCompatible(program,&reason))<<reason;
    VfxGpuSimulationParams params;
    ASSERT_TRUE(BuildVfxGpuSimulationParams(program,.02F,params,&reason,123U,0U));
    EXPECT_NE(params.updateFlags&kVfxGpuFluidFlow,0U);
    EXPECT_FLOAT_EQ(params.fluidWindCoupling[3],4.F);
    EXPECT_FLOAT_EQ(params.fluidControls[0],1.5F);
    program.maxParticles=4097U;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program,&reason));
    program.maxParticles=1000U;
    program.particleUpdateOps.back().floatA.kind=Asset::ParticleValueKind::RandomRange;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program,&reason));
    EXPECT_FALSE(reason.empty());
}

TEST(ParticleRenderBridgeTest, GpuConstantSpawnParametersRetainUserValuesAndBoundAlphaSorting) {
    VFX::ParticleProgram program;
    program.maxParticles=128U;
    program.renderers.push_back(VFX::VfxRendererDesc{});
    VFX::VfxParticleSpawnOp velocity; velocity.type=Asset::ParticleModuleType::InitialVelocity;
    velocity.vecA.constant={1.0F,4.0F,-2.0F};
    VFX::VfxParticleSpawnOp lifetime; lifetime.type=Asset::ParticleModuleType::InitialLifetime;
    lifetime.floatA.constant=2.0F;
    VFX::VfxParticleSpawnOp color; color.type=Asset::ParticleModuleType::InitialColor;
    color.colorA.constant={0.2F,0.5F,1.5F}; color.colorA.alpha=0.8F;
    VFX::VfxParticleSpawnOp size; size.type=Asset::ParticleModuleType::InitialSize;
    size.floatA.constant=0.5F; size.vecA.constant={2.0F,0.4F,1.0F};
    program.particleSpawnOps={velocity,lifetime,color,size};
    VfxGpuSimulationParams params;
    std::string error;
    ASSERT_TRUE(BuildVfxGpuSimulationParams(program,0.02F,params,&error,31U,10U))<<error;
    EXPECT_FLOAT_EQ(params.spawnVelocityX,1.0F);
    EXPECT_FLOAT_EQ(params.spawnVelocityY,4.0F);
    EXPECT_FLOAT_EQ(params.spawnVelocityZ,-2.0F);
    EXPECT_FLOAT_EQ(params.spawnLifetimeSeconds,2.0F);
    EXPECT_FLOAT_EQ(params.spawnColorB,1.5F);
    EXPECT_FLOAT_EQ(params.spawnColorA,0.8F);
    EXPECT_FLOAT_EQ(params.spawnSizeX,1.0F);
    EXPECT_FLOAT_EQ(params.spawnSizeY,0.2F);
    program.renderers.front().blend=1;
    EXPECT_TRUE(IsVfxGpuEmitterProgramCompatible(program,&error)) << error;
    program.maxParticles=4096U;
    EXPECT_TRUE(IsVfxGpuEmitterProgramCompatible(program,&error)) << error;
    program.maxParticles=4097U;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program,&error));
    EXPECT_NE(error.find("Alpha"),std::string::npos);
}

TEST(ParticleRenderBridgeTest, GpuBirthProgramPreservesOrderAndRejectsUnsupportedInputs) {
    using Module=Asset::ParticleModuleType;
    using Kind=Asset::ParticleValueKind;
    VFX::ParticleProgram p;p.maxParticles=128U;p.renderers.push_back(VFX::VfxRendererDesc{});
    VFX::VfxParticleSpawnOp velocity;velocity.type=Module::InitialVelocity;
    velocity.vecA.kind=Kind::RandomRange;velocity.vecA.min={-1.F,0.F,-2.F};velocity.vecA.max={1.F,2.F,3.F};
    VFX::VfxParticleSpawnOp shape;shape.type=Module::ShapeTorus;
    shape.floatA.constant=2.F;shape.floatB.constant=0.4F;shape.normalSpeed.constant=1.5F;shape.surface=1;
    VFX::VfxParticleSpawnOp size;size.type=Module::InitialSize;
    size.floatA.kind=Kind::RandomRange;size.floatA.min=0.1F;size.floatA.max=0.7F;size.vecA.constant={1.F,2.F,1.F};
    p.particleSpawnOps={velocity,shape,size};
    VfxGpuSimulationParams params;VfxGpuLifetimeTables table;
    ASSERT_TRUE(BuildVfxGpuSimulationParams(p,0.02F,params,nullptr,42U,5U));
    ASSERT_TRUE(BuildVfxGpuLifetimeTables(p,table));
    EXPECT_EQ(params.spawnOpCount,3U);EXPECT_EQ(params.randomSeed,42U);
    EXPECT_EQ(table.spawnOps[0].meta[0],static_cast<std::uint32_t>(VfxGpuSpawnOpcode::Velocity));
    EXPECT_EQ(table.spawnOps[0].meta[1],2U);EXPECT_FLOAT_EQ(table.spawnOps[0].low[2],-2.F);
    EXPECT_EQ(table.spawnOps[1].meta[0],static_cast<std::uint32_t>(VfxGpuSpawnOpcode::Torus));
    EXPECT_EQ(table.spawnOps[1].meta[2],1U);EXPECT_FLOAT_EQ(table.spawnOps[1].low[3],1.5F);
    EXPECT_EQ(table.spawnOps[2].meta[1],1U);EXPECT_FLOAT_EQ(table.spawnOps[2].high[3],0.7F);
    p.particleSpawnOps[1].floatB.kind=Kind::UserParameter;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(p));
    p.particleSpawnOps[1].floatB.kind=Kind::Constant;
    p.particleSpawnOps[0].vecA.max.x=-2.F;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(p));
    p.particleSpawnOps[0]=velocity;
    p.particleSpawnOps.resize(kVfxGpuSpawnMaxOps+1,shape);
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(p));
}

TEST(ParticleRenderBridgeTest, GpuLifetimeUsesCompiledSamplesAndRejectsVaryingCollision) {
    VFX::ParticleProgram p;
    p.maxParticles=64U;
    p.renderers.push_back(VFX::VfxRendererDesc{});
    p.renderers.front().texturePath="builtin://vfx/fire";
    VFX::VfxCurveTable scale;
    VFX::VfxGradientTable tint;
    for(std::size_t i=0;i<VFX::kVfxLookupTableSize;++i) {
        scale.samples[i]=0.5F+static_cast<float>(i)/255.F;
        tint.samples[i]={{0.3F,0.6F,1.F},1.F-static_cast<float>(i)/255.F};
    }
    p.curveTables.push_back(scale); p.gradientTables.push_back(tint);
    VFX::VfxParticleUpdateOp color; color.type=Asset::ParticleModuleType::ColorOverLife;
    color.colorA.kind=Asset::ParticleValueKind::Gradient;
    VFX::VfxParticleUpdateOp size; size.type=Asset::ParticleModuleType::SizeOverLife;
    size.floatA.kind=Asset::ParticleValueKind::Curve;
    VFX::VfxParticleUpdateOp spin; spin.type=Asset::ParticleModuleType::RotationRate;
    spin.floatA.constant=90.F;
    VFX::VfxParticleUpdateOp curl; curl.type=Asset::ParticleModuleType::CurlNoise;
    curl.floatA.constant=2.F; curl.floatB.constant=1.1F; curl.floatC.constant=0.8F;
    VFX::VfxParticleUpdateOp wind; wind.type=Asset::ParticleModuleType::Wind;
    wind.vecA.constant={1.F,2.F,3.F}; wind.floatA.constant=0.4F;
    p.particleUpdateOps={color,size,spin,curl,wind};
    VfxGpuLifetimeTables tables;
    ASSERT_TRUE(BuildVfxGpuLifetimeTables(p,tables));
    for(std::size_t i=0;i<VFX::kVfxLookupTableSize;++i) {
        EXPECT_FLOAT_EQ(tables.dynamics[i][0],scale.samples[i]);
        EXPECT_FLOAT_EQ(tables.dynamics[i][1],Math::kPi/2.F);
        EXPECT_FLOAT_EQ(tables.color[i][3],tint.samples[i].alpha);
    }
    VfxGpuSimulationParams params;
    ASSERT_TRUE(BuildVfxGpuSimulationParams(p,0.016F,params));
    EXPECT_EQ(params.updateFlags,kVfxGpuSupportedUpdateFlags & ~(kVfxGpuObjectWake|kVfxGpuFluidFlow));
    EXPECT_EQ(params.flipbookMode,1U); EXPECT_EQ(params.flipbookFrames,16U);
    EXPECT_FLOAT_EQ(params.windY,2.F);
    p.particleUpdateOps.back().floatA.kind=Asset::ParticleValueKind::UserParameter;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(p));
    p.particleUpdateOps.back()=wind;
    VFX::VfxParticleUpdateOp collision; collision.type=Asset::ParticleModuleType::CollisionPhysics;
    p.particleUpdateOps.push_back(collision);
    EXPECT_TRUE(IsVfxGpuEmitterProgramCompatible(p));
    p.particleUpdateOps.back().floatA.kind=Asset::ParticleValueKind::UserParameter;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(p));
    p.particleUpdateOps.pop_back();
    p.curveTables.front().samples[3]=-1.F;
    EXPECT_FALSE(BuildVfxGpuLifetimeTables(p,tables));
}

TEST(ParticleRenderBridgeTest, GpuOwnerInheritanceAndWakeCompileAndValidate) {
    VFX::ParticleProgram p;p.maxParticles=64U;p.renderers.push_back(VFX::VfxRendererDesc{});
    VFX::VfxParticleSpawnOp inherit;inherit.type=Asset::ParticleModuleType::InheritOwnerVelocity;
    inherit.floatA.kind=Asset::ParticleValueKind::RandomRange;inherit.floatA.min=0.2F;inherit.floatA.max=0.7F;
    p.particleSpawnOps={inherit};
    VFX::VfxParticleUpdateOp wake;wake.type=Asset::ParticleModuleType::ObjectWake;
    wake.floatA.constant=40.F;wake.floatB.constant=30.F;wake.floatC.constant=150.F;
    p.particleUpdateOps={wake};
    VfxGpuSimulationParams params;VfxGpuLifetimeTables tables;
    ASSERT_TRUE(BuildVfxGpuSimulationParams(p,0.016F,params));
    ASSERT_TRUE(BuildVfxGpuLifetimeTables(p,tables));
    EXPECT_EQ(params.spawnOpCount,1U);EXPECT_EQ(params.updateFlags,kVfxGpuObjectWake);
    EXPECT_EQ(tables.spawnOps[0].meta[0],static_cast<std::uint32_t>(VfxGpuSpawnOpcode::InheritOwnerVelocity));
    EXPECT_EQ(tables.spawnOps[0].meta[1],1U);
    EXPECT_FLOAT_EQ(tables.spawnOps[0].low[0],0.2F);EXPECT_FLOAT_EQ(tables.spawnOps[0].high[0],0.7F);
    EXPECT_EQ(params.wakeControls,(std::array<float,4>{20.F,20.F,100.F,0.F}));
    p.particleUpdateOps.push_back(wake);EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(p));
    p.particleUpdateOps.pop_back();p.particleUpdateOps[0].floatA.kind=Asset::ParticleValueKind::RandomRange;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(p));
    p.particleUpdateOps[0]=wake;p.particleSpawnOps[0].floatA.kind=Asset::ParticleValueKind::UserParameter;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(p));
}

TEST(ParticleRenderBridgeTest, GpuCollisionUsesAuthoredControlsAndRejectsMultiplePasses) {
    VFX::ParticleProgram p;p.maxParticles=256U;p.renderers.push_back(VFX::VfxRendererDesc{});
    p.attributeMask|=VFX::ToMask(VFX::VfxAttributeBit::PrevPosition)|VFX::ToMask(VFX::VfxAttributeBit::Size);
    VFX::VfxParticleUpdateOp plane;plane.type=Asset::ParticleModuleType::CollisionPlane;
    plane.vecA.constant={0.F,1.F,0.F};plane.vecB.constant={0.F,2.F,0.F};
    plane.floatA.constant=0.6F;plane.floatB.constant=0.2F;plane.floatC.constant=0.15F;plane.intA=1;
    p.particleUpdateOps={plane};
    VfxGpuSimulationParams params;
    ASSERT_TRUE(BuildVfxGpuSimulationParams(p,0.02F,params));
    EXPECT_EQ(params.collisionMode,1U);EXPECT_EQ(params.collisionKill,1U);EXPECT_EQ(params.collisionHasSize,1U);
    EXPECT_FLOAT_EQ(params.collisionPlanePoint[1],1.F);EXPECT_FLOAT_EQ(params.collisionPlaneNormal[1],1.F);
    EXPECT_FLOAT_EQ(params.collisionCoefficients[0],0.6F);EXPECT_FLOAT_EQ(params.collisionCoefficients[2],0.15F);
    auto physics=plane;physics.type=Asset::ParticleModuleType::CollisionPhysics;physics.floatD.constant=0.4F;
    p.particleUpdateOps.push_back(physics);EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(p));
    p.particleUpdateOps={physics};ASSERT_TRUE(BuildVfxGpuSimulationParams(p,0.02F,params));
    EXPECT_EQ(params.collisionMode,2U);EXPECT_FLOAT_EQ(params.collisionCoefficients[3],0.4F);
    p.particleUpdateOps.front().floatD.kind=Asset::ParticleValueKind::RandomRange;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(p));
}

TEST(ParticleRenderBridgeTest, GpuSpawnSchedulePreservesSpawnRateFractionalCarryAcrossFrames) {
    VFX::ParticleProgram program;
    program.maxParticles = 64U;
    program.renderers.push_back(VFX::VfxRendererDesc{});
    VFX::VfxEmitterUpdateOp rate;
    rate.type = Asset::ParticleModuleType::SpawnRate;
    rate.rate.constant = 10.0F;
    program.emitterUpdateOps.push_back(rate);

    VFX::VfxEmitterState cpuState;
    cpuState.spawnCarry = {0.0};
    VfxGpuEmitterScheduleState schedule;
    const std::vector<VFX::VfxParameterValue> parameters;
    std::uint32_t spawnCount = 99U;
    std::string error;

    ASSERT_TRUE(BuildVfxGpuSpawnSchedule(program, cpuState, 0.05F, 2.0F, true, false,
        1.0F, parameters, schedule, spawnCount, &error)) << error;
    EXPECT_EQ(spawnCount, 0U);
    ASSERT_EQ(schedule.spawnCarry.size(), 1U);
    EXPECT_NEAR(schedule.spawnCarry[0], 0.5, 1.0e-7);

    ASSERT_TRUE(BuildVfxGpuSpawnSchedule(program, cpuState, 0.05F, 2.0F, true, false,
        1.0F, parameters, schedule, spawnCount, &error)) << error;
    EXPECT_EQ(spawnCount, 1U);
    EXPECT_NEAR(schedule.spawnCarry[0], 0.0, 1.0e-7);
    EXPECT_FLOAT_EQ(schedule.emitterAgeSeconds, 0.1F);
}

TEST(ParticleRenderBridgeTest, GpuSpawnScheduleCountsBurstOnlyWhenItsTimeIsCrossed) {
    VFX::ParticleProgram program;
    program.maxParticles = 64U;
    program.renderers.push_back(VFX::VfxRendererDesc{});
    VFX::VfxEmitterUpdateOp burst;
    burst.type = Asset::ParticleModuleType::SpawnBurst;
    burst.time.constant = 0.1F;
    burst.count = 3;
    burst.cycles = 1;
    program.emitterUpdateOps.push_back(burst);

    VFX::VfxEmitterState cpuState;
    cpuState.spawnCarry = {0.0};
    VfxGpuEmitterScheduleState schedule;
    const std::vector<VFX::VfxParameterValue> parameters;
    std::uint32_t spawnCount = 99U;
    std::string error;

    ASSERT_TRUE(BuildVfxGpuSpawnSchedule(program, cpuState, 0.1F, 1.0F, true, false,
        1.0F, parameters, schedule, spawnCount, &error)) << error;
    EXPECT_EQ(spawnCount, 0U);

    ASSERT_TRUE(BuildVfxGpuSpawnSchedule(program, cpuState, 0.1F, 1.0F, true, false,
        1.0F, parameters, schedule, spawnCount, &error)) << error;
    EXPECT_EQ(spawnCount, 3U);
}

TEST(ParticleRenderBridgeTest, GpuSpawnScheduleSplitsLoopBoundaryAndClampsToEmitterCapacity) {
    VFX::ParticleProgram program;
    program.maxParticles = 4U;
    program.renderers.push_back(VFX::VfxRendererDesc{});
    VFX::VfxEmitterUpdateOp rate;
    rate.type = Asset::ParticleModuleType::SpawnRate;
    rate.rate.constant = 1000.0F;
    program.emitterUpdateOps.push_back(rate);

    VFX::VfxEmitterState cpuState;
    cpuState.emitterAge = 0.95F;
    cpuState.spawnCarry = {0.0};
    VfxGpuEmitterScheduleState schedule;
    const std::vector<VFX::VfxParameterValue> parameters;
    std::uint32_t spawnCount = 0U;
    std::string error;

    ASSERT_TRUE(BuildVfxGpuSpawnSchedule(program, cpuState, 0.1F, 1.0F, true, false,
        1.0F, parameters, schedule, spawnCount, &error)) << error;
    EXPECT_EQ(spawnCount, 4U);
    EXPECT_FLOAT_EQ(schedule.emitterAgeSeconds, 0.05F);
    // A float timestep is multiplied by a high rate and accumulated in double.
    EXPECT_NEAR(schedule.spawnCarry[0], 0.0, 2.0e-6);
}

TEST(ParticleRenderBridgeTest, GpuSpawnScheduleStoppedEmitterAdvancesClockWithoutEmitting) {
    VFX::ParticleProgram program;
    program.maxParticles = 16U;
    program.renderers.push_back(VFX::VfxRendererDesc{});
    VFX::VfxEmitterUpdateOp rate;
    rate.type = Asset::ParticleModuleType::SpawnRate;
    rate.rate.constant = 100.0F;
    program.emitterUpdateOps.push_back(rate);

    VFX::VfxEmitterState cpuState;
    cpuState.emitterAge = 0.5F;
    cpuState.spawnCarry = {0.75};
    VfxGpuEmitterScheduleState schedule;
    const std::vector<VFX::VfxParameterValue> parameters;
    std::uint32_t spawnCount = 99U;
    std::string error;

    ASSERT_TRUE(BuildVfxGpuSpawnSchedule(program, cpuState, 0.1F, 2.0F, true, true,
        1.0F, parameters, schedule, spawnCount, &error)) << error;
    EXPECT_EQ(spawnCount, 0U);
    EXPECT_FLOAT_EQ(schedule.emitterAgeSeconds, 0.6F);
    EXPECT_DOUBLE_EQ(schedule.spawnCarry[0], 0.75);
}


TEST(ParticleRenderBridgeTest, GpuProgramCompatibility_RejectsUnsupportedSpaceModulesAndRenderers) {
    VFX::ParticleProgram program;
    program.renderers.push_back(VFX::VfxRendererDesc{});
    std::string error;

    program.space = Asset::ParticleSimSpace::Local;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program, &error));
    program.space = Asset::ParticleSimSpace::World;

    VFX::VfxParticleUpdateOp unsupported;
    unsupported.type = Asset::ParticleModuleType::CollisionDepth;
    program.particleUpdateOps.push_back(unsupported);
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program, &error));
    program.particleUpdateOps.clear();

    program.renderers.front().type = Asset::ParticleModuleType::RibbonRenderer;
    program.maxParticles=128;
    EXPECT_TRUE(IsVfxGpuEmitterProgramCompatible(program,&error))<<error;
    program.renderers.front().perParticle=1;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program,&error));
    program.renderers.front().perParticle=0;program.maxParticles=4097U;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program,&error));
    program.renderers.front().type=Asset::ParticleModuleType::MeshRenderer;
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program,&error));
}

TEST(ParticleRenderBridgeTest, GpuProgramCompatibility_RejectsNonLiteralGravityAndInvalidDrag) {
    VFX::ParticleProgram program;
    program.renderers.push_back(VFX::VfxRendererDesc{});
    std::string error;

    VFX::VfxParticleUpdateOp gravity;
    gravity.type = Asset::ParticleModuleType::Gravity;
    gravity.vecA.kind = Asset::ParticleValueKind::RandomRange;
    program.particleUpdateOps.push_back(gravity);
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program, &error));
    program.particleUpdateOps.clear();

    VFX::VfxParticleUpdateOp drag;
    drag.type = Asset::ParticleModuleType::Drag;
    drag.floatA.constant = -1.0F;
    program.particleUpdateOps.push_back(drag);
    EXPECT_FALSE(IsVfxGpuEmitterProgramCompatible(program, &error));
}

TEST(ParticleRenderBridgeTest, BuildGpuSimulationParamsSumsLiteralGravityAndDrag) {
    VFX::ParticleProgram program;
    program.maxParticles = 512U;
    program.seed = 0x1234U;
    program.renderers.push_back(VFX::VfxRendererDesc{});

    VFX::VfxParticleUpdateOp gravityA;
    gravityA.type = Asset::ParticleModuleType::Gravity;
    gravityA.vecA.constant = Math::Vector3{0.0F, -9.8F, 1.0F};
    program.particleUpdateOps.push_back(gravityA);

    VFX::VfxParticleUpdateOp gravityB;
    gravityB.type = Asset::ParticleModuleType::Gravity;
    gravityB.vecA.constant = Math::Vector3{2.0F, 1.8F, -0.25F};
    program.particleUpdateOps.push_back(gravityB);

    VFX::VfxParticleUpdateOp dragA;
    dragA.type = Asset::ParticleModuleType::Drag;
    dragA.floatA.constant = 0.15F;
    program.particleUpdateOps.push_back(dragA);

    VFX::VfxParticleUpdateOp dragB;
    dragB.type = Asset::ParticleModuleType::Drag;
    dragB.floatA.constant = 0.35F;
    program.particleUpdateOps.push_back(dragB);

    VfxGpuSimulationParams params;
    params.spawnCount = 7U;
    std::string error;
    ASSERT_TRUE(BuildVfxGpuSimulationParams(program, 1.0F / 60.0F, params, &error)) << error;
    EXPECT_FLOAT_EQ(params.deltaSeconds, 1.0F / 60.0F);
    EXPECT_FLOAT_EQ(params.accelerationX, 2.0F);
    EXPECT_FLOAT_EQ(params.accelerationY, -8.0F);
    EXPECT_FLOAT_EQ(params.accelerationZ, 0.75F);
    EXPECT_FLOAT_EQ(params.dragCoefficient, 0.5F);
    EXPECT_EQ(params.maxParticles, 512U);
    EXPECT_EQ(params.randomSeed, 0x1234U);
    EXPECT_EQ(params.spawnCount, 0U);
    ASSERT_TRUE(BuildVfxGpuSimulationParams(
        program, 1.0F / 60.0F, params, &error, 1U, 7U)) << error;
    EXPECT_EQ(params.spawnCount, 7U);
    EXPECT_TRUE(error.empty());
}

TEST(ParticleRenderBridgeTest, BuildGpuSimulationParamsRejectsInvalidInputWithoutOverwritingOutput) {
    VFX::ParticleProgram program;
    program.renderers.push_back(VFX::VfxRendererDesc{});
    VfxGpuSimulationParams params;
    params.deltaSeconds = 0.25F;
    params.accelerationY = 17.0F;
    params.maxParticles = 99U;
    std::string error;

    EXPECT_FALSE(BuildVfxGpuSimulationParams(
        program, std::numeric_limits<float>::quiet_NaN(), params, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FLOAT_EQ(params.deltaSeconds, 0.25F);
    EXPECT_FLOAT_EQ(params.accelerationY, 17.0F);
    EXPECT_EQ(params.maxParticles, 99U);

    program.maxParticles = 0U;
    EXPECT_FALSE(BuildVfxGpuSimulationParams(program, 1.0F / 60.0F, params, &error));
    EXPECT_FLOAT_EQ(params.deltaSeconds, 0.25F);
}

TEST(ParticleRenderBridgeTest, BuildGpuSimulationParamsUsesCpuEffectiveSeed) {
    VFX::ParticleProgram program;
    program.maxParticles = 64U;
    program.seed = 0U;
    program.renderers.push_back(VFX::VfxRendererDesc{});
    VfxGpuSimulationParams params;
    std::string error;

    ASSERT_TRUE(BuildVfxGpuSimulationParams(program, 1.0F / 60.0F, params, &error, 77U)) << error;
    EXPECT_EQ(params.randomSeed, 77U);

    program.seed = 123U;
    ASSERT_TRUE(BuildVfxGpuSimulationParams(program, 1.0F / 60.0F, params, &error, 77U)) << error;
    EXPECT_EQ(params.randomSeed, 123U);
}

TEST(ParticleRenderBridgeTest, GpuSpawnShaderReservesBirthHeadroomBeforeAllocatingIds) {
    const std::size_t capacityCheck =
        Shader::VfxGpu::kSimulate.find("if (index >= sourceCount + spawnCount) return;");
    const std::size_t idAllocation =
        Shader::VfxGpu::kSimulate.find("atomicMax(destinationCounters.nextParticleId, particleId + 1u)");
    ASSERT_NE(capacityCheck, std::string_view::npos);
    ASSERT_NE(idAllocation, std::string_view::npos);
    EXPECT_LT(capacityCheck, idAllocation);
}

TEST(ParticleRenderBridgeTest, GpuSpawnShaderUsesCpuParticleSeedHash) {
    EXPECT_NE(Shader::VfxGpu::kSimulate.find("uint HashVfxSeed(uint emitterSeed, uint particleId)"),
              std::string_view::npos);
    EXPECT_NE(Shader::VfxGpu::kSimulate.find(
                  "HashVfxSeed(params.countsAndSeed.z, particleId)"),
              std::string_view::npos);
    EXPECT_EQ(Shader::VfxGpu::kSimulate.find("HashSeed(particleId ^"), std::string_view::npos);
}

TEST(ParticleRenderBridgeTest, RequestedGpuFallsBackOnUnsupportedBackendWithoutLosingSimulation) {
    VFX::VfxWorld world;
    world.SetQualityLevel(2U);
    auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    asset.emitters[0].target=Asset::ParticleSimTarget::Gpu;
    asset.emitters[0].particleSpawn.clear();
    asset.emitters[0].render[0].ints["Blend"]=0;
    const auto handle=world.SpawnFromAsset("explicit-gpu-fallback",asset);
    ASSERT_TRUE(handle.IsValid());
    NullRenderDevice device;
    VfxGpuEmitterResourceStore resources(device);
    for (int i=0;i<30;++i) resources.TickWorld(world,1.0F/30.0F);
    const auto* instance=world.TryGetInstance(handle);
    ASSERT_NE(instance,nullptr);
    EXPECT_TRUE(instance->GetSimulationOwnership().TryGet(0U)->CanSimulateCpu());
    EXPECT_GT(instance->GetLiveCount(),0U);
    EXPECT_EQ(resources.GetEntryCount(),0U);
    EXPECT_TRUE(instance->GetEmitterBackendStatus(0U).starts_with("CPU fallback:"));
}

TEST(ParticleRenderBridgeTest, ResourceStoreKeepsUnsupportedProgramsOnCpuWithoutAllocatingGpuOwnership) {
    VFX::VfxWorld world;
    const Asset::ParticleSystemAsset sparks =
        VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Sparks);
    const VFX::VfxHandle handle = world.SpawnFromAsset("unsupported-gpu-program", sparks);
    ASSERT_TRUE(handle.IsValid());

    NullRenderDevice device;
    ComputeSystem computeSystem(device);
    VfxGpuEmitterResourceStore resources(device, computeSystem);
    std::string error;
    EXPECT_FALSE(resources.MigrateEmitter(world, handle, 0U, 91U, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(resources.GetEntryCount(), 0U);
    const VFX::VfxInstance* const instance = world.TryGetInstance(handle);
    ASSERT_NE(instance, nullptr);
    const VFX::VfxEmitterOwnership* const ownership =
        instance->GetSimulationOwnership().TryGet(0U);
    ASSERT_NE(ownership, nullptr);
    EXPECT_TRUE(ownership->CanSimulateCpu());
}

} // namespace AE::Render::Tests

