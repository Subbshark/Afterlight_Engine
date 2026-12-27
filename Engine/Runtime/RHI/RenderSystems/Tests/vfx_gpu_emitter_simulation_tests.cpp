// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "vfx_gpu_emitter_simulation.h"
#include "vfx_gpu_sprite_sort.h"
#include "vfx_gpu_sprite_lighting.h"
#include "vfx_gpu_ribbon.h"
#include "vfx_sprite_renderer.h"
#include "asset_bundle.h"
#include "file_system.h"
#include "shader_manager.h"
#include "thread_pool.h"
#include "Support/test_scratch.h"
#include "particle_render_bridge.h"
#include "scalar.h"
#include "vfx_templates.h"
#include "vfx_values.h"
#include "vfx_world.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <type_traits>
#include <vector>

#include <gtest/gtest.h>
#include <set>

#include "event_system.h"
#include "compute_system.h"
#include "null_render_device.h"
#include "window_manager.h"

#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES 1
#endif
#include <GL/gl.h>

#include "gl_render_device.h"

namespace AE::Render::Tests {
namespace {

[[nodiscard]] VfxGpuParticleState MakeGpuParticle(const std::uint32_t id,
                                                   const float lifetime = 5.0F) {
    VfxGpuParticleState particle;
    particle.positionX = 0.125F + static_cast<float>(id) * 0.3F;
    particle.positionY = -2.75F + static_cast<float>(id) * 0.17F;
    particle.positionZ = 13.375F - static_cast<float>(id) * 0.9F;
    particle.ageSeconds = 0.015F;
    particle.velocityX = 1.125F - static_cast<float>(id) * 0.23F;
    particle.velocityY = 0.775F + static_cast<float>(id) * 0.31F;
    particle.velocityZ = -4.25F + static_cast<float>(id) * 0.13F;
    particle.lifetimeSeconds = lifetime;
    particle.colorR = 0.25F;
    particle.colorG = 0.5F;
    particle.colorB = 0.75F;
    particle.colorA = 1.0F;
    particle.sizeX = 0.8F;
    particle.sizeY = 1.2F;
    particle.rotationRadians = 0.3F;
    particle.spinRadiansPerSecond = 0.7F;
    particle.id = id;
    particle.seed = id * 17U + 3U;
    particle.flags = kVfxGpuParticleAlive;
    return particle;
}

[[nodiscard]] std::vector<VfxGpuParticleState> MakeGpuParticles(
    const std::size_t count, const float lifetime = 5.0F) {
    std::vector<VfxGpuParticleState> particles;
    particles.reserve(count);
    for (std::size_t index = 0U; index < count; ++index) {
        particles.push_back(MakeGpuParticle(static_cast<std::uint32_t>(index + 1U), lifetime));
    }
    return particles;
}

[[nodiscard]] std::vector<VfxGpuParticleState> SimulateCpuReference(
    const std::vector<VfxGpuParticleState>& source,
    const VfxGpuSimulationParams& params) {
    std::vector<VfxGpuParticleState> result;
    result.reserve(std::min<std::size_t>(params.maxParticles, source.size() + params.spawnCount));
    const float dt = params.deltaSeconds;
    std::uint32_t nextParticleId = 0U;

    for (VfxGpuParticleState particle : source) {
        nextParticleId = std::max(nextParticleId, particle.id + 1U);
        if ((particle.flags & kVfxGpuParticleAlive) == 0U) {
            continue;
        }
        particle.velocityX +=
            (params.accelerationX - particle.velocityX * params.dragCoefficient) * dt;
        particle.velocityY +=
            (params.accelerationY - particle.velocityY * params.dragCoefficient) * dt;
        particle.velocityZ +=
            (params.accelerationZ - particle.velocityZ * params.dragCoefficient) * dt;
        particle.positionX += particle.velocityX * dt;
        particle.positionY += particle.velocityY * dt;
        particle.positionZ += particle.velocityZ * dt;
        particle.ageSeconds += dt;
        particle.lifetimeSeconds -= dt;
        particle.rotationRadians += particle.spinRadiansPerSecond * dt;
        if (particle.lifetimeSeconds > 0.0F) {
            result.push_back(particle);
        }
    }

    const std::size_t spawnCap=params.spawnCapacity==0U ? params.maxParticles : params.spawnCapacity;
    const std::size_t births=std::min<std::size_t>(
        params.spawnCount,spawnCap>source.size()?spawnCap-source.size():0U);
    for (std::size_t index = 0U; index < births; ++index) {
        VfxGpuParticleState particle;
        particle.positionX = params.spawnPositionX;
        particle.positionY = params.spawnPositionY;
        particle.positionZ = params.spawnPositionZ;
        particle.velocityX = params.spawnVelocityX;
        particle.velocityY = params.spawnVelocityY;
        particle.velocityZ = params.spawnVelocityZ;
        particle.lifetimeSeconds = params.spawnLifetimeSeconds;
        particle.colorR = params.spawnColorR;
        particle.colorG = params.spawnColorG;
        particle.colorB = params.spawnColorB;
        particle.colorA = params.spawnColorA;
        particle.sizeX = params.spawnSizeX;
        particle.sizeY = params.spawnSizeY;
        particle.rotationRadians = params.spawnRotationRadians;
        particle.spinRadiansPerSecond = params.spawnSpinRadiansPerSecond;
        particle.id = nextParticleId++;
        particle.seed = VFX::HashVfxSeed(params.randomSeed, particle.id);
        particle.flags = kVfxGpuParticleAlive;
        particle.velocityX += (params.accelerationX - particle.velocityX * params.dragCoefficient) * dt;
        particle.velocityY += (params.accelerationY - particle.velocityY * params.dragCoefficient) * dt;
        particle.velocityZ += (params.accelerationZ - particle.velocityZ * params.dragCoefficient) * dt;
        particle.positionX += particle.velocityX * dt;
        particle.positionY += particle.velocityY * dt;
        particle.positionZ += particle.velocityZ * dt;
        particle.ageSeconds += dt;
        particle.lifetimeSeconds -= dt;
        particle.rotationRadians += particle.spinRadiansPerSecond * dt;
        if (particle.lifetimeSeconds>0.0F) result.push_back(particle);
    }

    std::sort(result.begin(), result.end(),
              [](const VfxGpuParticleState& lhs, const VfxGpuParticleState& rhs) {
                  return lhs.id < rhs.id;
              });
    if (result.size() > params.maxParticles) {
        result.resize(params.maxParticles);
    }
    return result;
}

void ExpectGpuParticlesMatchCpuReference(
    const std::vector<VfxGpuParticleState>& actual,
    const std::vector<VfxGpuParticleState>& expected,
    const float velocityTolerance=2.0e-5F) {
    ASSERT_EQ(actual.size(), expected.size());
    for (std::size_t index = 0U; index < expected.size(); ++index) {
        const VfxGpuParticleState& a = actual[index];
        const VfxGpuParticleState& e = expected[index];
        SCOPED_TRACE("particle id " + std::to_string(e.id));
        EXPECT_EQ(a.id, e.id);
        EXPECT_EQ(a.seed, e.seed);
        EXPECT_EQ(a.flags, e.flags);
        EXPECT_NEAR(a.positionX, e.positionX, 2.0e-5F);
        EXPECT_NEAR(a.positionY, e.positionY, 2.0e-5F);
        EXPECT_NEAR(a.positionZ, e.positionZ, 2.0e-5F);
        EXPECT_NEAR(a.velocityX, e.velocityX, velocityTolerance);
        EXPECT_NEAR(a.velocityY, e.velocityY, velocityTolerance);
        EXPECT_NEAR(a.velocityZ, e.velocityZ, velocityTolerance);
        EXPECT_NEAR(a.ageSeconds, e.ageSeconds, 2.0e-5F);
        EXPECT_NEAR(a.lifetimeSeconds, e.lifetimeSeconds, 2.0e-5F);
        EXPECT_NEAR(a.colorR, e.colorR, 2.0e-5F);
        EXPECT_NEAR(a.colorG, e.colorG, 2.0e-5F);
        EXPECT_NEAR(a.colorB, e.colorB, 2.0e-5F);
        EXPECT_NEAR(a.colorA, e.colorA, 2.0e-5F);
        EXPECT_NEAR(a.sizeX, e.sizeX, 2.0e-5F);
        EXPECT_NEAR(a.sizeY, e.sizeY, 2.0e-5F);
        EXPECT_NEAR(a.rotationRadians, e.rotationRadians, 2.0e-5F);
        EXPECT_NEAR(a.spinRadiansPerSecond, e.spinRadiansPerSecond, 2.0e-5F);
    }
}

[[nodiscard]] VfxGpuSimulationParams MakeGpuParams(const std::uint32_t spawnCount) {
    VfxGpuSimulationParams params;
    params.deltaSeconds = 1.0F / 60.0F;
    params.accelerationY = -9.81F;
    params.dragCoefficient = 0.15F;
    params.spawnLifetimeSeconds = 1.25F;
    params.spawnSizeX = 0.75F;
    params.spawnSizeY = 1.1F;
    params.spawnPositionX = 1.25F;
    params.spawnPositionY = -0.5F;
    params.spawnPositionZ = 2.0F;
    params.spawnVelocityX = 0.25F;
    params.spawnVelocityY = 2.5F;
    params.spawnVelocityZ = -0.75F;
    params.spawnColorR = 1.5F;
    params.spawnColorG = 0.4F;
    params.spawnColorB = 0.2F;
    params.spawnColorA = 0.9F;
    params.spawnCount = spawnCount;
    params.randomSeed = 0x12345678U;
    return params;
}

[[nodiscard]] Window::WindowDesc MakeVfxGpuTestWindowDesc() {
    Window::WindowDesc desc;
    desc.title = "ae_vfx_gpu_emitter_simulation_ae_tests";
    desc.width = 64;
    desc.height = 64;
    desc.glVersionMajor = 4;
    desc.glVersionMinor = 5;
    return desc;
}

class VfxGpuEmitterSimulationGlTest : public ::testing::Test {
protected:
    void SetUp() override {
        windowManager =
            std::make_unique<Window::WindowManager>(eventSystem, MakeVfxGpuTestWindowDesc());
        if (!windowManager->IsValid()) {
            GTEST_SKIP() << "No display available for OpenGL compute tests (run under xvfb-run).";
        }

        renderDevice = std::make_unique<GlRenderDevice>(*windowManager);
        if (!renderDevice->IsUsable()) {
            GTEST_SKIP() << "GlRenderDevice is unusable on this display.";
        }
        if (renderDevice->GetCapabilities().storageBuffers != RenderFeatureSupport::Native) {
            GTEST_SKIP() << "This OpenGL context does not expose native compute/storage buffers.";
        }

        computeSystem = std::make_unique<ComputeSystem>(*renderDevice);
        simulation =
            std::make_unique<VfxGpuEmitterSimulation>(*renderDevice, *computeSystem);
        std::string infoLog;
        ASSERT_TRUE(simulation->Initialize(16U, &infoLog)) << infoLog;
    }

    void RunStep(const VfxGpuSimulationParams& params) {
        std::unique_ptr<ICommandBuffer> commands = renderDevice->CreateCommandBuffer();
        ASSERT_NE(commands, nullptr);
        ASSERT_TRUE(simulation->Step(*commands, params));
        renderDevice->Submit(std::move(commands));
    }

    [[nodiscard]] VfxGpuParticleCounters ReadCounters() {
        return ReadCounters(*simulation);
    }

    [[nodiscard]] VfxGpuParticleCounters ReadCounters(const VfxGpuEmitterSimulation& emitter) {
        VfxGpuParticleCounters counters{};
        EXPECT_TRUE(renderDevice->ReadbackBuffer(
            emitter.GetCounterBuffer(),
            std::span<std::byte>{reinterpret_cast<std::byte*>(&counters), sizeof(counters)}));
        return counters;
    }

    [[nodiscard]] DrawIndexedIndirectCommand ReadDrawCommand() {
        DrawIndexedIndirectCommand command{};
        EXPECT_TRUE(renderDevice->ReadbackBuffer(
            simulation->GetIndirectDrawCommandBuffer(),
            std::span<std::byte>{reinterpret_cast<std::byte*>(&command), sizeof(command)}));
        return command;
    }

    [[nodiscard]] std::vector<VfxGpuParticleState> ReadRawParticles(const std::size_t count) {
        std::vector<VfxGpuParticleState> particles(count);
        if (count != 0U) {
            EXPECT_TRUE(renderDevice->ReadbackBuffer(
                simulation->GetParticleBuffer(),
                std::span<std::byte>{reinterpret_cast<std::byte*>(particles.data()),
                                     particles.size() * sizeof(VfxGpuParticleState)}));
        }
        return particles;
    }

    [[nodiscard]] std::vector<VfxGpuParticleState> ReadParticles(const std::size_t count) {
        auto particles = ReadRawParticles(count);
        std::sort(particles.begin(), particles.end(),
                  [](const VfxGpuParticleState& lhs, const VfxGpuParticleState& rhs) {
                      return lhs.id < rhs.id;
                  });
        return particles;
    }

    Events::EventSystem eventSystem;
    std::unique_ptr<Window::WindowManager> windowManager;
    std::unique_ptr<GlRenderDevice> renderDevice;
    std::unique_ptr<ComputeSystem> computeSystem;
    std::unique_ptr<VfxGpuEmitterSimulation> simulation;
};

TEST(VfxGpuEmitterSimulationContractTest, NullBackendNeverClaimsNativeGpuExecution) {
    NullRenderDevice device;
    ComputeSystem computeSystem(device);
    VfxGpuEmitterSimulation simulation(device, computeSystem);
    std::string infoLog;

    EXPECT_FALSE(simulation.Initialize(32U, &infoLog));
    EXPECT_FALSE(simulation.IsReady());
    EXPECT_NE(infoLog.find("CPU fallback"), std::string::npos);
}


TEST(VfxGpuEmitterSimulationContractTest, CanBindExternallyOwnedGpuBuffersWithoutDuplicatingThem) {
    NullRenderDevice device;
    ComputeSystem computeSystem(device);
    VfxGpuEmitterBuffers retained(device);
    const auto particles = MakeGpuParticles(2U);
    ASSERT_TRUE(retained.UploadInitialState(particles));
    const std::size_t resourceCount = device.GetLiveResourceCount();

    VfxGpuEmitterSimulation simulation(device, computeSystem, retained);
    EXPECT_EQ(&simulation.GetBuffers(), &retained);
    EXPECT_TRUE(simulation.GetBuffers().HasSeedState());
    EXPECT_EQ(simulation.GetParticleBuffer(), retained.GetCurrentParticleBuffer());
    EXPECT_EQ(device.GetLiveResourceCount(), resourceCount)
        << "binding externally owned buffers must not allocate a second particle buffer set";
    EXPECT_FALSE(simulation.Initialize(16U))
        << "Null RHI must not claim compute execution even with externally owned buffers";
    EXPECT_EQ(&simulation.GetBuffers(), &retained);
    EXPECT_EQ(device.GetLiveResourceCount(), resourceCount);
}


TEST_F(VfxGpuEmitterSimulationGlTest, ResourceStoreOwnsTheBuffersUsedForComputeAndDrawHandoff) {
    VFX::VfxWorld world;
    Asset::ParticleSystemAsset gpuCompatible =
        VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    // Keep the fixture inside the supported point-spawn subset, with living CPU particles.
    gpuCompatible.emitters[0].particleSpawn.clear();
    gpuCompatible.emitters[0].render[0].ints["Blend"]=0;
    const VFX::VfxHandle handle = world.SpawnFromAsset("gpu-resource-store-dispatch", gpuCompatible);
    ASSERT_TRUE(handle.IsValid());
    world.Tick(0.25F);
    const VFX::VfxInstance* cpuInstance = world.TryGetInstance(handle);
    ASSERT_NE(cpuInstance, nullptr);
    ASSERT_GT(cpuInstance->GetEmitterState(0U).liveCount, 0U);

    VfxGpuEmitterResourceStore resources(*renderDevice, *computeSystem);
    std::string infoLog;
    ASSERT_TRUE(resources.MigrateEmitter(world, handle, 0U, 71U, &infoLog)) << infoLog;
    VfxGpuEmitterBuffers* const buffers = resources.TryGetBuffers(handle, 0U);
    VfxGpuEmitterSimulation* const emitterSimulation = resources.TryGetSimulation(handle, 0U);
    ASSERT_NE(buffers, nullptr);
    ASSERT_NE(emitterSimulation, nullptr);
    ASSERT_TRUE(emitterSimulation->IsReady());
    EXPECT_EQ(&emitterSimulation->GetBuffers(), buffers);
    EXPECT_TRUE(buffers->HasSeedState());
    EXPECT_GE(buffers->GetCapacity(), cpuInstance->GetProgram(0U).maxParticles)
        << "backing storage may round up while the simulated capacity stays on the program limit";
    EXPECT_TRUE(world.TryGetInstance(handle)->GetSimulationOwnership()
                    .TryGet(0U)->CanSimulateGpu());

    VfxGpuSimulationParams params = MakeGpuParams(0U);
    params.accelerationX = 0.0F;
    params.accelerationY = 0.0F;
    params.accelerationZ = 0.0F;
    params.dragCoefficient = 0.0F;
    params.maxParticles = cpuInstance->GetProgram(0U).maxParticles;
    std::unique_ptr<ICommandBuffer> commands = renderDevice->CreateCommandBuffer();
    ASSERT_NE(commands, nullptr);
    ASSERT_TRUE(emitterSimulation->Step(*commands, params));
    VfxDrawList drawList;
    VfxSpriteBatch appearance;
    appearance.blend = 1;
    appearance.texturePath = "textures/vfx/spark.aetex";
    ASSERT_TRUE(emitterSimulation->AppendDrawBatch(drawList, std::move(appearance)));
    ASSERT_EQ(drawList.gpuSpriteBatches.size(), 1U);
    EXPECT_EQ(drawList.gpuSpriteBatches[0].spriteInstanceBuffer,
              buffers->GetSpriteInstanceBuffer());
    EXPECT_EQ(drawList.gpuSpriteBatches[0].indirectDrawCommandBuffer,
              buffers->GetIndirectDrawCommandBuffer());
    EXPECT_EQ(drawList.gpuSpriteBatches[0].resourceLease, buffers->GetResourceLease());

    renderDevice->Submit(std::move(commands));
    EXPECT_EQ(emitterSimulation->GetDiagnostics().dispatchesRecorded, 1U);
    const VfxGpuParticleCounters counters = ReadCounters(*emitterSimulation);
    EXPECT_EQ(counters.liveCount, cpuInstance->GetEmitterState(0U).liveCount);
    EXPECT_EQ(resources.RetireInvalid(world), 0U);

    std::unique_ptr<ICommandBuffer> retainedCommands = renderDevice->CreateCommandBuffer();
    ASSERT_NE(retainedCommands, nullptr);
    ASSERT_TRUE(buffers->RetainIn(*retainedCommands));
    ASSERT_TRUE(world.Kill(handle));
    EXPECT_EQ(resources.RetireInvalid(world), 0U)
        << "the frame draw list and recorded command buffer still retain GPU resources";
    EXPECT_EQ(resources.GetEntryCount(), 1U);
    EXPECT_EQ(resources.TryGetSimulation(handle, 0U), nullptr)
        << "retired emitters must stop accepting new dispatch requests";

    drawList.Clear();
    EXPECT_EQ(resources.RetireInvalid(world), 0U)
        << "the command-buffer lease must still keep the simulation and pipelines alive";
    retainedCommands.reset();
    EXPECT_EQ(resources.RetireInvalid(world), 1U);
    EXPECT_EQ(resources.GetEntryCount(), 0U);
}

TEST_F(VfxGpuEmitterSimulationGlTest, SeedsDirectlyFromCpuEmitterSoaState) {
    VFX::VfxEmitterState cpuState;
    cpuState.liveCount = 1U;
    cpuState.posX = {2.0F};
    cpuState.posY = {3.0F};
    cpuState.posZ = {4.0F};
    cpuState.velX = {0.5F};
    cpuState.velY = {0.25F};
    cpuState.velZ = {-0.5F};
    cpuState.age = {0.1F};
    cpuState.lifetime = {2.0F};
    cpuState.colR = {0.2F};
    cpuState.colG = {0.4F};
    cpuState.colB = {0.6F};
    cpuState.colA = {0.8F};
    cpuState.sizeX = {1.25F};
    cpuState.sizeY = {0.75F};
    cpuState.rotation = {90.0F};
    cpuState.spin = {180.0F};
    cpuState.id = {41U};
    cpuState.seed = {73U};

    std::string infoLog;
    ASSERT_TRUE(simulation->SeedFromCpuState(cpuState, &infoLog)) << infoLog;
    VfxGpuSimulationParams params = MakeGpuParams(0U);
    params.maxParticles = static_cast<std::uint32_t>(simulation->GetCapacity());
    const auto expected = SimulateCpuReference(
        std::vector<VfxGpuParticleState>{VfxGpuParticleState{
            2.0F, 3.0F, 4.0F, 0.1F,
            0.5F, 0.25F, -0.5F, 1.9F,
            0.2F, 0.4F, 0.6F, 0.8F,
            1.25F, 0.75F, Math::kPi / 2.0F, Math::kPi,
            41U, 73U, kVfxGpuParticleAlive, 0U}},
        params);
    RunStep(params);
    const auto counters = ReadCounters();
    ASSERT_EQ(counters.liveCount, 1U);
    ExpectGpuParticlesMatchCpuReference(ReadParticles(counters.liveCount), expected);
}

TEST_F(VfxGpuEmitterSimulationGlTest, AuthoredAutoDrivesResidentWorldAndKeepsPausedDraws) {
    auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& emitter=asset.emitters[0];
    emitter.target=Asset::ParticleSimTarget::Auto;
    emitter.particleSpawn.clear();
    emitter.render[0].ints["Blend"]=0;
    emitter.maxParticles=32U;
    emitter.emitterUpdate[0].floats["Rate"].constant=60.0F;
    VFX::VfxOwner owner{}; owner.position={3.0F,2.0F,-4.0F};
    VFX::VfxWorld world;
    world.SetQualityLevel(2U);
    const auto handle=world.SpawnFromAsset("auto-resident",asset,owner);
    ASSERT_TRUE(handle.IsValid());
    VfxGpuEmitterResourceStore resources(*renderDevice);
    resources.TickWorld(world,1.0F/30.0F);
    const auto* instance=world.TryGetInstance(handle);
    ASSERT_NE(instance,nullptr);
    ASSERT_TRUE(instance->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu())
         <<instance->GetEmitterBackendStatus(0U);
    auto* resident=resources.TryGetSimulation(handle,0U);
    ASSERT_NE(resident,nullptr);
    const auto counters=ReadCounters(*resident);
    ASSERT_EQ(counters.liveCount,2U);
    std::vector<VfxGpuParticleState> particles(counters.liveCount);
    ASSERT_TRUE(renderDevice->ReadbackBuffer(resident->GetParticleBuffer(),
        {reinterpret_cast<std::byte*>(particles.data()),particles.size()*sizeof(VfxGpuParticleState)}));
    for (const auto& particle:particles) {
        EXPECT_NEAR(particle.positionX,3.0F,1e-5F);
        EXPECT_NEAR(particle.positionY,2.0F,1e-5F);
        EXPECT_NEAR(particle.positionZ,-4.0F,1e-5F);
        EXPECT_NEAR(particle.ageSeconds,1.0F/30.0F,1e-5F);
    }
    VfxDrawList first,second;
    resources.AppendWorldDrawBatches(world,first);
    resources.AppendWorldDrawBatches(world,second);
    ASSERT_EQ(first.gpuSpriteBatches.size(),1U);
    ASSERT_EQ(second.gpuSpriteBatches.size(),1U);
    EXPECT_EQ(resident->GetDiagnostics().dispatchesRecorded,1U);
    first.Clear(); second.Clear();
    ASSERT_TRUE(world.Kill(handle));
    resources.TickWorld(world,1.0F/30.0F);
    EXPECT_EQ(resources.GetEntryCount(),0U);
}

TEST_F(VfxGpuEmitterSimulationGlTest, CompiledWorldMatchesCpuReferenceAcrossOwnerMotionAndSubsteps) {
    using Asset::ParticleModuleType;
    auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& emitter=asset.emitters[0];
    emitter.target=Asset::ParticleSimTarget::Auto;
    emitter.maxParticles=128U;
    emitter.emitterUpdate[0].floats["Rate"].constant=70.0F;
    emitter.render[0].ints["Blend"]=0;
    auto velocity=Asset::MakeDefaultParticleModule(21U,ParticleModuleType::InitialVelocity);
    velocity.vectors["Velocity"].constant={0.4F,2.0F,-0.3F};
    auto color=Asset::MakeDefaultParticleModule(22U,ParticleModuleType::InitialColor);
    color.colors["Color"].constant={0.2F,0.5F,1.2F};
    auto size=Asset::MakeDefaultParticleModule(23U,ParticleModuleType::InitialSize);
    size.floats["Size"].constant=0.12F;
    auto rotation=Asset::MakeDefaultParticleModule(24U,ParticleModuleType::InitialRotation);
    rotation.floats["Rotation"].constant=30.0F;
    auto spin=Asset::MakeDefaultParticleModule(25U,ParticleModuleType::InitialSpin);
    spin.floats["Spin"].constant=15.0F;
    emitter.particleSpawn.push_back(velocity); emitter.particleSpawn.push_back(color);
    emitter.particleSpawn.push_back(size); emitter.particleSpawn.push_back(rotation);
    emitter.particleSpawn.push_back(spin);
    auto gravity=Asset::MakeDefaultParticleModule(26U,ParticleModuleType::Gravity);
    gravity.vectors["Acceleration"].constant={0.0F,-2.0F,0.0F};
    auto drag=Asset::MakeDefaultParticleModule(27U,ParticleModuleType::Drag);
    drag.floats["Coefficient"].constant=0.3F;
    emitter.particleUpdate={gravity,drag};
    auto cpuAsset=asset; cpuAsset.emitters[0].target=Asset::ParticleSimTarget::Cpu;
    VFX::VfxOwner owner{}; owner.position={3.0F,1.0F,-2.0F};
    VFX::VfxWorld gpuWorld,cpuWorld; gpuWorld.SetQualityLevel(2U); cpuWorld.SetQualityLevel(2U);
    const auto gpu=gpuWorld.SpawnFromAsset("compiled-gpu-parity",asset,owner,0U,123U);
    const auto cpu=cpuWorld.SpawnFromAsset("compiled-cpu-parity",cpuAsset,owner,0U,123U);
    ASSERT_TRUE(gpu.IsValid()); ASSERT_TRUE(cpu.IsValid());
    VfxGpuEmitterResourceStore resources(*renderDevice);
    for (int step=0;step<12;++step) {
        owner.position.x+=0.05F;
        ASSERT_TRUE(gpuWorld.SetOwner(gpu,owner)); ASSERT_TRUE(cpuWorld.SetOwner(cpu,owner));
        resources.TickWorld(gpuWorld,0.05F);
        cpuWorld.Tick(0.05F);
    }
    auto* resident=resources.TryGetSimulation(gpu,0U);
    ASSERT_NE(resident,nullptr)<<gpuWorld.TryGetInstance(gpu)->GetEmitterBackendStatus(0U);
    const auto* reference=cpuWorld.TryGetInstance(cpu);
    ASSERT_NE(reference,nullptr);
    std::vector<VfxGpuParticleState> expected;
    ASSERT_TRUE(ParticleRenderBridge::BuildGpuParticleSeed(reference->GetEmitterState(0U),expected));
    const auto counters=ReadCounters(*resident);
    ASSERT_EQ(counters.liveCount,expected.size());
    std::vector<VfxGpuParticleState> actual(counters.liveCount);
    ASSERT_TRUE(renderDevice->ReadbackBuffer(resident->GetParticleBuffer(),
        {reinterpret_cast<std::byte*>(actual.data()),actual.size()*sizeof(VfxGpuParticleState)}));
    const auto byId=[](const auto& a,const auto& b){return a.id<b.id;};
    std::sort(actual.begin(),actual.end(),byId); std::sort(expected.begin(),expected.end(),byId);
    ExpectGpuParticlesMatchCpuReference(actual,expected);
}

TEST_F(VfxGpuEmitterSimulationGlTest, LifetimeCurveFlipbookAndWindMatchCpuAfterAgedMigration) {
    using Asset::ParticleModuleType;
    using Asset::ParticleValueKind;
    for (const bool fpsMode : {false,true}) {
        SCOPED_TRACE(fpsMode ? "FPS flipbook" : "normalized flipbook");
        auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
        auto& emitter=asset.emitters[0];
        emitter.target=Asset::ParticleSimTarget::Auto;
        emitter.maxParticles=128U;
        emitter.emitterUpdate[0].floats["Rate"].constant=60.F;
        emitter.render[0].ints["Blend"]=0;
        auto velocity=Asset::MakeDefaultParticleModule(21U,ParticleModuleType::InitialVelocity);
        velocity.vectors["Velocity"].constant={0.4F,2.F,-0.3F};
        auto initialColor=Asset::MakeDefaultParticleModule(22U,ParticleModuleType::InitialColor);
        initialColor.colors["Color"].constant={0.2F,0.5F,1.2F};
        auto initialSize=Asset::MakeDefaultParticleModule(23U,ParticleModuleType::InitialSize);
        initialSize.floats["Size"].constant=0.12F;
        emitter.particleSpawn.push_back(velocity);
        emitter.particleSpawn.push_back(initialColor);
        emitter.particleSpawn.push_back(initialSize);
        auto color=Asset::MakeDefaultParticleModule(24U,ParticleModuleType::ColorOverLife);
        color.colors["Color"].kind=ParticleValueKind::Gradient;
        color.colors["Color"].gradient.stops={{0.F,{1.F,1.F,1.F},1.F},{1.F,{0.2F,0.3F,0.4F},0.1F}};
        auto size=Asset::MakeDefaultParticleModule(25U,ParticleModuleType::SizeOverLife);
        size.floats["Scale"].kind=ParticleValueKind::Curve;
        size.floats["Scale"].curve.keys={{0.F,0.5F},{0.5F,1.3F},{1.F,0.8F}};
        auto spin=Asset::MakeDefaultParticleModule(26U,ParticleModuleType::RotationRate);
        spin.floats["Rate"].kind=ParticleValueKind::Curve;
        spin.floats["Rate"].curve.keys={{0.F,15.F},{1.F,90.F}};
        auto flipbook=Asset::MakeDefaultParticleModule(27U,ParticleModuleType::SpriteFlipbook);
        flipbook.ints["Rows"]=4; flipbook.ints["Columns"]=4;
        flipbook.ints["Mode"]=fpsMode ? 1 : 0;
        flipbook.floats["Fps"].constant=11.3F;
        auto curl=Asset::MakeDefaultParticleModule(28U,ParticleModuleType::CurlNoise);
        curl.floats["Strength"].constant=2.F; curl.floats["Frequency"].constant=1.3F;
        curl.floats["Speed"].constant=0.6F;
        auto wind=Asset::MakeDefaultParticleModule(29U,ParticleModuleType::Wind);
        wind.vectors["Velocity"].constant={1.F,0.2F,-0.3F}; wind.floats["Turbulence"].constant=0.7F;
        emitter.particleUpdate={color,size,spin,flipbook,curl,wind};
        auto cpuAsset=asset; cpuAsset.emitters[0].target=Asset::ParticleSimTarget::Cpu;
        VFX::VfxOwner owner{}; owner.position={3.F,1.F,-2.F};
        VFX::VfxWorld gpuWorld,cpuWorld; gpuWorld.SetQualityLevel(2U); cpuWorld.SetQualityLevel(2U);
        auto gpu=gpuWorld.SpawnFromAsset("age-gpu",asset,owner,0U,123U);
        auto cpu=cpuWorld.SpawnFromAsset("age-cpu",cpuAsset,owner,0U,123U);
        ASSERT_TRUE(gpu.IsValid()); ASSERT_TRUE(cpu.IsValid());
        // Warm up on CPU so the handoff must preserve already-modulated particle baselines.
        for(int j=0;j<4;++j) { gpuWorld.Tick(0.05F); cpuWorld.Tick(0.05F); }
        ASSERT_GT(gpuWorld.TryGetInstance(gpu)->GetEmitterState(0U).liveCount,0U);
        VfxGpuEmitterResourceStore resources(*renderDevice);
        for(int j=0;j<7;++j) {
            owner.position.x+=0.05F;
            ASSERT_TRUE(gpuWorld.SetOwner(gpu,owner)); ASSERT_TRUE(cpuWorld.SetOwner(cpu,owner));
            resources.TickWorld(gpuWorld,0.047F); cpuWorld.Tick(0.047F);
        }
        auto* resident=resources.TryGetSimulation(gpu,0U);
        ASSERT_NE(resident,nullptr)<<gpuWorld.TryGetInstance(gpu)->GetEmitterBackendStatus(0U);
        EXPECT_EQ(resident->GetDiagnostics().lifetimeTableUploads,1U);
        EXPECT_EQ(resident->GetDiagnostics().seedUploads,1U);
        std::vector<VfxGpuParticleState> expected;
        ASSERT_TRUE(ParticleRenderBridge::BuildGpuParticleSeed(cpuWorld.TryGetInstance(cpu)->GetEmitterState(0U),expected));
        const auto counters=ReadCounters(*resident);
        ASSERT_EQ(counters.liveCount,expected.size());
        std::vector<VfxGpuParticleState> actual(counters.liveCount);
        ASSERT_TRUE(renderDevice->ReadbackBuffer(resident->GetParticleBuffer(),
            {reinterpret_cast<std::byte*>(actual.data()),actual.size()*sizeof(VfxGpuParticleState)}));
        const auto byId=[](const auto& a,const auto& b){return a.id<b.id;};
        std::sort(actual.begin(),actual.end(),byId); std::sort(expected.begin(),expected.end(),byId);
        ExpectGpuParticlesMatchCpuReference(actual,expected);
        for(std::size_t i=0;i<actual.size();++i) {
            EXPECT_FLOAT_EQ(actual[i].spawnColorR,expected[i].spawnColorR);
            EXPECT_FLOAT_EQ(actual[i].spawnSizeX,expected[i].spawnSizeX);
            EXPECT_FLOAT_EQ(actual[i].frame,expected[i].frame);
        }
    }
}

TEST_F(VfxGpuEmitterSimulationGlTest, OrderedRandomBirthShapesMatchCpuByIdentity) {
    using Asset::ParticleModuleType;
    using Asset::ParticleValueKind;
    const ParticleModuleType shapes[]={ParticleModuleType::ShapePoint,ParticleModuleType::ShapeSphere,
        ParticleModuleType::ShapeBox,ParticleModuleType::ShapeCone,
        ParticleModuleType::ShapeCylinder,ParticleModuleType::ShapeTorus};
    for(auto kind:shapes) for(bool surface:{false,true}) {
        SCOPED_TRACE(static_cast<int>(kind));
        SCOPED_TRACE(surface);
        auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
        auto& e=asset.emitters[0];e.target=Asset::ParticleSimTarget::Auto;
        e.maxParticles=128U;e.emitterUpdate[0].floats["Rate"].constant=120.F;
        e.render[0].ints["Blend"]=0;
        auto shape=Asset::MakeDefaultParticleModule(21U,kind);
        shape.ints["Surface"]=surface?1:0;
        if(kind==ParticleModuleType::ShapeSphere)shape.ints["Hemisphere"]=surface?1:0;
        shape.floats["NormalSpeed"].constant=0.6F;
        auto velocity=Asset::MakeDefaultParticleModule(22U,ParticleModuleType::InitialVelocity);
        auto& v=velocity.vectors["Velocity"];v.kind=ParticleValueKind::RandomRange;
        v.min={-1.F,0.2F,-0.6F};v.max={1.F,1.5F,0.8F};
        const auto randomFloat=[](auto& input,float lo,float hi) {
            input.kind=ParticleValueKind::RandomRange;input.min=lo;input.max=hi;
        };
        auto life=Asset::MakeDefaultParticleModule(23U,ParticleModuleType::InitialLifetime);
        randomFloat(life.floats["Lifetime"],0.8F,2.5F);
        auto color=Asset::MakeDefaultParticleModule(24U,ParticleModuleType::InitialColor);
        auto& tint=color.colors["Color"];tint.kind=ParticleValueKind::RandomRange;
        tint.minColor={0.3F,0.6F,0.9F};tint.maxColor={1.5F,0.2F,0.1F};tint.alpha=0.7F;
        auto size=Asset::MakeDefaultParticleModule(25U,ParticleModuleType::InitialSize);
        randomFloat(size.floats["Size"],0.1F,0.5F);
        auto& sizeVec=size.vectors["Size"];sizeVec.kind=ParticleValueKind::RandomRange;
        sizeVec.min={0.7F,0.5F,1.F};sizeVec.max={1.3F,1.5F,1.F};
        auto rotation=Asset::MakeDefaultParticleModule(26U,ParticleModuleType::InitialRotation);
        randomFloat(rotation.floats["Rotation"],-180.F,180.F);
        auto spin=Asset::MakeDefaultParticleModule(27U,ParticleModuleType::InitialSpin);
        randomFloat(spin.floats["Spin"],-60.F,90.F);
        // Deliberately assign velocity first: shape normal speed must subsequently add to it.
        e.particleSpawn={velocity,shape,life,color,size,rotation,spin};
        auto second=e;second.name="StreamTwo";asset.emitters.push_back(second);
        auto cpuAsset=asset;
        for(auto& ce:cpuAsset.emitters)ce.target=Asset::ParticleSimTarget::Cpu;
        VFX::VfxOwner owner{};owner.position={3.F,1.F,-2.F};
        ASSERT_TRUE(Math::TryMakeAxisAngle({0.F,0.F,1.F},0.8F,owner.rotation));
        VFX::VfxWorld gpuWorld,cpuWorld;gpuWorld.SetQualityLevel(2U);cpuWorld.SetQualityLevel(2U);
        auto gpu=gpuWorld.SpawnFromAsset("shape-gpu",asset,owner,0U,7123U);
        auto cpu=cpuWorld.SpawnFromAsset("shape-cpu",cpuAsset,owner,0U,7123U);
        ASSERT_TRUE(gpu.IsValid());ASSERT_TRUE(cpu.IsValid());
        gpuWorld.Tick(0.05F);cpuWorld.Tick(0.05F);
        VfxGpuEmitterResourceStore resources(*renderDevice);
        for(int j=0;j<5;++j) {
            owner.position.x+=0.03F;
            ASSERT_TRUE(gpuWorld.SetOwner(gpu,owner));ASSERT_TRUE(cpuWorld.SetOwner(cpu,owner));
            resources.TickWorld(gpuWorld,0.05F);cpuWorld.Tick(0.05F);
        }
        for(std::size_t ei=0;ei<2U;++ei) {
            auto* resident=resources.TryGetSimulation(gpu,ei);
            ASSERT_NE(resident,nullptr)<<gpuWorld.TryGetInstance(gpu)->GetEmitterBackendStatus(ei);
            EXPECT_EQ(resident->GetDiagnostics().lifetimeTableUploads,1U);
            EXPECT_EQ(resident->GetDiagnostics().seedUploads,1U);
            std::vector<VfxGpuParticleState> expected;
            ASSERT_TRUE(ParticleRenderBridge::BuildGpuParticleSeed(cpuWorld.TryGetInstance(cpu)->GetEmitterState(ei),expected));
            const auto counters=ReadCounters(*resident);
            ASSERT_EQ(counters.liveCount,expected.size());ASSERT_GT(counters.liveCount,10U);
            std::vector<VfxGpuParticleState> actual(counters.liveCount);
            ASSERT_TRUE(renderDevice->ReadbackBuffer(resident->GetParticleBuffer(),
                {reinterpret_cast<std::byte*>(actual.data()),actual.size()*sizeof(VfxGpuParticleState)}));
            const auto byId=[](const auto& a,const auto& b){return a.id<b.id;};
            std::sort(actual.begin(),actual.end(),byId);std::sort(expected.begin(),expected.end(),byId);
            ExpectGpuParticlesMatchCpuReference(actual,expected);
            EXPECT_NE(actual.front().sizeX,actual.back().sizeX);
            EXPECT_NE(actual.front().lifetimeSeconds,actual.back().lifetimeSeconds);
        }
    }
}

TEST_F(VfxGpuEmitterSimulationGlTest, SweptCollisionMatchesCpuAcrossPrimitiveShapesAndKill) {
    using Asset::ParticleModuleType;
    // One authored world-space birth crosses thin geometry within one substep.
    // At 100 m/s, float normalization and rotation in CPU/GLSL may differ by
    // a few ULPs. Bound the collision velocity error to 0.1 mm/s; keep all
    // position, state, lifetime and normal-speed reference bounds unchanged.
    constexpr float collisionVelocityTolerance=1.0e-4F;
    for(int shape=-1;shape<3;++shape) for(bool kill:{false,true}) {
        SCOPED_TRACE(shape);
        SCOPED_TRACE(kill);
        auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
        auto& e=asset.emitters[0];e.target=Asset::ParticleSimTarget::Auto;
        e.maxParticles=128U;e.emitterUpdate[0].floats["Rate"].constant=60.F;
        e.render[0].ints["Blend"]=0;
        auto velocity=Asset::MakeDefaultParticleModule(21U,ParticleModuleType::InitialVelocity);
        velocity.vectors["Velocity"].constant={0.5F,-100.F,0.1F};
        auto size=Asset::MakeDefaultParticleModule(22U,ParticleModuleType::InitialSize);
        size.floats["Size"].constant=0.2F;
        auto color=Asset::MakeDefaultParticleModule(23U,ParticleModuleType::InitialColor);
        auto spin=Asset::MakeDefaultParticleModule(24U,ParticleModuleType::InitialSpin);
        e.particleSpawn.push_back(velocity);e.particleSpawn.push_back(size);
        e.particleSpawn.push_back(color);e.particleSpawn.push_back(spin);
        auto collision=Asset::MakeDefaultParticleModule(25U,shape<0?ParticleModuleType::CollisionPlane:ParticleModuleType::CollisionPhysics);
        collision.floats["Bounce"].constant=0.25F;
        collision.floats["Friction"].constant=0.35F;
        collision.floats["LifeLoss"].constant=0.1F;
        collision.ints["KillOnHit"]=kill?1:0;
        if(shape>=0)collision.floats["RadiusScale"].constant=0.4F;
        e.particleUpdate={collision};
        auto cpuAsset=asset;cpuAsset.emitters[0].target=Asset::ParticleSimTarget::Cpu;
        VFX::VfxOwner owner{};owner.position={0.F,1.8F,0.F};
        VFX::VfxWorld gpuWorld,cpuWorld;gpuWorld.SetQualityLevel(2U);cpuWorld.SetQualityLevel(2U);
        auto gpu=gpuWorld.SpawnFromAsset("collision-gpu",asset,owner,0U,7123U);
        auto cpu=cpuWorld.SpawnFromAsset("collision-cpu",cpuAsset,owner,0U,7123U);
        ASSERT_TRUE(gpu.IsValid());ASSERT_TRUE(cpu.IsValid());
        std::vector<VFX::VfxColliderVolume> colliders;
        if(shape>=0) {
            VFX::VfxColliderVolume col;col.kind=static_cast<VFX::VfxColliderShapeKind>(shape);
            col.halfExtents={0.8F,0.04F,0.8F};col.radius=0.35F;col.height=1.3F;
            if(shape==2)ASSERT_TRUE(Math::TryMakeAxisAngle({0.F,0.F,1.F},Math::kPi*0.5F,col.rotation));
            colliders.push_back(col);
        }
        gpuWorld.SetSceneColliders(colliders);cpuWorld.SetSceneColliders(colliders);
        VfxGpuEmitterResourceStore resources(*renderDevice);
        // No CPU warm-up: verify real scheduled GPU births collide on first step.
        resources.TickWorld(gpuWorld,1.F/30.F);cpuWorld.Tick(1.F/30.F);
        auto* resident=resources.TryGetSimulation(gpu,0U);
        ASSERT_NE(resident,nullptr)<<gpuWorld.TryGetInstance(gpu)->GetEmitterBackendStatus(0U);
        const auto first=ReadCounters(*resident);
        const auto& expected=cpuWorld.TryGetInstance(cpu)->GetEmitterState(0U);
        ASSERT_EQ(first.liveCount,expected.liveCount);
        if(kill){EXPECT_EQ(first.liveCount,0U);continue;}
        ASSERT_GT(first.liveCount,0U);
        std::vector<VfxGpuParticleState> reference;
        ASSERT_TRUE(ParticleRenderBridge::BuildGpuParticleSeed(expected,reference));
        std::vector<VfxGpuParticleState> actual(first.liveCount);
        ASSERT_TRUE(renderDevice->ReadbackBuffer(resident->GetParticleBuffer(),
            {reinterpret_cast<std::byte*>(actual.data()),actual.size()*sizeof(VfxGpuParticleState)}));
        const auto byId=[](const auto& a,const auto& b){return a.id<b.id;};
        std::sort(actual.begin(),actual.end(),byId);std::sort(reference.begin(),reference.end(),byId);
        ExpectGpuParticlesMatchCpuReference(actual,reference,collisionVelocityTolerance);
        for(const auto& p:actual){EXPECT_GT(p.positionY,0.F);EXPECT_GT(p.velocityY,0.F);}
        // Refresh the moving primitive snapshot on the next step; no stale slot
        // should survive in the parameter ring. Newborns and survivors share the solver.
        if(shape>=0) {
            colliders[0].center.x+=0.03F;colliders[0].velocity={0.9F,0.F,0.F};
            gpuWorld.SetSceneColliders(colliders);cpuWorld.SetSceneColliders(colliders);
        }
        resources.TickWorld(gpuWorld,1.F/30.F);cpuWorld.Tick(1.F/30.F);
        const auto second=ReadCounters(*resident);
        reference.clear();
        ASSERT_TRUE(ParticleRenderBridge::BuildGpuParticleSeed(cpuWorld.TryGetInstance(cpu)->GetEmitterState(0U),reference));
        ASSERT_EQ(second.liveCount,reference.size());
        actual.resize(second.liveCount);
        ASSERT_TRUE(renderDevice->ReadbackBuffer(resident->GetParticleBuffer(),
            {reinterpret_cast<std::byte*>(actual.data()),actual.size()*sizeof(VfxGpuParticleState)}));
        std::sort(actual.begin(),actual.end(),byId);std::sort(reference.begin(),reference.end(),byId);
        ExpectGpuParticlesMatchCpuReference(actual,reference,collisionVelocityTolerance);
    }
}

TEST_F(VfxGpuEmitterSimulationGlTest, CollisionResolvesInitialOverlapButLetsOutwardMovementEscape) {
    auto inward=MakeGpuParticle(1U);auto outward=MakeGpuParticle(2U);
    inward.positionX=-0.2F;inward.positionY=0.04F;inward.positionZ=0.F;
    outward.positionX=0.2F;outward.positionY=0.04F;outward.positionZ=0.F;
    inward.velocityX=0.F;inward.velocityY=-3.F;inward.velocityZ=0.F;
    outward.velocityX=0.F;outward.velocityY=3.F;outward.velocityZ=0.F;
    const std::array initial{inward,outward};
    ASSERT_TRUE(simulation->Seed(initial));
    VfxGpuSimulationParams p;p.deltaSeconds=0.02F;p.collisionMode=2U;
    p.colliderCount=1U;p.collisionCoefficients={0.5F,0.F,0.F,0.25F};
    p.colliders[0].extentsRadius={1.F,0.05F,1.F,0.F};
    RunStep(p);
    auto actual=ReadParticles(2U);
    ASSERT_EQ(actual.size(),2U);
    EXPECT_NEAR(actual[0].positionY,0.0601F,2e-5F);
    EXPECT_NEAR(actual[0].velocityY,1.5F,2e-5F);
    EXPECT_NEAR(actual[1].positionY,0.1F,2e-5F);
    EXPECT_NEAR(actual[1].velocityY,3.F,2e-5F);
}

TEST(VfxGpuEmitterSimulationContractTest, EventRoutesAndDecodeAreBoundedAndDeterministic) {
    VFX::ParticleProgram program;
    program.maxParticles=512U;
    VFX::VfxParticleUpdateOp collision{};
    collision.type=Asset::ParticleModuleType::EventOnCollision;
    collision.targetEmitterIndex=1U;collision.intA=2;
    VFX::VfxParticleUpdateOp death=collision;
    death.type=Asset::ParticleModuleType::EventOnDeath;
    death.targetEmitterIndex=2U;death.intA=3;
    program.particleUpdateOps={collision,death};
    VfxGpuEventRoutes routes;
    ASSERT_TRUE(BuildVfxGpuEventRoutes(program,routes));
    EXPECT_EQ(routes,(VfxGpuEventRoutes{1U,2U,2U,3U}));
    program.particleUpdateOps.push_back(collision);
    EXPECT_FALSE(BuildVfxGpuEventRoutes(program,routes));
    program.particleUpdateOps.pop_back();program.maxParticles=513U;
    EXPECT_FALSE(BuildVfxGpuEventRoutes(program,routes));
    std::array<VfxGpuEventRecord,3> records{};
    records[0].meta={2U,5U,2U,3U};
    records[1].meta={2U,0U,2U,3U};
    records[2].meta={1U,0U,1U,2U};
    records[2].position={1.F,2.F,3.F,0.F};
    std::vector<VFX::VfxSubEmitEvent> out;
    ASSERT_TRUE(DecodeVfxGpuEvents(records,routes,out));
    ASSERT_EQ(out.size(),3U);
    EXPECT_EQ(out[0].targetEmitterIndex,1U);
    EXPECT_EQ(out[0].count,2U);
    EXPECT_FLOAT_EQ(out[0].worldPosition.y,2.F);
    EXPECT_EQ(out[1].targetEmitterIndex,2U);
    records[0]=records[1];EXPECT_FALSE(DecodeVfxGpuEvents(records,routes,out));
    records[0].meta={2U,5U,9U,3U};EXPECT_FALSE(DecodeVfxGpuEvents(records,routes,out));
    records[0].meta={2U,5U,2U,3U};records[0].position[0]=std::numeric_limits<float>::infinity();
    EXPECT_FALSE(DecodeVfxGpuEvents(records,routes,out));
}

TEST_F(VfxGpuEmitterSimulationGlTest, CollisionAndDeathEventsDrainOnceInStableOrder) {
    ASSERT_TRUE(simulation->EnableEvents({1U,2U,2U,3U}));
    auto survivor=MakeGpuParticle(3U),impact=MakeGpuParticle(1U),expired=MakeGpuParticle(2U,0.005F);
    for(auto* p:{&survivor,&impact,&expired}) {
        p->positionY=1.F;p->velocityX=p->velocityY=p->velocityZ=0.F;
    }
    impact.positionY=0.025F;impact.velocityY=-2.F;
    ASSERT_TRUE(simulation->Seed(std::array{survivor,expired,impact}));
    VfxGpuSimulationParams p;p.deltaSeconds=0.02F;p.collisionMode=1U;p.collisionKill=1U;
    p.collisionPlaneNormal={0.F,1.F,0.F,0.F};
    RunStep(p);
    std::vector<VFX::VfxSubEmitEvent> events;
    ASSERT_TRUE(simulation->GetBuffers().DrainEvents(events));
    ASSERT_EQ(events.size(),3U);
    EXPECT_EQ(events[0].targetEmitterIndex,1U);
    EXPECT_EQ(events[0].count,2U);
    EXPECT_NEAR(events[0].worldPosition.y,0.01F,0.001F);
    EXPECT_EQ(events[1].targetEmitterIndex,2U);
    EXPECT_EQ(events[1].count,3U);
    EXPECT_NEAR(events[1].worldPosition.y,events[0].worldPosition.y,1e-5F);
    EXPECT_EQ(events[2].targetEmitterIndex,2U);
    EXPECT_NEAR(events[2].worldPosition.y,1.F,1e-5F);
    EXPECT_EQ(ReadCounters().liveCount,1U);
    EXPECT_FALSE(simulation->GetBuffers().DrainEvents(events));
    RunStep(p);
    ASSERT_TRUE(simulation->GetBuffers().DrainEvents(events));
    EXPECT_TRUE(events.empty());
}

TEST_F(VfxGpuEmitterSimulationGlTest, EventPayloadFitsAllCollisionDeathsAtMaximumSourceCapacity) {
    ASSERT_TRUE(simulation->EnsureCapacity(kVfxGpuEventSourceCapacity));
    ASSERT_TRUE(simulation->EnableEvents({1U,1U,2U,1U}));
    auto initial=MakeGpuParticles(kVfxGpuEventSourceCapacity);
    for(auto& p:initial) {p.positionY=0.025F;p.velocityX=p.velocityZ=0.F;p.velocityY=-2.F;}
    ASSERT_TRUE(simulation->Seed(initial));
    VfxGpuSimulationParams p;p.deltaSeconds=0.02F;p.collisionMode=1U;p.collisionKill=1U;
    p.collisionPlaneNormal={0.F,1.F,0.F,0.F};
    RunStep(p);
    std::vector<VFX::VfxSubEmitEvent> events;
    ASSERT_TRUE(simulation->GetBuffers().DrainEvents(events));
    ASSERT_EQ(events.size(),2U*kVfxGpuEventSourceCapacity);
    for(std::size_t i=0;i<events.size();i+=2U) {
        EXPECT_EQ(events[i].targetEmitterIndex,1U);EXPECT_EQ(events[i+1U].targetEmitterIndex,2U);
        EXPECT_EQ(events[i].count,1U);EXPECT_EQ(events[i+1U].count,1U);
    }
    EXPECT_EQ(ReadCounters().liveCount,0U);
}

TEST_F(VfxGpuEmitterSimulationGlTest, AuthoredEventsSpawnCpuRecipientsWithoutDoubleEmission) {
    using Module=Asset::ParticleModuleType;
    auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& source=asset.emitters[0];
    source.name="Source";source.target=Asset::ParticleSimTarget::Auto;source.maxParticles=128U;
    source.emitterUpdate.clear();
    auto burst=Asset::MakeDefaultParticleModule(11U,Module::SpawnBurst);
    burst.ints["Count"]=3;burst.ints["Cycles"]=1;
    source.emitterUpdate.push_back(burst);
    auto vel=Asset::MakeDefaultParticleModule(12U,Module::InitialVelocity);
    vel.vectors["Velocity"].constant={0.F,-4.F,0.F};
    source.particleSpawn.push_back(vel);
    auto collision=Asset::MakeDefaultParticleModule(13U,Module::CollisionPlane);
    collision.ints["KillOnHit"]=1;source.particleUpdate.push_back(collision);
    auto impact=Asset::MakeDefaultParticleModule(14U,Module::EventOnCollision);
    impact.strings["TargetEmitter"]="Impact";impact.ints["Count"]=2;
    auto death=Asset::MakeDefaultParticleModule(15U,Module::EventOnDeath);
    death.strings["TargetEmitter"]="Death";death.ints["Count"]=3;
    source.particleUpdate.push_back(impact);source.particleUpdate.push_back(death);
    auto target=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty).emitters[0];
    target.target=Asset::ParticleSimTarget::Auto;target.name="Impact";target.maxParticles=128U;
    target.emitterUpdate.clear();target.particleSpawn[1].floats["Lifetime"].constant=5.F;
    asset.emitters.push_back(target);target.name="Death";target.space=Asset::ParticleSimSpace::Local;
    asset.emitters.push_back(target);
    auto cpuAsset=asset;cpuAsset.emitters[0].target=Asset::ParticleSimTarget::Cpu;
    VFX::VfxOwner owner{};owner.position={1.F,.05F,2.F};
    VFX::VfxWorld gpuWorld,cpuWorld;gpuWorld.SetQualityLevel(2U);cpuWorld.SetQualityLevel(2U);
    const auto gpu=gpuWorld.SpawnFromAsset("events-gpu",asset,owner,0U,4321U);
    const auto cpu=cpuWorld.SpawnFromAsset("events-cpu",cpuAsset,owner,0U,4321U);
    ASSERT_TRUE(gpu.IsValid());ASSERT_TRUE(cpu.IsValid());
    VfxGpuEmitterResourceStore resources(*renderDevice);
    for(int i=0;i<5;++i){resources.TickWorld(gpuWorld,1.F/60.F);cpuWorld.Tick(1.F/60.F);}
    auto* instance=gpuWorld.TryGetInstance(gpu);auto* reference=cpuWorld.TryGetInstance(cpu);
    ASSERT_NE(instance,nullptr);ASSERT_NE(reference,nullptr);
    ASSERT_TRUE(instance->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu())
        <<instance->GetEmitterBackendStatus(0U);
    EXPECT_TRUE(instance->GetSimulationOwnership().TryGet(1U)->CanSimulateCpu());
    EXPECT_TRUE(instance->GetSimulationOwnership().TryGet(2U)->CanSimulateCpu());
    EXPECT_EQ(instance->GetEmitterState(1U).liveCount,6U);
    EXPECT_EQ(instance->GetEmitterState(2U).liveCount,9U);
    EXPECT_EQ(instance->GetEmitterState(1U).liveCount,reference->GetEmitterState(1U).liveCount);
    EXPECT_EQ(instance->GetEmitterState(2U).liveCount,reference->GetEmitterState(2U).liveCount);
    auto* resident=resources.TryGetSimulation(gpu,0U);ASSERT_NE(resident,nullptr);
    EXPECT_EQ(ReadCounters(*resident).liveCount,0U);
    for(std::size_t targetIndex:{1U,2U}) {
        const auto& state=instance->GetEmitterState(targetIndex);
        const auto& expected=reference->GetEmitterState(targetIndex);
        ASSERT_EQ(state.posX.size(),expected.posX.size());
        for(std::size_t i=0;i<state.posX.size();++i) {
            EXPECT_NEAR(state.posX[i],expected.posX[i],1e-4F);
            EXPECT_NEAR(state.posY[i],expected.posY[i],1e-4F);
            EXPECT_NEAR(state.posZ[i],expected.posZ[i],1e-4F);
        }
    }
    for(int i=0;i<5;++i)resources.TickWorld(gpuWorld,1.F/60.F);
    EXPECT_EQ(instance->GetEmitterState(1U).liveCount,6U);
    EXPECT_EQ(instance->GetEmitterState(2U).liveCount,9U);

    // A separate world may admit four independent event sources; an additional
    // source must keep its complete CPU semantics, not drop its events.
    VFX::VfxWorld crowded;crowded.SetQualityLevel(2U);
    using Handle=decltype(gpu);
    std::vector<std::remove_const_t<Handle>> handles;
    for(unsigned i=0;i<kVfxGpuEventSourcesPerWorld+1U;++i) {
        auto h=crowded.SpawnFromAsset("events-crowded",asset,owner,0U,4321U+i);
        ASSERT_TRUE(h.IsValid());handles.push_back(h);
    }
    VfxGpuEmitterResourceStore crowdedResources(*renderDevice);
    for(int i=0;i<5;++i)crowdedResources.TickWorld(crowded,1.F/60.F);
    unsigned residentCount=0;
    for(auto h:handles) {
        auto* inst=crowded.TryGetInstance(h);ASSERT_NE(inst,nullptr);
        residentCount+=inst->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu()?1U:0U;
        EXPECT_EQ(inst->GetEmitterState(1U).liveCount,6U);
        EXPECT_EQ(inst->GetEmitterState(2U).liveCount,9U);
    }
    EXPECT_EQ(residentCount,kVfxGpuEventSourcesPerWorld);

    VFX::VfxWorld low;low.SetQualityLevel(0U);
    auto fallback=low.SpawnFromAsset("events-low",asset,owner,0U,4321U);
    ASSERT_TRUE(fallback.IsValid());
    VfxGpuEmitterResourceStore lowResources(*renderDevice);
    for(int i=0;i<5;++i)lowResources.TickWorld(low,1.F/60.F);
    auto* lowInstance=low.TryGetInstance(fallback);ASSERT_NE(lowInstance,nullptr);
    EXPECT_TRUE(lowInstance->GetSimulationOwnership().TryGet(0U)->CanSimulateCpu());
    EXPECT_GT(lowInstance->GetEmitterState(1U).liveCount,0U);
    EXPECT_GT(lowInstance->GetEmitterState(2U).liveCount,0U);
}

TEST_F(VfxGpuEmitterSimulationGlTest, WorldBudgetChargesRoundedGpuSlotsTogetherWithCpuParticles) {
    using Module=Asset::ParticleModuleType;
    auto cpuAsset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    cpuAsset.looping=false;cpuAsset.warmUpSeconds=.1F;cpuAsset.duration=5.F;
    auto& c=cpuAsset.emitters[0];c.target=Asset::ParticleSimTarget::Cpu;c.maxParticles=128U;
    c.emitterUpdate.clear();
    auto burst=Asset::MakeDefaultParticleModule(21U,Module::SpawnBurst);
    burst.ints["Count"]=40;burst.ints["Cycles"]=1;c.emitterUpdate.push_back(burst);
    c.particleSpawn[1].floats["Lifetime"].constant=5.F;
    auto gpuAsset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    gpuAsset.emitters[0].target=Asset::ParticleSimTarget::Auto;
    gpuAsset.emitters[0].maxParticles=48U; // actual rounded allocation: 64
    for(const auto budget:{100U,110U}){
        VFX::VfxWorld world;world.SetGlobalParticleBudget(budget);
        auto cpu=world.SpawnFromAsset("budget-cpu",cpuAsset);
        auto gpu=world.SpawnFromAsset("budget-gpu",gpuAsset);
        ASSERT_TRUE(cpu.IsValid());ASSERT_TRUE(gpu.IsValid());
        ASSERT_EQ(world.TryGetInstance(cpu)->GetLiveCount(),40U);
        VfxGpuEmitterResourceStore resources(*renderDevice);
        resources.TickWorld(world,.05F);
        auto* inst=world.TryGetInstance(gpu);ASSERT_NE(inst,nullptr);
        EXPECT_LE(world.GetStats().chargedParticles,budget);
        if(budget==100U){
            EXPECT_TRUE(inst->GetSimulationOwnership().TryGet(0U)->CanSimulateCpu());
            EXPECT_EQ(world.GetStats().gpuReservedSlots,0U);
            EXPECT_GT(world.GetStats().budgetDeniedGpuReservations,0U);
        } else {
            ASSERT_TRUE(inst->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu())<<inst->GetEmitterBackendStatus(0U);
            EXPECT_EQ(world.GetStats().gpuReservedSlots,64U);
            EXPECT_EQ(world.GetStats().chargedParticles,104U);
        }
        for(int j=0;j<20;++j){resources.TickWorld(world,.05F);EXPECT_LE(world.GetStats().chargedParticles,budget);}
    }
}

TEST_F(VfxGpuEmitterSimulationGlTest, GpuDeathEventsShareWorldBudgetWithCpuReceivers) {
    using Module=Asset::ParticleModuleType;
    auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& source=asset.emitters[0];source.name="Source";
    source.target=Asset::ParticleSimTarget::Auto;source.maxParticles=16U;
    source.emitterUpdate.clear();
    auto burst=Asset::MakeDefaultParticleModule(21U,Module::SpawnBurst);
    burst.ints["Count"]=3;burst.ints["Cycles"]=1;source.emitterUpdate.push_back(burst);
    source.particleSpawn[1].floats["Lifetime"].constant=.005F;
    auto event=Asset::MakeDefaultParticleModule(22U,Module::EventOnDeath);
    event.ints["Count"]=9;event.strings["TargetEmitter"]="Receiver";
    source.particleUpdate.push_back(event);
    auto target=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty).emitters[0];
    target.name="Receiver";target.emitterUpdate.clear();target.maxParticles=128U;
    target.particleSpawn[1].floats["Lifetime"].constant=5.F;
    asset.emitters.push_back(target);
    VFX::VfxWorld world;world.SetGlobalParticleBudget(20U);
    auto handle=world.SpawnFromAsset("gpu-event-budget",asset);ASSERT_TRUE(handle.IsValid());
    VfxGpuEmitterResourceStore resources(*renderDevice);
    for(int i=0;i<5;++i){resources.TickWorld(world,1.F/60.F);EXPECT_LE(world.GetStats().chargedParticles,20U);}
    auto* inst=world.TryGetInstance(handle);ASSERT_NE(inst,nullptr);
    ASSERT_TRUE(inst->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu())<<inst->GetEmitterBackendStatus(0U);
    EXPECT_EQ(world.GetStats().gpuReservedSlots,16U);
    EXPECT_EQ(inst->GetEmitterState(1U).liveCount,4U);
    EXPECT_EQ(world.GetStats().chargedParticles,20U);
    EXPECT_GT(world.GetStats().budgetDeniedBirths,0U);
}

TEST_F(VfxGpuEmitterSimulationGlTest, NativeProfileReportsRealDispatchesAndReleasesQueries) {
    if (renderDevice->GetCapabilities().timestampQueries != RenderFeatureSupport::Native) GTEST_SKIP();
    auto system=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    system.emitters[0].target=Asset::ParticleSimTarget::Auto;
    system.emitters[0].maxParticles=128U;
    VFX::VfxWorld world;world.SetQualityLevel(2U);
    auto handle=world.SpawnFromAsset("profile",system);ASSERT_TRUE(handle.IsValid());
    VfxGpuEmitterResourceStore resources(*renderDevice);
    resources.TickWorld(world,1.F/60.F);
    ASSERT_TRUE(world.TryGetInstance(handle)->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu());
    EXPECT_LT(resources.GetProfileSample().simulationMs,0.F);
    glFinish();
    const auto base=renderDevice->GetLiveResourceCount();
    resources.SetProfilingEnabled(true);
    for(int i=0;i<4;++i){resources.TickWorld(world,1.F/60.F);glFinish();}
    const auto sample=resources.GetProfileSample();
    EXPECT_GE(sample.simulationMs,0.F);EXPECT_TRUE(std::isfinite(sample.simulationMs));
    EXPECT_GT(sample.timedDispatches,0U);EXPECT_LT(sample.resolvedFrame,sample.observedFrame);
    EXPECT_EQ(sample.eventReadbacks,0U);
    resources.SetProfilingEnabled(false);
    EXPECT_LT(resources.GetProfileSample().simulationMs,0.F);
    EXPECT_EQ(renderDevice->GetLiveResourceCount(),base);
    resources.SetProfilingEnabled(true);resources.TickWorld(world,1.F/60.F);glFinish();
    resources.TickWorld(world,1.F/60.F);
    EXPECT_GE(resources.GetProfileSample().simulationMs,0.F);
    resources.SetProfilingEnabled(false);
    VFX::VfxWorld low;low.SetQualityLevel(0U);
    ASSERT_TRUE(low.SpawnFromAsset("profile-low",system).IsValid());
    VfxGpuEmitterResourceStore lowResources(*renderDevice);lowResources.SetProfilingEnabled(true);
    for(int i=0;i<3;++i)lowResources.TickWorld(low,1.F/60.F);
    EXPECT_LT(lowResources.GetProfileSample().simulationMs,0.F);
    EXPECT_EQ(lowResources.GetProfileSample().timedDispatches,0U);
}

TEST_F(VfxGpuEmitterSimulationGlTest, NativeProfileDiscardsOverflowFrameAndRecoversWithoutStoppingSimulation) {
    if (renderDevice->GetCapabilities().timestampQueries != RenderFeatureSupport::Native) GTEST_SKIP();
    auto system=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    system.duration=8.F;system.looping=true;
    system.emitters[0].target=Asset::ParticleSimTarget::Auto;
    system.emitters[0].maxParticles=128U;
    VFX::VfxWorld world;world.SetQualityLevel(2U);
    auto handle=world.SpawnFromAsset("profile-overflow",system);ASSERT_TRUE(handle.IsValid());
    VfxGpuEmitterResourceStore resources(*renderDevice);
    resources.TickWorld(world,1.F/60.F);glFinish();
    resources.SetProfilingEnabled(true);
    // 1.2 seconds at <=1/30 per step dispatches at least 36 groups, exceeding the 32-pair limit.
    resources.TickWorld(world,1.2F);glFinish();
    resources.TickWorld(world,1.F/60.F);glFinish();
    const auto overflow=resources.GetProfileSample();
    EXPECT_GT(overflow.resolvedFrame,0U);EXPECT_LT(overflow.simulationMs,0.F);
    EXPECT_EQ(overflow.timedDispatches,0U);
    ASSERT_TRUE(world.TryGetInstance(handle)->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu());
    resources.TickWorld(world,1.F/60.F);glFinish();
    const auto recovered=resources.GetProfileSample();
    EXPECT_GT(recovered.resolvedFrame,overflow.resolvedFrame);
    EXPECT_GE(recovered.simulationMs,0.F);EXPECT_GT(recovered.timedDispatches,0U);
    resources.SetProfilingEnabled(false);
}

TEST_F(VfxGpuEmitterSimulationGlTest, NativeProfileSeparatesEventReadbackFromExactBudgetAdmission) {
    using Module=Asset::ParticleModuleType;
    auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& source=asset.emitters[0];source.name="Source";source.target=Asset::ParticleSimTarget::Auto;
    source.maxParticles=128U;source.emitterUpdate.clear();
    auto burst=Asset::MakeDefaultParticleModule(21U,Module::SpawnBurst);
    burst.ints["Count"]=1;burst.ints["Cycles"]=1;source.emitterUpdate.push_back(burst);
    source.particleSpawn[1].floats["Lifetime"].constant=.005F;
    auto event=Asset::MakeDefaultParticleModule(22U,Module::EventOnDeath);
    event.ints["Count"]=1;event.strings["TargetEmitter"]="Receiver";source.particleUpdate.push_back(event);
    auto receiver=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty).emitters[0];
    receiver.name="Receiver";receiver.emitterUpdate.clear();receiver.particleSpawn[1].floats["Lifetime"].constant=5.F;
    asset.emitters.push_back(receiver);
    for(const auto budget:{128U,129U}) {
        VFX::VfxWorld world;world.SetGlobalParticleBudget(budget);
        auto handle=world.SpawnFromAsset("profile-event",asset);ASSERT_TRUE(handle.IsValid());
        VfxGpuEmitterResourceStore resources(*renderDevice);resources.SetProfilingEnabled(true);
        std::size_t records=0,calls=0;
        for(int i=0;i<5;++i){resources.TickWorld(world,1.F/60.F);glFinish();
            records+=resources.GetProfileSample().eventRecords;calls+=resources.GetProfileSample().eventReadbacks;
            EXPECT_GE(resources.GetProfileSample().eventReadbackMs,0.0);EXPECT_LE(world.GetStats().chargedParticles,budget);}
        auto* inst=world.TryGetInstance(handle);ASSERT_NE(inst,nullptr);
        ASSERT_TRUE(inst->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu());
        EXPECT_EQ(records,1U);EXPECT_GT(calls,0U);
        EXPECT_EQ(inst->GetEmitterState(1U).liveCount,budget-128U);
        EXPECT_EQ(world.GetStats().chargedParticles,budget);
        if(budget==128U) EXPECT_GT(world.GetStats().budgetDeniedBirths,0U);
    }
}

TEST_F(VfxGpuEmitterSimulationGlTest, ProductionProfileSamplesQuietAndEventWorkloads) {
    using Module=Asset::ParticleModuleType;
    const auto percentile=[](std::vector<double> values,double q) {
        if(values.empty())return -1.0;
        std::sort(values.begin(),values.end());
        return values[static_cast<std::size_t>(std::ceil(q*values.size()))-1U];
    };
    for(unsigned sourceCount:{1U,4U}) for(bool eventWorkload:{false,true}) for(bool autoGpu:{false,true}) {
        auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
        asset.looping=true;asset.duration=8.F;
        auto& source=asset.emitters[0];source.name="Source";
        // Event routes intentionally cap each GPU source at 512. Compare both modes
        // at the same accepted capacity, not an unsupported 1024-slot event asset.
        source.maxParticles=eventWorkload?kVfxGpuEventSourceCapacity:1024U;
        source.target=autoGpu?Asset::ParticleSimTarget::Auto:Asset::ParticleSimTarget::Cpu;
        source.emitterUpdate[0].floats["Rate"].constant=1200.F;
        source.particleSpawn[1].floats["Lifetime"].constant=eventWorkload?.05F:1.F;
        if(eventWorkload) {
            auto event=Asset::MakeDefaultParticleModule(21U,Module::EventOnDeath);
            event.ints["Count"]=2;event.strings["TargetEmitter"]="Receiver";source.particleUpdate.push_back(event);
            auto receiver=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty).emitters[0];
            receiver.name="Receiver";receiver.emitterUpdate.clear();receiver.maxParticles=1024U;
            receiver.particleSpawn[1].floats["Lifetime"].constant=.5F;asset.emitters.push_back(receiver);
        }
        VFX::VfxWorld world;world.SetQualityLevel(2U);
        std::vector<VFX::VfxHandle> handles;
        for(unsigned i=0;i<sourceCount;++i){auto h=world.SpawnFromAsset("profile-stress",asset);ASSERT_TRUE(h.IsValid());handles.push_back(h);}
        VfxGpuEmitterResourceStore resources(*renderDevice);resources.SetProfilingEnabled(true);
        for(int i=0;i<8;++i){resources.TickWorld(world,1.F/60.F);glFinish();}
        std::vector<double> hostMs, gpuMs, eventMs;
        std::size_t records=0U,calls=0U;std::uint64_t lastResolved=0U;
        for(int i=0;i<60;++i){
            const auto begin=std::chrono::steady_clock::now();
            resources.TickWorld(world,1.F/60.F);
            hostMs.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count());
            glFinish(); // Test only: comparable completed simulation between samples, not part of host timing.
            const auto sample=resources.GetProfileSample();
            if(sample.simulationMs>=0.F && sample.resolvedFrame!=lastResolved){gpuMs.push_back(sample.simulationMs);lastResolved=sample.resolvedFrame;}
            eventMs.push_back(sample.eventReadbackMs);records+=sample.eventRecords;calls+=sample.eventReadbacks;
            EXPECT_LE(world.GetStats().chargedParticles,world.GetStats().effectiveBudget);
        }
        for(auto h:handles){const auto* instance=world.TryGetInstance(h);ASSERT_NE(instance,nullptr);
            EXPECT_EQ(instance->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu(),autoGpu)
                << instance->GetEmitterBackendStatus(0U);}
        ASSERT_EQ(hostMs.size(),60U);
        if(autoGpu && renderDevice->GetCapabilities().timestampQueries==RenderFeatureSupport::Native) EXPECT_GE(gpuMs.size(),50U);
        if(autoGpu&&eventWorkload){EXPECT_GT(records,0U);EXPECT_GT(calls,0U);}else{EXPECT_EQ(calls,0U);EXPECT_EQ(records,0U);}
        std::printf("[VFX_PROFILE] %u source(s) %s %s n=%zu gpu_n=%zu host_p50=%.4f host_p95=%.4f host_p99=%.4f gpu_p95=%.4f gpu_p99=%.4f events_p95=%.4f calls=%zu records=%zu charged=%zu\n",
            sourceCount,eventWorkload?"event":"quiet",autoGpu?"Auto":"CPU",hostMs.size(),gpuMs.size(),
            percentile(hostMs,.5),percentile(hostMs,.95),percentile(hostMs,.99),percentile(gpuMs,.95),percentile(gpuMs,.99),
            percentile(eventMs,.95),calls,records,world.GetStats().chargedParticles);
    }
}

TEST_F(VfxGpuEmitterSimulationGlTest, ResidentFluidPersistsHeatAndDeterministicallyReducesSources) {
    ASSERT_TRUE(simulation->EnableFluid());
    auto particle=MakeGpuParticle(0U,.005F);
    particle.positionX=particle.positionY=particle.positionZ=.1F;
    particle.velocityX=1.F;particle.velocityY=particle.velocityZ=0.F;
    auto other=particle;other.id=1U;other.velocityX=.3F;
    const auto seed=std::array{particle,other};
    const auto readField=[&]{
        VfxGpuFluidPayload payload{};
        EXPECT_TRUE(renderDevice->ReadbackBuffer(simulation->GetBuffers().GetFluidTable(),
            std::as_writable_bytes(std::span{&payload,1U}),sizeof(VfxGpuLifetimeTables)));
        return payload;};
    for(std::uint32_t n:{8U,12U}){
        VfxGpuSimulationParams p;p.deltaSeconds=.02F;p.updateFlags=kVfxGpuFluidFlow;
        p.fluidOriginDx={-2.F,-2.F,-2.F,4.F/float(n)};
        p.fluidWindCoupling={0.F,0.F,0.F,4.F};p.fluidControls={2.F,0.F,3.F,0.F};
        p.fluidMeta[0]=n;
        ASSERT_TRUE(simulation->Seed(seed));RunStep(p);
        const auto first=readField();std::uint32_t count=0;float heat=0.F;
        for(std::size_t j=0;j<n*n*n;++j){
            count+=first.accum[j].count[0];heat=std::max(heat,first.cells[j].velocityHeat[3]);
            for(float v:first.cells[j].velocityHeat)EXPECT_TRUE(std::isfinite(v));
            EXPECT_GE(first.cells[j].velocityHeat[3],0.F);EXPECT_LE(first.cells[j].velocityHeat[3],1.F);
        }
        EXPECT_EQ(count,2U);EXPECT_GT(heat,0.F);
        EXPECT_EQ(ReadCounters().liveCount,0U);
        EXPECT_EQ(simulation->GetActiveFluidCellCount(),n*n*n);
        RunStep(p);const auto next=readField();float nextHeat=0.F;
        for(std::size_t j=0;j<n*n*n;++j)nextHeat=std::max(nextHeat,next.cells[kVfxGpuFluidMaxCells+j].velocityHeat[3]);
        EXPECT_GT(nextHeat,0.F);EXPECT_LE(nextHeat,heat+1e-6F);
        const std::array reversed{other,particle};ASSERT_TRUE(simulation->Seed(reversed));RunStep(p);
        const auto same=readField();
        EXPECT_EQ(std::memcmp(first.cells.data(),same.cells.data(),n*n*n*sizeof(VfxGpuFluidCell)),0);
        p.fluidMeta[0]=0;RunStep(p);EXPECT_EQ(simulation->GetActiveFluidCellCount(),0U);
    }
}

TEST_F(VfxGpuEmitterSimulationGlTest, AuthoredFluidFieldRespectsWorldAdmissionAndLowFallback) {
    using Module=Asset::ParticleModuleType;
    auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& emitter=asset.emitters[0];emitter.target=Asset::ParticleSimTarget::Auto;emitter.maxParticles=128U;
    emitter.emitterUpdate[0].floats["Rate"].constant=120.F;
    emitter.particleUpdate.push_back(Asset::MakeDefaultParticleModule(99U,Module::FluidFlow));
    VFX::VfxWorld world;world.SetQualityLevel(2U);
    std::vector<VFX::VfxHandle> handles;
    for(unsigned i=0;i<5;++i){auto h=world.SpawnFromAsset("fluid-resident",asset);ASSERT_TRUE(h.IsValid());handles.push_back(h);}
    VfxGpuEmitterResourceStore resources(*renderDevice);
    for(int i=0;i<5;++i)resources.TickWorld(world,1.F/60.F);
    unsigned resident=0;std::size_t cells=0;
    for(auto h:handles){
        auto* instance=world.TryGetInstance(h);ASSERT_NE(instance,nullptr);
        if(instance->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu()){
            ++resident;EXPECT_EQ(instance->GetFluidCellCount(),1728U);
            ASSERT_NE(resources.TryGetSimulation(h,0U),nullptr);
            EXPECT_EQ(resources.TryGetSimulation(h,0U)->GetActiveFluidCellCount(),1728U);
        }
        cells+=instance->GetFluidCellCount();
    }
    EXPECT_EQ(resident,kVfxGpuFluidMaxSourcesPerWorld);
    EXPECT_LE(cells,8U*1728U);
    VFX::VfxWorld low;low.SetQualityLevel(0U);
    auto h=low.SpawnFromAsset("fluid-low",asset);ASSERT_TRUE(h.IsValid());
    VfxGpuEmitterResourceStore lowResources(*renderDevice);
    for(int i=0;i<5;++i)lowResources.TickWorld(low,1.F/60.F);
    auto* instance=low.TryGetInstance(h);ASSERT_NE(instance,nullptr);
    EXPECT_TRUE(instance->GetSimulationOwnership().TryGet(0U)->CanSimulateCpu());
    EXPECT_EQ(instance->GetFluidCellCount(),0U);EXPECT_GT(instance->GetLiveCount(),0U);
}

TEST_F(VfxGpuEmitterSimulationGlTest, AngularOnlyWakeUsesTangentialSurfaceVelocity) {
    auto particle=MakeGpuParticle(1U);particle.positionX=1.F;particle.positionY=particle.positionZ=0.F;
    particle.velocityX=particle.velocityY=particle.velocityZ=0.F;
    ASSERT_TRUE(simulation->Seed(std::array{particle}));
    VfxGpuSimulationParams p;p.deltaSeconds=.1F;p.updateFlags=kVfxGpuObjectWake;
    p.wakeControls={1.F,4.F,1.5F,0.F};p.colliderCount=1U;
    p.colliders[0].extentsRadius={.5F,.5F,.5F,0.F};p.colliders[0].angularVelocity={0.F,0.F,4.F,0.F};
    RunStep(p);auto actual=ReadParticles(1U);ASSERT_EQ(actual.size(),1U);
    EXPECT_NEAR(actual[0].velocityY,.15F,2e-5F);EXPECT_NEAR(actual[0].positionY,.015F,2e-5F);
    EXPECT_NEAR(actual[0].velocityX,0.F,1e-5F);
}

TEST_F(VfxGpuEmitterSimulationGlTest, ObjectWakeMatchesAnalyticCapAndIgnoresStationarySurfaces) {
    auto particle=MakeGpuParticle(1U);
    particle.positionX=1.F;particle.positionY=0.F;particle.positionZ=0.F;
    particle.velocityX=particle.velocityY=particle.velocityZ=0.F;
    for(bool moving:{false,true}) {
        ASSERT_TRUE(simulation->Seed(std::array{particle}));
        VfxGpuSimulationParams p;
        p.deltaSeconds=0.1F;p.updateFlags=kVfxGpuObjectWake;
        p.wakeControls={1.F,4.F,2.F,0.F};p.colliderCount=1U;
        p.colliders[0].extentsRadius={0.5F,0.5F,0.5F,0.F};
        p.colliders[0].velocityHeight={moving?4.F:0.F,0.F,0.F,0.F};
        RunStep(p);auto actual=ReadParticles(1U);
        ASSERT_EQ(actual.size(),1U);
        EXPECT_NEAR(actual[0].velocityX,moving?0.2F:0.F,2e-5F);
        EXPECT_NEAR(actual[0].positionX,moving?1.02F:1.F,2e-5F);
        EXPECT_NEAR(actual[0].velocityY,0.F,2e-5F);
    }
}

TEST_F(VfxGpuEmitterSimulationGlTest, OwnerInheritanceAndObjectWakeMatchCpuAcrossMovingPrimitives) {
    using Module=Asset::ParticleModuleType;
    using Kind=Asset::ParticleValueKind;
    for(bool collision:{false,true}) for(int shape=0;shape<3;++shape) {
        SCOPED_TRACE(collision);
        SCOPED_TRACE(shape);
        auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
        auto& e=asset.emitters[0];e.target=Asset::ParticleSimTarget::Auto;
        e.maxParticles=128U;e.emitterUpdate[0].floats["Rate"].constant=90.F;e.render[0].ints["Blend"]=0;
        auto shapeOp=Asset::MakeDefaultParticleModule(21U,Module::ShapeSphere);
        shapeOp.floats["Radius"].constant=0.1F;
        auto inherited=Asset::MakeDefaultParticleModule(22U,Module::InheritOwnerVelocity);
        auto& scale=inherited.floats["Scale"];scale.kind=Kind::RandomRange;scale.min=0.2F;scale.max=0.8F;
        auto second=Asset::MakeDefaultParticleModule(23U,Module::InheritOwnerVelocity);
        second.floats["Scale"].constant=0.3F;
        auto velocity=Asset::MakeDefaultParticleModule(24U,Module::InitialVelocity);
        velocity.vectors["Velocity"].constant={0.1F,0.2F,0.1F};
        auto lifetime=Asset::MakeDefaultParticleModule(25U,Module::InitialLifetime);
        auto& life=lifetime.floats["Lifetime"];life.kind=Kind::RandomRange;life.min=0.8F;life.max=1.5F;
        e.particleSpawn={shapeOp,inherited,velocity,lifetime,second,
            Asset::MakeDefaultParticleModule(26U,Module::InitialSize),Asset::MakeDefaultParticleModule(27U,Module::InitialColor),
            Asset::MakeDefaultParticleModule(30U,Module::InitialSpin)}; // Full-lane test snapshot requires spin.
        auto wake=Asset::MakeDefaultParticleModule(28U,Module::ObjectWake);
        wake.floats["Radius"].constant=2.F;wake.floats["Strength"].constant=2.F;wake.floats["MaxAcceleration"].constant=1.5F;
        e.particleUpdate={wake};
        if(collision)e.particleUpdate.push_back(Asset::MakeDefaultParticleModule(29U,Module::CollisionPhysics));
        auto cpuAsset=asset;cpuAsset.emitters[0].target=Asset::ParticleSimTarget::Cpu;
        VFX::VfxOwner owner{};owner.position={0.F,1.5F,0.F};owner.velocity={1.F,0.1F,-0.3F};
        ASSERT_TRUE(Math::TryMakeAxisAngle({0.F,0.F,1.F},0.7F,owner.rotation));
        VFX::VfxWorld gw,cw;gw.SetQualityLevel(2U);cw.SetQualityLevel(2U);
        auto g=gw.SpawnFromAsset("wake-gpu",asset,owner,0U,7123U);
        auto c=cw.SpawnFromAsset("wake-cpu",cpuAsset,owner,0U,7123U);
        ASSERT_TRUE(g.IsValid());ASSERT_TRUE(c.IsValid());
        VfxGpuEmitterResourceStore resources(*renderDevice);
        VFX::VfxColliderVolume moving;moving.kind=static_cast<VFX::VfxColliderShapeKind>(shape);
        moving.center={0.6F,1.5F,0.F};moving.radius=0.15F;moving.height=0.6F;
        moving.halfExtents={0.15F,0.3F,0.15F};moving.velocity={-1.F,0.F,0.8F};
        ASSERT_TRUE(Math::TryMakeAxisAngle({0.F,0.F,1.F},0.4F,moving.rotation));
        VFX::VfxColliderVolume floor;floor.center={0.F,-0.1F,0.F};floor.halfExtents={10.F,0.1F,10.F};
        for(int step=0;step<8;++step) {
            owner.position+=owner.velocity*(1.F/60.F);
            if(step==4)owner.velocity={-0.5F,0.2F,0.5F};
            moving.center+=moving.velocity*(1.F/60.F);
            if(step==4)moving.velocity={0.F,0.F,0.F}; // no stale wake from stopped object
            ASSERT_TRUE(gw.SetOwner(g,owner));ASSERT_TRUE(cw.SetOwner(c,owner));
            gw.SetSceneColliders({moving,floor});cw.SetSceneColliders({moving,floor});
            resources.TickWorld(gw,1.F/60.F);cw.Tick(1.F/60.F);
        }
        auto* resident=resources.TryGetSimulation(g,0U);
        ASSERT_NE(resident,nullptr)<<gw.TryGetInstance(g)->GetEmitterBackendStatus(0U);
        std::vector<VfxGpuParticleState> expected;
        ASSERT_TRUE(ParticleRenderBridge::BuildGpuParticleSeed(cw.TryGetInstance(c)->GetEmitterState(0U),expected));
        const auto counters=ReadCounters(*resident);
        ASSERT_EQ(counters.liveCount,expected.size());ASSERT_GT(counters.liveCount,5U);
        std::vector<VfxGpuParticleState> actual(counters.liveCount);
        ASSERT_TRUE(renderDevice->ReadbackBuffer(resident->GetParticleBuffer(),
            {reinterpret_cast<std::byte*>(actual.data()),actual.size()*sizeof(VfxGpuParticleState)}));
        const auto byId=[](const auto& a,const auto& b){return a.id<b.id;};
        std::sort(actual.begin(),actual.end(),byId);std::sort(expected.begin(),expected.end(),byId);
        ExpectGpuParticlesMatchCpuReference(actual,expected);
        EXPECT_EQ(resident->GetDiagnostics().seedUploads,1U);
        EXPECT_EQ(resident->GetDiagnostics().lifetimeTableUploads,1U);
        EXPECT_NE(actual.front().velocityX,actual.back().velocityX);
    }
}


TEST(VfxGpuEmitterSimulationContractTest, AlphaSortRejectsModelAndInvalidCapacity) {
    NullRenderDevice device;
    VfxGpuSpriteSort sorter(device);
    std::string error;
    EXPECT_FALSE(sorter.Initialize(0U, &error));
    EXPECT_FALSE(sorter.Initialize(kVfxGpuAlphaSortMaxCapacity+1U, &error));
    EXPECT_FALSE(sorter.Initialize(32U, &error));
    EXPECT_EQ(sorter.GetSortedBuffer(),kInvalidBufferHandle);
    EXPECT_EQ(sorter.GetDispatchCount(),0U);
    EXPECT_FALSE(sorter.Prepare({}, {}, {}, {}, {}, {}));
}

TEST_F(VfxGpuEmitterSimulationGlTest, AlphaSortUsesCurrentCameraAndPreservesResidentSimulationState) {
    ASSERT_TRUE(simulation->EnsureCapacity(kVfxGpuAlphaSortMaxCapacity));
    for (std::size_t count : {0U,1U,3U,257U,4096U}) {
        SCOPED_TRACE(count);
        std::vector<VfxGpuParticleState> initial;
        for (std::size_t i=0;i<count;++i) {
            // Deliberately descending identities, repeated depths and negative depths.
            const auto id=static_cast<std::uint32_t>(count-i);
            auto p=MakeGpuParticle(id);
            p.positionX=static_cast<float>(i%5U)-2.F;
            p.positionY=static_cast<float>(i%3U);
            p.positionZ=static_cast<float>(i%17U)-8.F;
            p.velocityX=p.velocityY=p.velocityZ=0.F;
            p.sizeX=0.1F+static_cast<float>(id)*0.001F; // unique visual identity
            p.rotationRadians=0.F;p.spinRadiansPerSecond=0.F;
            initial.push_back(p);
        }
        ASSERT_TRUE(simulation->Seed(initial));
        auto params=MakeGpuParams(0U);
        params.accelerationY=0.F;params.dragCoefficient=0.F;
        RunStep(params);
        auto raw=ReadRawParticles(count);
        const auto before=ReadDrawCommand();
        ASSERT_EQ(before.instanceCount,count);
        std::vector<VfxSpriteGpuInstance> source(count),actual(count);
        if(count)ASSERT_TRUE(renderDevice->ReadbackBuffer(simulation->GetSpriteInstanceBuffer(),
            std::as_writable_bytes(std::span{source})));
        VfxDrawList list;
        VfxSpriteBatch appearance;appearance.blend=1;
        ASSERT_TRUE(simulation->AppendDrawBatch(list,appearance));
        ASSERT_EQ(list.gpuSpriteBatches.size(),1U);
        auto& batch=list.gpuSpriteBatches.front();
        ASSERT_NE(batch.alphaSort,nullptr);
        ASSERT_EQ(batch.particleBuffer,simulation->GetParticleBuffer());
        EXPECT_NE(batch.alphaSort->GetSortedBuffer(),batch.spriteInstanceBuffer);
        const auto dispatchesBefore=simulation->GetDiagnostics().dispatchesRecorded;
        const auto viewsBefore=batch.alphaSort->GetDispatchCount();
        // A reversed camera and a degenerate forward (radial fallback) must
        // independently read the same simulation snapshot, including while paused.
        const Math::Vector3 eye{0.5F,0.25F,1.F};
        for(const Math::Vector3 direction : {Math::Vector3{0.F,0.F,-1.F},Math::Vector3{0.F,0.F,2.F},Math::Vector3{},Math::Vector3{0.F,0.F,-1.F}}) {
            SCOPED_TRACE(direction.z);
            ASSERT_TRUE(batch.alphaSort->Prepare(batch.particleBuffer,batch.spriteInstanceBuffer,
                batch.indirectDrawCommandBuffer,batch.resourceLease,eye,direction));
            if(count) {
                ASSERT_TRUE(renderDevice->ReadbackBuffer(batch.alphaSort->GetSortedBuffer(),
                    std::as_writable_bytes(std::span{actual})));
                std::vector<std::size_t> order(count);
                for(std::size_t i=0;i<count;++i)order[i]=i;
                const auto depth=[&](std::size_t i) {
                    const Math::Vector3 rel{source[i].posX-eye.x,source[i].posY-eye.y,source[i].posZ-eye.z};
                    return Math::LengthSquared(direction)>1e-8F ? Math::Dot(rel,Math::Normalize(direction)) : Math::LengthSquared(rel);
                };
                // The lattice uses exact squared radial distances to make ties
                // independent of CPU/GPU square-root rounding.
                std::sort(order.begin(),order.end(),[&](auto a,auto b) {
                    const auto da=depth(a),db=depth(b);
                    return da!=db?da>db:raw[a].id<raw[b].id;
                });
                for(std::size_t i=0;i<count;++i)
                    EXPECT_EQ(std::memcmp(&actual[i],&source[order[i]],sizeof(VfxSpriteGpuInstance)),0)
                        << "sorted index " << i << ", expected particle " << raw[order[i]].id;
            }
        }
        EXPECT_EQ(batch.alphaSort->GetDispatchCount(),viewsBefore+4U);
        EXPECT_EQ(simulation->GetDiagnostics().dispatchesRecorded,dispatchesBefore);
        const auto after=ReadDrawCommand();
        EXPECT_EQ(std::memcmp(&before,&after,sizeof(before)),0);
        EXPECT_EQ(ReadRawParticles(count),raw);
        if(count) {
            std::vector<VfxSpriteGpuInstance> sourceAfter(count);
            ASSERT_TRUE(renderDevice->ReadbackBuffer(simulation->GetSpriteInstanceBuffer(),
                std::as_writable_bytes(std::span{sourceAfter})));
            EXPECT_EQ(std::memcmp(source.data(),sourceAfter.data(),count*sizeof(VfxSpriteGpuInstance)),0);
        }
        EXPECT_FALSE(batch.alphaSort->Prepare(batch.particleBuffer,batch.alphaSort->GetSortedBuffer(),
            batch.indirectDrawCommandBuffer,batch.resourceLease,eye,{}));
    }
}


TEST_F(VfxGpuEmitterSimulationGlTest, AlphaSortedSpritesReverseVisibleLayeringAcrossOppositeCameras) {
    auto red=MakeGpuParticle(41U),blue=MakeGpuParticle(9U);
    red.positionX=red.positionY=blue.positionX=blue.positionY=0.F;
    red.positionZ=0.3F;blue.positionZ=-0.3F;
    red.velocityX=red.velocityY=red.velocityZ=blue.velocityX=blue.velocityY=blue.velocityZ=0.F;
    red.sizeX=red.sizeY=blue.sizeX=blue.sizeY=1.F;
    red.rotationRadians=blue.rotationRadians=red.spinRadiansPerSecond=blue.spinRadiansPerSecond=0.F;
    red.colorR=1.F;red.colorG=red.colorB=0.F;
    blue.colorB=1.F;blue.colorR=blue.colorG=0.F;
    red.colorA=blue.colorA=0.5F;
    ASSERT_TRUE(simulation->Seed(std::array{red,blue}));
    auto params=MakeGpuParams(0U);params.accelerationY=0.F;params.dragCoefficient=0.F;
    RunStep(params);
    const auto original=ReadRawParticles(2U);
    VfxDrawList list;VfxSpriteBatch appearance;appearance.blend=1;appearance.emissive=1.F;
    ASSERT_TRUE(simulation->AppendDrawBatch(list,appearance));
    ASSERT_EQ(list.gpuSpriteBatches.size(),1U);
    auto& batch=list.gpuSpriteBatches.front();
    ASSERT_NE(batch.alphaSort,nullptr);

    Threading::ThreadPool threads{1U};
    Asset::AssetBundle assets;
    Asset::FileSystem fs(assets);
    Shader::ShaderManagerConfig cfg;
    cfg.compileSynchronously=true;
    cfg.cachePath=::AE::Tests::MakeTestCaseDirectory("vfx-alpha-sort-pixels")/"shader-cache";
    Shader::ShaderManager shaders(threads,eventSystem,*renderDevice,fs,cfg);
    VfxSpriteRenderer renderer;
    renderer.Initialize(*renderDevice,shaders);
    struct RenderCleanup {
        VfxSpriteRenderer& renderer;IRenderDevice& device;TextureHandle white=kInvalidTextureHandle;
        ~RenderCleanup(){renderer.Destroy(device);if(white!=kInvalidTextureHandle)device.DestroyTexture(white);}
    } cleanup{renderer,*renderDevice};
    ASSERT_TRUE(renderer.AreTranslucentProgramsReady());
    const std::array<std::uint8_t,16> white{255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255};
    cleanup.white=renderDevice->CreateTexture(TextureDesc{2U,2U,TextureFormat::RGBA8Unorm},std::as_bytes(std::span{white}));
    ASSERT_NE(cleanup.white,kInvalidTextureHandle);
    auto resolve=[&](std::string_view,std::string_view){VfxResolvedBatchAppearance a;a.albedoTexture=cleanup.white;return a;};
    const auto simulationSteps=simulation->GetDiagnostics().dispatchesRecorded;
    std::array<std::array<std::uint8_t,4>,2> sortedPixels{},unsortedPixels{};
    for(std::size_t i=0;i<2U;++i) {
        const float side=i==0?1.F:-1.F;
        VfxSpriteFrameContext view;
        view.cameraPosition={0.F,0.F,3.F*side};view.cameraForward={0.F,0.F,-side};
        view.cameraRight={side,0.F,0.F};view.viewportWidth=view.viewportHeight=64U;
        view.sceneDepthTexture=cleanup.white; // depth 1, no opaque occlusion
        Math::Quaternion rotation{};
        if(i==1U)ASSERT_TRUE(Math::TryMakeAxisAngle({0.F,1.F,0.F},Math::kPi,rotation));
        view.viewProjection=Math::Matrix4x4::Orthographic(-1.F,1.F,-1.F,1.F,0.1F,10.F)*
            Math::Matrix4x4::ViewFromPositionAndRotation(view.cameraPosition,rotation);
        renderer.PrepareFrameBatches(*renderDevice,list,view);
        auto draw=[&](bool sorted,std::array<std::uint8_t,4>& pixel) {
            auto cmd=renderDevice->CreateCommandBuffer();
            ASSERT_NE(cmd,nullptr);
            RenderPassDesc pass;pass.clearColor={0.F,0.F,0.F,1.F};pass.depthLoadOp=LoadOp::DontCare;
            cmd->BeginRenderPass(pass);
            std::size_t indirect=0;
            if(sorted) {
                EXPECT_EQ(renderer.RecordTranslucentBatches(*cmd,view,resolve,nullptr,nullptr,&indirect),1U);
            } else {
                // Deliberately bypass view ordering as the negative control.
                EXPECT_TRUE(renderer.RecordGpuEmitterBatch(*cmd,view,batch.appearance,batch.spriteInstanceBuffer,
                    batch.indirectDrawCommandBuffer,resolve,&indirect));
            }
            EXPECT_EQ(indirect,1U);
            cmd->EndRenderPass();renderDevice->Submit(std::move(cmd));
            glFinish();glReadPixels(32,32,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel.data());
            EXPECT_EQ(glGetError(),static_cast<GLenum>(GL_NO_ERROR));
        };
        draw(true,sortedPixels[i]);
        draw(false,unsortedPixels[i]);
    }
    // Premultiplied blend, equal 50% alpha: nearer color contributes twice as
    // much as farther color. Opposite views must reverse that relationship.
    EXPECT_GT(static_cast<int>(sortedPixels[0][0]),static_cast<int>(sortedPixels[0][2])+24);
    EXPECT_GT(static_cast<int>(sortedPixels[1][2]),static_cast<int>(sortedPixels[1][0])+24);
    // Unsorted source order is fixed, so it cannot produce correct dominance
    // from both camera sides. No assumed compaction order is needed.
    EXPECT_FALSE(unsortedPixels[0][0]>unsortedPixels[0][2] && unsortedPixels[1][2]>unsortedPixels[1][0]);
    EXPECT_EQ(ReadRawParticles(2U),original);
    EXPECT_EQ(simulation->GetDiagnostics().dispatchesRecorded,simulationSteps);
    EXPECT_EQ(batch.alphaSort->GetDispatchCount(),2U);
}

TEST_F(VfxGpuEmitterSimulationGlTest, AuthoredAlphaEmitterPreflightsSortAndOversizeRetainsCpu) {
    auto asset=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& emitter=asset.emitters[0];emitter.target=Asset::ParticleSimTarget::Auto;
    emitter.maxParticles=128U;emitter.render[0].ints["Blend"]=1;
    emitter.emitterUpdate[0].floats["Rate"].constant=90.F;
    auto oversized=asset;oversized.emitters[0].maxParticles=4097U;
    VFX::VfxWorld world;world.SetQualityLevel(2U);
    const auto valid=world.SpawnFromAsset("alpha-sort",asset);
    const auto tooLarge=world.SpawnFromAsset("alpha-too-large",oversized);
    ASSERT_TRUE(valid.IsValid());ASSERT_TRUE(tooLarge.IsValid());
    VfxGpuEmitterResourceStore resources(*renderDevice);
    resources.TickWorld(world,0.05F);
    ASSERT_TRUE(world.TryGetInstance(valid)->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu());
    EXPECT_TRUE(world.TryGetInstance(tooLarge)->GetSimulationOwnership().TryGet(0U)->CanSimulateCpu());
    EXPECT_EQ(resources.TryGetSimulation(tooLarge,0U),nullptr);
    VfxDrawList list;resources.AppendWorldDrawBatches(world,list);
    ASSERT_EQ(list.gpuSpriteBatches.size(),1U);
    auto& batch=list.gpuSpriteBatches[0];
    ASSERT_NE(batch.alphaSort,nullptr);
    EXPECT_EQ(batch.appearance.blend,1);
    EXPECT_TRUE(batch.alphaSort->Prepare(batch.particleBuffer,batch.spriteInstanceBuffer,
        batch.indirectDrawCommandBuffer,batch.resourceLease,{},{0.F,0.F,-1.F}));
}


TEST(VfxGpuEmitterSimulationContractTest, GpuSmokeLightingRejectsModelAndInvalidCapacity) {
    NullRenderDevice device;VfxGpuSpriteLighting light(device);std::string error;
    EXPECT_FALSE(light.Initialize(0U,&error));
    EXPECT_FALSE(light.Initialize(kVfxGpuLightingMaxCapacity+1U,&error));
    EXPECT_FALSE(light.Initialize(32U,&error));
    EXPECT_EQ(light.GetLitBuffer(),kInvalidBufferHandle);
    EXPECT_FALSE(light.Prepare({},{},{},{},2));
}

TEST_F(VfxGpuEmitterSimulationGlTest, GpuSmokeLightingMatchesCpuAndKeepsNonColorLanes) {
    ASSERT_TRUE(simulation->EnsureCapacity(256U));
    std::vector<VfxGpuParticleState> seed;
    for(std::uint32_t i=0;i<120U;++i){
        auto p=MakeGpuParticle(i+1U);
        p.positionX=static_cast<float>(i%3U)*.15F;
        p.positionY=static_cast<float>(i%20U)*.12F;
        p.positionZ=static_cast<float>(i%4U)*.12F;
        p.velocityX=p.velocityY=p.velocityZ=0.F;
        p.sizeX=.5F;p.sizeY=.6F;
        p.colorR=.8F;p.colorG=.7F;p.colorB=.6F;p.colorA=i%17U==0U?0.F:.55F;
        seed.push_back(p);
    }
    ASSERT_TRUE(simulation->Seed(seed));
    auto params=MakeGpuParams(0U);params.accelerationY=0.F;params.dragCoefficient=0.F;
    RunStep(params);
    auto raw=ReadRawParticles(seed.size());
    VfxDrawList list;VfxSpriteBatch a;a.blend=1;a.lighting=2;
    ASSERT_TRUE(simulation->AppendDrawBatch(list,a));
    ASSERT_EQ(list.gpuSpriteBatches.size(),1U);
    auto& batch=list.gpuSpriteBatches[0];ASSERT_NE(batch.alphaSort,nullptr);ASSERT_NE(batch.lighting,nullptr);
    VfxSpriteFrameContext view;
    view.cameraPosition={0.F,1.F,4.F};view.scatteringAmbient={.16F,.17F,.18F};
    view.scatteringLightBudget=2U;view.scatteringLightCount=3U;
    view.smokeGridResolution=16U;view.smokeRaySteps=8U;
    view.scatteringLights[0].directional=true;view.scatteringLights[0].direction={0,-1,0};
    view.scatteringLights[0].color={1,.7F,.4F};view.scatteringLights[0].intensity=.9F;
    view.scatteringLights[1].position={100.F,100.F,100.F};view.scatteringLights[1].range=1.F;
    view.scatteringLights[1].intensity=30.F;view.scatteringLights[1].color={0,0,1.F};
    view.scatteringLights[2].position={1.F,1.F,1.F};view.scatteringLights[2].range=4.F;
    view.scatteringLights[2].intensity=.8F;view.scatteringLights[2].color={.3F,.5F,1.F};
    ASSERT_TRUE(batch.alphaSort->Prepare(batch.particleBuffer,batch.spriteInstanceBuffer,
        batch.indirectDrawCommandBuffer,batch.resourceLease,view.cameraPosition,view.cameraForward));
    const auto sourceHandle=batch.alphaSort->GetSortedBuffer();
    std::vector<VfxSpriteGpuInstance> source(seed.size()),actual(seed.size()),repeat(seed.size());
    ASSERT_TRUE(renderDevice->ReadbackBuffer(sourceHandle,std::as_writable_bytes(std::span{source})));
    for(std::int32_t mode:{1,2,3}){
        SCOPED_TRACE(mode);
        for(std::uint32_t budget:{0U,2U}) {
            SCOPED_TRACE(budget);
            view.scatteringLightBudget=budget;
            auto reference=source;
            std::vector<std::array<float,4>> fractions(source.size());
            if(mode>=2)ApplyVfxSmokeLighting(reference,view,fractions);
            else {
                // For center scattering, mirror the batch selection of one key
                // and the relevant local light (the distant blue distractor is out of range).
                auto selected=view;selected.scatteringLightCount=budget==0U?0U:2U;
                selected.scatteringLights[1]=view.scatteringLights[2];
                for(auto& p:reference)ApplyVfxScatteringLighting(p,selected);
            }
            ASSERT_TRUE(batch.lighting->Prepare(sourceHandle,batch.indirectDrawCommandBuffer,batch.resourceLease,view,mode));
            ASSERT_TRUE(renderDevice->ReadbackBuffer(batch.lighting->GetLitBuffer(),std::as_writable_bytes(std::span{actual})));
            ASSERT_TRUE(batch.lighting->Prepare(sourceHandle,batch.indirectDrawCommandBuffer,batch.resourceLease,view,mode));
            ASSERT_TRUE(renderDevice->ReadbackBuffer(batch.lighting->GetLitBuffer(),std::as_writable_bytes(std::span{repeat})));
            EXPECT_EQ(std::memcmp(actual.data(),repeat.data(),actual.size()*sizeof(VfxSpriteGpuInstance)),0);
            if(mode==3){
                std::vector<std::array<float,4>> volume(source.size()+2U);
                ASSERT_TRUE(renderDevice->ReadbackBuffer(batch.lighting->GetVolumeBuffer(),std::as_writable_bytes(std::span{volume})));
                EXPECT_FLOAT_EQ(volume[0][3],budget==0U?0.F:1.F);
                if(budget!=0U){EXPECT_FLOAT_EQ(volume[1][1],-1.F);}
                for(std::size_t k=0;k<source.size();++k)for(std::size_t c=0;c<3;++c){
                    EXPECT_NEAR(volume[k+2U][c],fractions[k][c],.015F);
                    EXPECT_GE(volume[k+2U][c],0.F);EXPECT_LE(volume[k+2U][c],1.F);
                }
            }
            for(std::size_t k=0;k<actual.size();++k) {
                EXPECT_EQ(std::memcmp(&source[k],&actual[k],offsetof(VfxSpriteGpuInstance,packedColorBits)),0);
                const auto bits=std::bit_cast<std::uint32_t>(actual[k].packedColorBits);
                EXPECT_EQ(bits>>24U,std::bit_cast<std::uint32_t>(source[k].packedColorBits)>>24U);
                float r,g,b,alpha,rr,gg,bb,aa;
                UnpackVfxRgba8Unorm(bits,actual[k].colorHdrScale,r,g,b,alpha);
                UnpackVfxRgba8Unorm(std::bit_cast<std::uint32_t>(reference[k].packedColorBits),
                    reference[k].colorHdrScale,rr,gg,bb,aa);
                // One-byte repack and bounded fixed-point density quantization, linear RGB.
                EXPECT_NEAR(r,rr,.015F);EXPECT_NEAR(g,gg,.015F);EXPECT_NEAR(b,bb,.015F);EXPECT_FLOAT_EQ(alpha,aa);
            }
        }
    }
    ASSERT_TRUE(renderDevice->ReadbackBuffer(sourceHandle,std::as_writable_bytes(std::span{repeat})));
    EXPECT_EQ(std::memcmp(source.data(),repeat.data(),source.size()*sizeof(VfxSpriteGpuInstance)),0);
    EXPECT_EQ(ReadRawParticles(seed.size()),raw);
    EXPECT_FALSE(batch.lighting->Prepare(sourceHandle,batch.indirectDrawCommandBuffer,batch.resourceLease,view,4));
}

TEST_F(VfxGpuEmitterSimulationGlTest, AuthoredLitSmokeAndLocalVolumePreflightResources) {
    auto system=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& emitter=system.emitters[0];emitter.target=Asset::ParticleSimTarget::Auto;emitter.maxParticles=128U;
    emitter.render[0].ints["Blend"]=1;emitter.render[0].ints["Lighting"]=2;
    auto volume=system;volume.emitters[0].render[0].ints["Lighting"]=3;
    VFX::VfxWorld world;world.SetQualityLevel(2U);
    const auto g=world.SpawnFromAsset("gpu-lit-smoke",system);
    const auto c=world.SpawnFromAsset("cpu-local-volume",volume);
    ASSERT_TRUE(g.IsValid());ASSERT_TRUE(c.IsValid());
    VfxGpuEmitterResourceStore resources(*renderDevice);resources.TickWorld(world,.05F);
    ASSERT_TRUE(world.TryGetInstance(g)->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu());
    EXPECT_TRUE(world.TryGetInstance(c)->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu());
    VfxDrawList list;resources.AppendWorldDrawBatches(world,list);
    ASSERT_EQ(list.gpuSpriteBatches.size(),2U);
    std::set<std::int32_t> lightingModes;
    for(auto& batch:list.gpuSpriteBatches){
        lightingModes.insert(batch.appearance.lighting);
        ASSERT_NE(batch.lighting,nullptr);ASSERT_NE(batch.alphaSort,nullptr);
        EXPECT_NE(batch.lighting->GetVolumeBuffer(),kInvalidBufferHandle);
    }
    EXPECT_EQ(lightingModes,(std::set<std::int32_t>{2,3}));
}
TEST_F(VfxGpuEmitterSimulationGlTest, ResidentRibbonBuildsStableConnectedSegmentsAndDrawsPixels) {
    ASSERT_TRUE(simulation->EnsureCapacity(128U));
    std::vector<VfxGpuParticleState> seed;
    const std::array<float,5> xs{-.8F,-.4F,0.F,0.F,.4F};
    for(std::uint32_t i:{4U,1U,5U,3U,2U}){
        auto p=MakeGpuParticle(i);p.positionX=xs[i-1];p.positionY=p.positionZ=0;
        p.velocityX=p.velocityY=p.velocityZ=0;p.sizeX=p.sizeY=1;
        p.colorR=1;p.colorG=.2F;p.colorB=.1F;p.colorA=1;
        seed.push_back(p);
    }
    ASSERT_TRUE(simulation->Seed(seed));
    auto params=MakeGpuParams(0U);params.accelerationY=0;params.dragCoefficient=0;RunStep(params);
    const auto original=ReadRawParticles(5U);
    VfxDrawList list;VfxGpuRibbonBatch a;
    a.width=.25F;a.tileLength=.2F;a.trailLength=4U;a.appearance.blend=1;a.appearance.emissive=1;
    ASSERT_TRUE(simulation->AppendRibbonBatch(list,a));
    EXPECT_FALSE(simulation->AppendRibbonBatch(list,a));
    ASSERT_EQ(list.gpuRibbonBatches.size(),1U);auto& batch=list.gpuRibbonBatches.front();
    ASSERT_NE(batch.geometry,nullptr);
    VfxSpriteFrameContext view;view.cameraPosition={0,0,3};view.viewportWidth=view.viewportHeight=64;
    view.viewProjection=Math::Matrix4x4::Orthographic(-1.F,1.F,-1.F,1.F,.1F,10.F)*
        Math::Matrix4x4::ViewFromPositionAndRotation(view.cameraPosition,{});
    ASSERT_TRUE(batch.geometry->Prepare(batch.particleBuffer,batch.sourceDraw,batch.resourceLease,view,a.width,a.tileLength,a.trailLength));
    DrawIndexedIndirectCommand draw{};
    ASSERT_TRUE(renderDevice->ReadbackBuffer(batch.geometry->GetDrawCommand(),std::as_writable_bytes(std::span{&draw,1U})));
    EXPECT_EQ(draw.instanceCount,2U);EXPECT_EQ(draw.indexCount,6U);
    std::array<VfxGpuRibbonSegment,2> seg{},again{};
    ASSERT_TRUE(renderDevice->ReadbackBuffer(batch.geometry->GetSegments(),std::as_writable_bytes(std::span{seg})));
    EXPECT_NEAR(seg[0].startU[0],-.4F,1e-5F);EXPECT_NEAR(seg[0].endU[0],0.F,1e-5F);
    EXPECT_NEAR(seg[1].endU[0],.4F,1e-5F);EXPECT_NEAR(seg[0].startU[3],0.F,1e-5F);
    EXPECT_NEAR(seg[0].endU[3],2.F,1e-5F);EXPECT_NEAR(seg[1].startU[3],2.F,1e-5F);
    EXPECT_NEAR(seg[1].endU[3],4.F,1e-5F);EXPECT_NEAR(seg[0].sideWidth[1],-1.F,1e-5F);
    EXPECT_NEAR(seg[0].sideWidth[3],.125F,1e-5F);EXPECT_NEAR(seg[1].color1[0],1.F,1e-5F);
    ASSERT_TRUE(batch.geometry->Prepare(batch.particleBuffer,batch.sourceDraw,batch.resourceLease,view,a.width,a.tileLength,a.trailLength));
    ASSERT_TRUE(renderDevice->ReadbackBuffer(batch.geometry->GetSegments(),std::as_writable_bytes(std::span{again})));
    EXPECT_EQ(std::memcmp(seg.data(),again.data(),sizeof(seg)),0);
    auto reverse=view;reverse.cameraPosition.z=-3.F;reverse.cameraForward={0,0,1};
    ASSERT_TRUE(batch.geometry->Prepare(batch.particleBuffer,batch.sourceDraw,batch.resourceLease,reverse,a.width,a.tileLength,a.trailLength));
    ASSERT_TRUE(renderDevice->ReadbackBuffer(batch.geometry->GetSegments(),std::as_writable_bytes(std::span{again})));
    EXPECT_NEAR(again[0].sideWidth[1],1.F,1e-5F);
    EXPECT_EQ(ReadRawParticles(5U),original);
    EXPECT_EQ(ReadDrawCommand().instanceCount,5U);
    Threading::ThreadPool threads{1U};Asset::AssetBundle assets;Asset::FileSystem fs(assets);
    Shader::ShaderManagerConfig cfg;cfg.compileSynchronously=true;
    cfg.cachePath=::AE::Tests::MakeTestCaseDirectory("vfx-ribbon-pixels")/"shader-cache";
    Shader::ShaderManager shaders(threads,eventSystem,*renderDevice,fs,cfg);VfxSpriteRenderer renderer;
    renderer.Initialize(*renderDevice,shaders);
    struct Cleanup {VfxSpriteRenderer& renderer;IRenderDevice& device;TextureHandle tex=kInvalidTextureHandle;
        ~Cleanup(){renderer.Destroy(device);if(tex!=kInvalidTextureHandle)device.DestroyTexture(tex);}} cleanup{renderer,*renderDevice};
    const std::array<std::uint8_t,4> white{255,255,255,255};
    cleanup.tex=renderDevice->CreateTexture(TextureDesc{1U,1U,TextureFormat::RGBA8Unorm},std::as_bytes(std::span{white}));
    ASSERT_NE(cleanup.tex,kInvalidTextureHandle);view.sceneDepthTexture=cleanup.tex;
    renderer.PrepareFrameBatches(*renderDevice,list,view);
    auto cmd=renderDevice->CreateCommandBuffer();ASSERT_NE(cmd,nullptr);
    RenderPassDesc pass;pass.clearColor={0,0,0,1};pass.depthLoadOp=LoadOp::DontCare;cmd->BeginRenderPass(pass);
    std::size_t ribbonDraws=0,indirect=0;
    auto resolve=[&](std::string_view,std::string_view){VfxResolvedBatchAppearance r;r.albedoTexture=cleanup.tex;return r;};
    EXPECT_EQ(renderer.RecordTranslucentBatches(*cmd,view,resolve,nullptr,&ribbonDraws,&indirect),1U);
    EXPECT_EQ(ribbonDraws,1U);EXPECT_EQ(indirect,1U);
    cmd->EndRenderPass();renderDevice->Submit(std::move(cmd));glFinish();
    std::array<std::uint8_t,4> interior{},outside{};
    glReadPixels(38,32,1,1,GL_RGBA,GL_UNSIGNED_BYTE,interior.data());
    glReadPixels(38,50,1,1,GL_RGBA,GL_UNSIGNED_BYTE,outside.data());
    EXPECT_GT(interior[0],100U);EXPECT_LT(outside[0],10U);
    EXPECT_EQ(glGetError(),static_cast<GLenum>(GL_NO_ERROR));
    EXPECT_EQ(ReadRawParticles(5U),original);
}
TEST_F(VfxGpuEmitterSimulationGlTest, AuthoredRibbonRetainsGpuOwnershipAndCapFallback) {
    auto system=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    auto& em=system.emitters.front();em.target=Asset::ParticleSimTarget::Auto;em.maxParticles=128;
    em.render.clear();em.render.push_back(Asset::MakeDefaultParticleModule(127U,Asset::ParticleModuleType::RibbonRenderer));
    auto oversized=system;oversized.emitters[0].maxParticles=4097U;
    VFX::VfxWorld world;world.SetQualityLevel(2);
    auto g=world.SpawnFromAsset("resident-ribbon",system),c=world.SpawnFromAsset("cpu-ribbon",oversized);
    ASSERT_TRUE(g.IsValid());ASSERT_TRUE(c.IsValid());
    VfxGpuEmitterResourceStore resources(*renderDevice);resources.TickWorld(world,.05F);
    EXPECT_TRUE(world.TryGetInstance(g)->GetSimulationOwnership().TryGet(0U)->CanSimulateGpu());
    EXPECT_TRUE(world.TryGetInstance(c)->GetSimulationOwnership().TryGet(0U)->CanSimulateCpu());
    VfxDrawList list;resources.AppendWorldDrawBatches(world,list);
    ASSERT_EQ(list.gpuRibbonBatches.size(),1U);EXPECT_TRUE(list.gpuSpriteBatches.empty());
    EXPECT_NE(list.gpuRibbonBatches[0].geometry,nullptr);
    EXPECT_NEAR(list.gpuRibbonBatches[0].width,.1F,1e-6F);
    EXPECT_EQ(list.gpuRibbonBatches[0].trailLength,16U);
}

TEST_F(VfxGpuEmitterSimulationGlTest, StepUpdatesCompactsAndSpawnsWithoutPerStepParticleReadback) {
    auto initial = MakeGpuParticles(3U);
    initial[0].lifetimeSeconds = 0.004F;
    ASSERT_TRUE(simulation->Seed(initial));

    VfxGpuSimulationParams params = MakeGpuParams(2U);
    params.maxParticles = static_cast<std::uint32_t>(simulation->GetCapacity());
    const auto expectedParticles = SimulateCpuReference(initial, params);
    RunStep(params);

    const VfxGpuParticleCounters counters = ReadCounters();
    EXPECT_EQ(counters.liveCount, 4U);
    EXPECT_EQ(counters.nextParticleId, 6U);
    EXPECT_EQ(counters.spawnOverflowCount, 0U);

    const DrawIndexedIndirectCommand draw = ReadDrawCommand();
    EXPECT_EQ(draw.indexCount, 6U);
    EXPECT_EQ(draw.instanceCount, counters.liveCount);

    const auto rawParticles = ReadRawParticles(counters.liveCount);
    std::vector<VfxSpriteGpuInstance> spriteInstances(counters.liveCount);
    ASSERT_TRUE(renderDevice->ReadbackBuffer(
        simulation->GetSpriteInstanceBuffer(),
        std::span<std::byte>{reinterpret_cast<std::byte*>(spriteInstances.data()),
                             spriteInstances.size() * sizeof(VfxSpriteGpuInstance)}));
    ASSERT_EQ(rawParticles.size(), spriteInstances.size());
    for (std::size_t index = 0U; index < rawParticles.size(); ++index) {
        const VfxGpuParticleState& state = rawParticles[index];
        const VfxSpriteGpuInstance& sprite = spriteInstances[index];
        EXPECT_FLOAT_EQ(sprite.posX, state.positionX);
        EXPECT_FLOAT_EQ(sprite.posY, state.positionY);
        EXPECT_FLOAT_EQ(sprite.posZ, state.positionZ);
        EXPECT_FLOAT_EQ(sprite.rotationRad, state.rotationRadians);
        EXPECT_FLOAT_EQ(sprite.velX, state.velocityX);
        EXPECT_FLOAT_EQ(sprite.velY, state.velocityY);
        EXPECT_FLOAT_EQ(sprite.velZ, state.velocityZ);
        EXPECT_FLOAT_EQ(sprite.sizeX, state.sizeX);
        EXPECT_FLOAT_EQ(sprite.sizeY, state.sizeY);
        EXPECT_FLOAT_EQ(sprite.frame, 0.0F);
        float decodedR = 0.0F, decodedG = 0.0F, decodedB = 0.0F, decodedA = 0.0F;
        UnpackVfxRgba8Unorm(std::bit_cast<std::uint32_t>(sprite.packedColorBits),
                            sprite.colorHdrScale, decodedR, decodedG, decodedB, decodedA);
        EXPECT_NEAR(decodedR, state.colorR, 0.01F);
        EXPECT_NEAR(decodedG, state.colorG, 0.01F);
        EXPECT_NEAR(decodedB, state.colorB, 0.01F);
        EXPECT_NEAR(decodedA, state.colorA, 0.01F);
    }

    const auto particles = ReadParticles(counters.liveCount);
    ASSERT_EQ(particles.size(), 4U);
    ExpectGpuParticlesMatchCpuReference(particles, expectedParticles);
    EXPECT_EQ(particles[0].id, 2U);
    EXPECT_EQ(particles[1].id, 3U);
    EXPECT_EQ(particles[2].id, 4U);
    EXPECT_EQ(particles[3].id, 5U);

    const VfxGpuParticleState original = initial[1];
    const float dt = params.deltaSeconds;
    const float expectedVelocityY = original.velocityY +
        (params.accelerationY - original.velocityY * params.dragCoefficient) * dt;
    const float expectedPositionY = original.positionY + expectedVelocityY * dt;
    EXPECT_NEAR(particles[0].velocityY, expectedVelocityY, 2.0e-5F);
    EXPECT_NEAR(particles[0].positionY, expectedPositionY, 2.0e-5F);
    EXPECT_NEAR(particles[0].ageSeconds, original.ageSeconds + dt, 2.0e-5F);
    EXPECT_NEAR(particles[0].lifetimeSeconds, original.lifetimeSeconds - dt, 2.0e-5F);

    for (const VfxGpuParticleState& particle : particles) {
        EXPECT_TRUE(std::isfinite(particle.positionX));
        EXPECT_TRUE(std::isfinite(particle.positionY));
        EXPECT_TRUE(std::isfinite(particle.positionZ));
        EXPECT_TRUE(std::isfinite(particle.lifetimeSeconds));
        EXPECT_GT(particle.lifetimeSeconds, 0.0F);
    }
    VfxDrawList drawList;
    VfxSpriteBatch appearance;
    appearance.blend = 1;
    appearance.texturePath = "textures/vfx/spark.aetex";
    appearance.rows = 2;
    appearance.cols = 4;
    ASSERT_TRUE(simulation->AppendDrawBatch(drawList, std::move(appearance)));
    VfxSpriteBatch duplicateAppearance;
    duplicateAppearance.blend = 1;
    EXPECT_FALSE(simulation->AppendDrawBatch(drawList, std::move(duplicateAppearance)));
    ASSERT_EQ(drawList.gpuSpriteBatches.size(), 1U);
    EXPECT_TRUE(drawList.HasTranslucentBatches());
    EXPECT_EQ(drawList.gpuSpriteBatches[0].spriteInstanceBuffer,
              simulation->GetSpriteInstanceBuffer());
    EXPECT_EQ(drawList.gpuSpriteBatches[0].indirectDrawCommandBuffer,
              simulation->GetIndirectDrawCommandBuffer());
    EXPECT_TRUE(drawList.gpuSpriteBatches[0].appearance.instances.empty());
    drawList.Clear();
    EXPECT_TRUE(drawList.gpuSpriteBatches.empty());

    EXPECT_EQ(glGetError(), static_cast<GLenum>(GL_NO_ERROR));
}

TEST_F(VfxGpuEmitterSimulationGlTest, SpawnOverflowIsBoundedAndDrawCountMatchesAcceptedParticles) {
    const auto initial = MakeGpuParticles(3U);
    ASSERT_TRUE(simulation->Seed(initial));

    VfxGpuSimulationParams overflowParams = MakeGpuParams(4U);
    overflowParams.maxParticles = 4U;
    RunStep(overflowParams);

    const VfxGpuParticleCounters counters = ReadCounters();
    EXPECT_EQ(counters.liveCount, 4U);
    EXPECT_EQ(counters.spawnOverflowCount, 3U);
    EXPECT_EQ(counters.nextParticleId, 5U) << "rejected spawns do not consume particle IDs";

    const DrawIndexedIndirectCommand draw = ReadDrawCommand();
    EXPECT_EQ(draw.instanceCount, 4U);
    EXPECT_LE(draw.instanceCount, 4U);

    const auto particles = ReadParticles(counters.liveCount);
    ASSERT_EQ(particles.size(), 4U);
    EXPECT_EQ(particles.back().id, 4U);
    for (const VfxGpuParticleState& particle : particles) {
        EXPECT_NE(particle.flags & kVfxGpuParticleAlive, 0U);
    }
}

TEST_F(VfxGpuEmitterSimulationGlTest, TierCapKeepsExistingParticlesAndNewbornsIntegrate) {
    auto initial=MakeGpuParticles(3U);
    ASSERT_TRUE(simulation->Seed(initial));
    auto params=MakeGpuParams(4U);
    params.maxParticles=static_cast<std::uint32_t>(simulation->GetCapacity());
    params.spawnCapacity=2U; // Quality lowered: do not discard already-live particles.
    RunStep(params);
    auto counters=ReadCounters();
    ASSERT_EQ(counters.liveCount,3U);
    EXPECT_EQ(counters.spawnOverflowCount,4U);
    EXPECT_EQ(counters.nextParticleId,4U);
    auto after=ReadParticles(counters.liveCount);
    ExpectGpuParticlesMatchCpuReference(after,SimulateCpuReference(initial,params));
    params.spawnCapacity=4U;
    params.spawnLifetimeSeconds=params.deltaSeconds*0.5F; // Born then killed in the same tick.
    RunStep(params);
    counters=ReadCounters();
    EXPECT_EQ(counters.liveCount,3U);
    EXPECT_EQ(counters.spawnOverflowCount,3U);
    EXPECT_EQ(counters.nextParticleId,5U); // One admitted birth consumed an ID.
    EXPECT_EQ(ReadDrawCommand().instanceCount,3U);
    ExpectGpuParticlesMatchCpuReference(ReadParticles(counters.liveCount),
                                       SimulateCpuReference(after,params));
}

TEST_F(VfxGpuEmitterSimulationGlTest, RejectsSpawnRangeThatWouldWrapParticleIds) {
    const std::vector<VfxGpuParticleState> initial{
        MakeGpuParticle(std::numeric_limits<std::uint32_t>::max() - 2U)};
    ASSERT_TRUE(simulation->Seed(initial));

    VfxGpuSimulationParams params = MakeGpuParams(2U);
    std::unique_ptr<ICommandBuffer> commands = renderDevice->CreateCommandBuffer();
    ASSERT_NE(commands, nullptr);
    EXPECT_FALSE(simulation->Step(*commands, params));
    EXPECT_EQ(simulation->GetDiagnostics().dispatchesRecorded, 0U);
    EXPECT_EQ(simulation->GetDiagnostics().rejectedOperations, 1U);
}

TEST_F(VfxGpuEmitterSimulationGlTest, MultipleFramesKeepTheSimulationStateOnTheGpu) {
    const auto initial = MakeGpuParticles(2U);
    ASSERT_TRUE(simulation->Seed(initial));

    VfxGpuSimulationParams firstStep = MakeGpuParams(1U);
    firstStep.maxParticles = static_cast<std::uint32_t>(simulation->GetCapacity());
    const VfxGpuSimulationParams secondStep = firstStep;
    const auto afterFirstStep = SimulateCpuReference(initial, firstStep);
    const auto afterSecondStep = SimulateCpuReference(afterFirstStep, secondStep);

    RunStep(firstStep);
    RunStep(secondStep);

    const VfxGpuParticleCounters counters = ReadCounters();
    EXPECT_EQ(counters.liveCount, 4U);
    EXPECT_EQ(counters.nextParticleId, 5U);
    EXPECT_EQ(ReadDrawCommand().instanceCount, 4U);
    EXPECT_EQ(simulation->GetDiagnostics().dispatchesRecorded, 2U);
    EXPECT_EQ(simulation->GetDiagnostics().seedUploads, 1U);
    EXPECT_EQ(simulation->GetDiagnostics().parameterUploads, 2U);

    // Compare by stable particle identity after the second ping-pong transition. The GPU's
    // atomic compaction order is intentionally unspecified and must not affect parity.
    ExpectGpuParticlesMatchCpuReference(ReadParticles(counters.liveCount), afterSecondStep);
}

} // namespace
} // namespace AE::Render::Tests
