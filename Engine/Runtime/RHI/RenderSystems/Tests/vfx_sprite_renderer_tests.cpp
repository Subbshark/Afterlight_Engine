// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

#include <gtest/gtest.h>
#include <bit>

#include "Support/test_scratch.h"
#include "particle_render_bridge.h"
#include "null_render_device.h"
#include "vfx_flipbook.h"
#include "vfx_draw_list.h"
#include "vfx_sprite_renderer.h"
#include "vfx_templates.h"
#include "vfx_world.h"

namespace AE::Render {
namespace {

constexpr float kEpsilon = 1.0e-4F;

TEST(VfxSpriteRendererTest, SceneScatteringRespondsToNearbyLightAndPreservesAlpha) {
    const auto original = MakeVfxSpriteGpuInstance({0.0F,0.0F,0.0F}, 0.0F, {}, 0.0F, {1.0F,1.0F},
                                                    0.5F,0.5F,0.5F,0.4F);
    auto near = original, far = original;
    VfxSpriteFrameContext context;
    context.scatteringAmbient = {0.15F,0.15F,0.15F};
    context.cameraPosition = {0.0F,0.0F,2.0F};
    context.scatteringLightCount = 1U;
    context.scatteringLights[0].position = {0.0F,0.0F,1.0F};
    context.scatteringLights[0].color = {1.0F,0.1F,0.1F};
    context.scatteringLights[0].range = 6.0F;
    context.scatteringLights[0].intensity = 4.0F;
    ApplyVfxScatteringLighting(near, context);
    context.scatteringLights[0].position = {0.0F,0.0F,20.0F};
    ApplyVfxScatteringLighting(far, context);
    float nr,ng,nb,na,fr,fg,fb,fa;
    UnpackVfxRgba8Unorm(std::bit_cast<std::uint32_t>(near.packedColorBits),near.colorHdrScale,nr,ng,nb,na);
    UnpackVfxRgba8Unorm(std::bit_cast<std::uint32_t>(far.packedColorBits),far.colorHdrScale,fr,fg,fb,fa);
    EXPECT_GT(nr,fr+0.1F);
    EXPECT_GT(nr,ng+0.1F);
    EXPECT_NEAR(na,0.4F,1.0F/255.0F);
    EXPECT_FLOAT_EQ(na,fa);
}


TEST(VfxSpriteRendererTest, SmokeVolumeShadowsFollowLightAndPreserveOpacity) {
    const auto particle = [](float y) {
        return MakeVfxSpriteGpuInstance({0.0F,y,0.0F}, 0.0F, {}, 0.0F, {0.6F,0.6F},
                                         0.6F,0.6F,0.6F,0.8F);
    };
    const auto brightness = [](const VfxSpriteGpuInstance& p) {
        float r,g,b,a;
        UnpackVfxRgba8Unorm(std::bit_cast<std::uint32_t>(p.packedColorBits),p.colorHdrScale,r,g,b,a);
        return r;
    };
    VfxSpriteFrameContext context;
    context.scatteringAmbient = {0.15F,0.15F,0.15F};
    context.cameraPosition={0.0F,0.0F,3.0F};
    context.scatteringLightCount=1U;
    context.scatteringLights[0].directional=true;
    context.scatteringLights[0].intensity=2.0F;
    const std::vector<VfxSpriteGpuInstance> source{particle(0.0F),particle(0.25F),
        particle(0.5F),particle(0.75F),particle(1.0F)};
    for (const auto resolution : {8U,12U,16U}) {
        SCOPED_TRACE(resolution);
        context.smokeGridResolution=resolution;
        context.smokeRaySteps=resolution/2U;
        auto top=source, bottom=source, repeat=source, old=source;
        context.scatteringLights[0].direction={0.0F,-1.0F,0.0F};
        ApplyVfxSmokeLighting(top,context);
        ApplyVfxSmokeLighting(repeat,context);
        for (auto& p : old) ApplyVfxScatteringLighting(p,context);
        EXPECT_LT(brightness(top.front()),brightness(old.front())-0.03F);
        EXPECT_NEAR(brightness(top.back()),brightness(old.back()),0.01F);
        context.scatteringLights[0].direction={0.0F,1.0F,0.0F};
        ApplyVfxSmokeLighting(bottom,context);
        EXPECT_GT(brightness(bottom.front()),brightness(top.front())+0.03F);
        EXPECT_LT(brightness(bottom.back()),brightness(top.back())-0.03F);
        for (std::size_t j=0; j<source.size(); ++j) {
            EXPECT_EQ(std::bit_cast<std::uint32_t>(top[j].packedColorBits) >> 24U,
                      std::bit_cast<std::uint32_t>(source[j].packedColorBits) >> 24U);
            EXPECT_EQ(std::bit_cast<std::uint32_t>(top[j].packedColorBits),
                      std::bit_cast<std::uint32_t>(repeat[j].packedColorBits));
            EXPECT_FLOAT_EQ(top[j].posY,source[j].posY);
        }
    }
    auto sparse=std::vector<VfxSpriteGpuInstance>{particle(0.0F)};
    auto reference=sparse;
    ApplyVfxSmokeLighting(sparse,context);
    ApplyVfxScatteringLighting(reference[0],context);
    EXPECT_EQ(std::bit_cast<std::uint32_t>(sparse[0].packedColorBits),
              std::bit_cast<std::uint32_t>(reference[0].packedColorBits));
    std::vector<VfxSpriteGpuInstance> empty;
    ApplyVfxSmokeLighting(empty,context);
}

TEST(VfxSpriteRendererTest, SmokeVolumeRanksRelevantLightBeforeProfileCap) {
    const auto p = [](float y) {
        return MakeVfxSpriteGpuInstance({0.0F,y,0.0F},0.0F,{},0.0F,{0.6F,0.6F},0.6F,0.6F,0.6F,0.8F);
    };
    const std::vector<VfxSpriteGpuInstance> source{p(0.0F),p(0.25F),p(0.5F),p(0.75F),p(1.0F)};
    VfxSpriteFrameContext context;
    context.cameraPosition={0.0F,0.0F,8.0F};
    context.scatteringLightCount=1;
    context.scatteringLights[0].position={0.0F,1.5F,0.0F};
    context.scatteringLights[0].range=5.0F;
    context.scatteringLights[0].intensity=8.0F;
    context.scatteringLights[0].color={0.9F,0.4F,0.2F};
    for (const std::size_t budget : {1U,4U}) {
        SCOPED_TRACE(budget);
        context.scatteringLightBudget=budget;
        auto reference=source, crowded=source;
        ApplyVfxSmokeLighting(reference,context);
        auto competing=context;
        competing.scatteringLightCount=2U;
        competing.scatteringLights[1]=context.scatteringLights[0];
        competing.scatteringLights[0].position=context.cameraPosition;
        competing.scatteringLights[0].range=1.0F;
        competing.scatteringLights[0].intensity=32.0F;
        ApplyVfxSmokeLighting(crowded,competing);
        for (std::size_t j=0;j<source.size();++j) {
            EXPECT_EQ(std::bit_cast<std::uint32_t>(crowded[j].packedColorBits),
                      std::bit_cast<std::uint32_t>(reference[j].packedColorBits));
            EXPECT_FLOAT_EQ(crowded[j].colorHdrScale,reference[j].colorHdrScale);
        }
    }
}
TEST(VfxSpriteRendererTest, CompatibilitySmokeKeepsDirectionalBaseWhenLocalLightFades) {
    const auto p=[](float y) { return MakeVfxSpriteGpuInstance({0.0F,y,0.0F},0.0F,{},0.0F,
        {0.5F,0.5F},0.5F,0.5F,0.5F,0.8F); };
    const std::vector<VfxSpriteGpuInstance> source{p(0.0F),p(0.4F),p(0.8F),p(2.0F),p(2.4F)};
    VfxSpriteFrameContext context;
    context.scatteringAmbient={0.08F,0.08F,0.08F};
    context.cameraPosition={0.0F,1.0F,5.0F};
    context.scatteringLightBudget=2U;
    context.smokeGridResolution=8U;
    context.smokeRaySteps=4U;
    context.scatteringLightCount=2U;
    context.scatteringLights[0].position={0.0F,0.1F,0.0F};
    context.scatteringLights[0].color={1.0F,0.3F,0.1F};
    context.scatteringLights[0].range=1.2F;
    context.scatteringLights[0].intensity=3.0F;
    context.scatteringLights[1].directional=true;
    context.scatteringLights[1].direction={0.0F,-1.0F,0.0F};
    context.scatteringLights[1].color={1.0F,1.0F,1.0F};
    context.scatteringLights[1].intensity=0.9F;
    auto bright=source, dim=source, midpoint=source;
    ApplyVfxSmokeLighting(bright,context);
    context.scatteringLights[0].intensity=0.0F;
    ApplyVfxSmokeLighting(dim,context);
    context.scatteringLights[0].intensity=1.5F;
    ApplyVfxSmokeLighting(midpoint,context);
    const auto red=[](const VfxSpriteGpuInstance& v) {
        float r,g,b,a;
        UnpackVfxRgba8Unorm(std::bit_cast<std::uint32_t>(v.packedColorBits),v.colorHdrScale,r,g,b,a);
        return r;
    };
    for (std::size_t j=3;j<source.size();++j) {
        EXPECT_FLOAT_EQ(red(bright[j]),red(dim[j]));
        EXPECT_FLOAT_EQ(red(midpoint[j]),red(dim[j]));
    }
    EXPECT_GT(red(bright[0]),red(midpoint[0]));
    EXPECT_GT(red(midpoint[0]),red(dim[0]));
    EXPECT_GT(red(dim.back()),0.1F);
}

TEST(VfxSpriteRendererTest, BuiltinGasAtlasIsUploadedOnceAndReleased) {
    NullRenderDevice device;
    VfxSpriteRenderer renderer;
    VfxDrawList draw;
    VfxSpriteBatch fire; fire.texturePath=std::string(VFX::kFireFlipbookPath);
    VfxSpriteBatch smoke; smoke.texturePath=std::string(VFX::kSmokeFlipbookPath);
    draw.batches={fire,smoke};
    const auto before=device.GetTextureCreateAttemptCount();
    renderer.PrepareFrameBatches(device,draw,{});
    EXPECT_EQ(device.GetTextureCreateAttemptCount(),before+2U);
    const auto textures=device.GetLiveTextureDescs();
    ASSERT_EQ(textures.size(),2U);
    for (const auto& texture:textures) {
        EXPECT_EQ(texture.width,VFX::kBuiltinFlipbookSize);
        EXPECT_EQ(texture.height,VFX::kBuiltinFlipbookSize);
        EXPECT_EQ(texture.format,TextureFormat::RGBA8Unorm);
    }
    renderer.PrepareFrameBatches(device,draw,{});
    EXPECT_EQ(device.GetTextureCreateAttemptCount(),before+2U);
    renderer.Destroy(device);
    EXPECT_TRUE(device.GetLiveTextureDescs().empty());
}

TEST(VfxSpriteRendererTest, FacingCameraPlane_AlignsCornersWithCameraRightAndUp) {
    const Math::Vector3 center{1.0F, 2.0F, -3.0F};
    const Math::Vector2 size{2.0F, 4.0F};
    const Math::Vector3 camPos{0.0F, 0.0F, 0.0F};
    const Math::Vector3 camRight{1.0F, 0.0F, 0.0F};
    const Math::Vector3 camUp{0.0F, 1.0F, 0.0F};
    const Math::Vector3 camForward{0.0F, 0.0F, -1.0F};

    const VfxSpriteQuadCorners corners = ExpandVfxSpriteCorners(
        center, size, 0.0F, Math::Vector3{}, 0, 0.0F, Math::Vector3{0.0F, 1.0F, 0.0F},
        camPos, camRight, camUp, camForward);

    EXPECT_NEAR(corners[0].x, 0.0F, kEpsilon);
    EXPECT_NEAR(corners[0].y, 0.0F, kEpsilon);
    EXPECT_NEAR(corners[0].z, -3.0F, kEpsilon);

    EXPECT_NEAR(corners[2].x, 2.0F, kEpsilon);
    EXPECT_NEAR(corners[2].y, 4.0F, kEpsilon);
    EXPECT_NEAR(corners[2].z, -3.0F, kEpsilon);
}

TEST(VfxSpriteRendererTest, FacingSpherical_QuadNormalPointsAtCameraEye) {
    const Math::Vector3 center{3.0F, 1.0F, -4.0F};
    const Math::Vector2 size{1.5F, 1.5F};
    const Math::Vector3 camPos{-2.0F, 4.0F, 2.0F};
    const Math::Vector3 camRight{1.0F, 0.0F, 0.0F};
    const Math::Vector3 camUp{0.0F, 1.0F, 0.0F};
    const Math::Vector3 camForward{0.0F, 0.0F, -1.0F};

    const VfxSpriteQuadCorners corners = ExpandVfxSpriteCorners(
        center, size, 0.0F, Math::Vector3{}, 1, 0.0F, Math::Vector3{0.0F, 1.0F, 0.0F},
        camPos, camRight, camUp, camForward);

    const Math::Vector3 edgeRight = corners[1] - corners[0];
    const Math::Vector3 edgeUp = corners[3] - corners[0];
    const Math::Vector3 quadNormal = Math::Normalize(Math::Cross(edgeRight, edgeUp));
    const Math::Vector3 expectedToCamera = Math::Normalize(camPos - center);

    EXPECT_NEAR(Math::Dot(quadNormal, expectedToCamera), 1.0F, 1.0e-3F);
}

TEST(VfxSpriteRendererTest, FacingVelocityAligned_StretchesAlongVelocityDirection) {
    const Math::Vector3 center{0.0F, 0.0F, -5.0F};
    const Math::Vector2 size{1.0F, 2.0F};
    const Math::Vector3 velocity{0.0F, 10.0F, 0.0F};
    const float stretchScale = 0.25F;
    const Math::Vector3 camPos{0.0F, 0.0F, 0.0F};
    const Math::Vector3 camRight{1.0F, 0.0F, 0.0F};
    const Math::Vector3 camUp{0.0F, 1.0F, 0.0F};
    const Math::Vector3 camForward{0.0F, 0.0F, -1.0F};

    const VfxSpriteQuadCorners corners = ExpandVfxSpriteCorners(
        center, size, 0.0F, velocity, 2, stretchScale, Math::Vector3{0.0F, 1.0F, 0.0F},
        camPos, camRight, camUp, camForward);

    const float width = Math::Length(corners[1] - corners[0]);
    const float height = Math::Length(corners[3] - corners[0]);
    // Height should be base size.y (2.0) + |velocity| (10.0) * stretchScale (0.25) = 4.5.
    EXPECT_NEAR(width, 1.0F, kEpsilon);
    EXPECT_NEAR(height, 4.5F, kEpsilon);
}

TEST(VfxSpriteRendererTest, FacingFixedAxis_LiesInPlaneOrthogonalToAxis) {
    const Math::Vector3 center{0.0F, 0.5F, 0.0F};
    const Math::Vector2 size{2.0F, 2.0F};
    const Math::Vector3 axis{0.0F, 1.0F, 0.0F};

    const VfxSpriteQuadCorners corners = ExpandVfxSpriteCorners(
        center, size, 0.0F, Math::Vector3{}, 3, 0.0F, axis,
        Math::Vector3{0.0F, 5.0F, 5.0F},
        Math::Vector3{1.0F, 0.0F, 0.0F},
        Math::Vector3{0.0F, 1.0F, 0.0F},
        Math::Vector3{0.0F, 0.0F, -1.0F});

    for (const Math::Vector3& corner : corners) {
        EXPECT_NEAR(corner.y, 0.5F, kEpsilon);
    }
}

TEST(VfxSpriteRendererTest, RadixSort_OrdersNegativeAndPositiveDepthsBackToFront) {
    std::vector<float> depths{-0.25F, 14.5F, -12.0F, 0.0F, 3.2F, 100.0F, -0.01F, 3.2F};
    std::vector<VfxSpriteGpuInstance> instances(depths.size());
    for (std::size_t i = 0U; i < depths.size(); ++i) {
        instances[i].posZ = depths[i];
        instances[i].frame = static_cast<float>(i);
    }

    RadixSortVfxSprites(instances, depths);

    ASSERT_EQ(depths.size(), 8U);
    for (std::size_t i = 1U; i < depths.size(); ++i) {
        EXPECT_GE(depths[i - 1U], depths[i]);
        EXPECT_FLOAT_EQ(instances[i].posZ, depths[i]);
    }
    EXPECT_FLOAT_EQ(depths.front(), 100.0F);
    EXPECT_FLOAT_EQ(depths.back(), -12.0F);
}

TEST(VfxSpriteRendererTest, SoftParticleAndCameraFade_MatchDocumentedClampedFormulas) {
    EXPECT_FLOAT_EQ(ComputeVfxSoftParticleFade(10.0F, 9.0F, 0.0F), 1.0F);
    EXPECT_FLOAT_EQ(ComputeVfxSoftParticleFade(10.0F, 10.0F, 2.0F), 0.0F);
    EXPECT_NEAR(ComputeVfxSoftParticleFade(10.0F, 9.0F, 2.0F), 0.5F, kEpsilon);
    EXPECT_FLOAT_EQ(ComputeVfxSoftParticleFade(10.0F, 7.0F, 2.0F), 1.0F);

    EXPECT_FLOAT_EQ(ComputeVfxCameraFade(0.5F, 1.0F, 3.0F), 0.0F);
    EXPECT_NEAR(ComputeVfxCameraFade(2.0F, 1.0F, 3.0F), 0.5F, kEpsilon);
    EXPECT_FLOAT_EQ(ComputeVfxCameraFade(5.0F, 1.0F, 3.0F), 1.0F);
    EXPECT_FLOAT_EQ(ComputeVfxCameraFade(0.2F, 2.0F, 2.0F), 1.0F);
}

TEST(VfxSpriteRendererTest, FlipbookUv_ComputesCellCoordinatesAndSubFrameBlend) {
    // 2 rows x 4 cols = 8 frames (0..7). Frame 5 is row 1, col 1:
    // u in [0.25, 0.50], v in [0.50, 1.00].
    const VfxFlipbookUvSample unblended = ComputeVfxFlipbookUvs(
        Math::Vector2{0.5F, 0.5F}, 5.35F, 2, 4, false);
    EXPECT_EQ(unblended.frame0, 5);
    EXPECT_EQ(unblended.frame1, 5);
    EXPECT_FLOAT_EQ(unblended.blendFactor, 0.0F);
    EXPECT_NEAR(unblended.uv0.x, (1.0F + 0.5F) / 4.0F, kEpsilon);
    EXPECT_NEAR(unblended.uv0.y, (1.0F + 0.5F) / 2.0F, kEpsilon);

    // With frameBlend = true at frame 5.25 -> blends frame 5 (col 1, row 1) and frame 6 (col 2, row 1).
    const VfxFlipbookUvSample blended = ComputeVfxFlipbookUvs(
        Math::Vector2{0.0F, 1.0F}, 5.25F, 2, 4, true);
    EXPECT_EQ(blended.frame0, 5);
    EXPECT_EQ(blended.frame1, 6);
    EXPECT_NEAR(blended.blendFactor, 0.25F, kEpsilon);
    EXPECT_NEAR(blended.uv0.x, 1.0F / 4.0F, kEpsilon);
    EXPECT_NEAR(blended.uv1.x, 2.0F / 4.0F, kEpsilon);
}

TEST(VfxSpriteRendererTest, BudgetCap_TruncatesBeyondOneMillionAndReportsCount) {
    VfxDrawList drawList;
    VfxSpriteBatch batchA;
    batchA.blend = 0;
    batchA.instances.resize(600'000U);
    batchA.sortDepths.resize(600'000U, 5.0F);

    VfxSpriteBatch batchB;
    batchB.blend = 1;
    batchB.instances.resize(500'000U);
    batchB.sortDepths.resize(500'000U, 8.0F);

    drawList.batches.push_back(std::move(batchA));
    drawList.batches.push_back(std::move(batchB));

    const std::size_t truncated = ApplyVfxSpriteBudget(drawList, kMaximumVfxSpriteInstancesPerFrame);
    EXPECT_EQ(truncated, 100'000U);
    EXPECT_EQ(drawList.stats.instancesExtracted, kMaximumVfxSpriteInstancesPerFrame);
    EXPECT_EQ(drawList.stats.instancesTruncated, 100'000U);
    ASSERT_EQ(drawList.batches.size(), 2U);
    EXPECT_EQ(drawList.batches[0].instances.size(), 600'000U);
    EXPECT_EQ(drawList.batches[1].instances.size(), 400'000U);
}

TEST(VfxSpriteRendererTest, BuildGpuParticleSeedConvertsCpuDegreeAnglesToGpuRadians) {
    VFX::VfxEmitterState state;
    state.liveCount = 1U;
    state.posX = {1.0F};
    state.posY = {2.0F};
    state.posZ = {3.0F};
    state.velX = {4.0F};
    state.velY = {5.0F};
    state.velZ = {6.0F};
    state.age = {0.25F};
    state.lifetime = {2.0F};
    state.colR = {0.1F};
    state.colG = {0.2F};
    state.colB = {0.3F};
    state.colA = {0.4F};
    state.sizeX = {0.5F};
    state.sizeY = {0.75F};
    state.rotation = {180.0F};
    state.spin = {90.0F};
    state.id = {7U};
    state.seed = {0x12345678U};

    std::vector<VfxGpuParticleState> particles;
    std::string error;
    ASSERT_TRUE(ParticleRenderBridge::BuildGpuParticleSeed(state, particles, &error)) << error;
    ASSERT_EQ(particles.size(), 1U);
    EXPECT_NEAR(particles[0].rotationRadians, 3.14159265358979323846F, kEpsilon);
    EXPECT_NEAR(particles[0].spinRadiansPerSecond, 1.57079632679489661923F, kEpsilon);
    EXPECT_EQ(particles[0].id, 7U);
    EXPECT_EQ(particles[0].seed, 0x12345678U);
}

TEST(VfxSpriteRendererTest, BuildGpuParticleSeedRejectsIncompleteStateWithoutChangingOutput) {
    VFX::VfxEmitterState state;
    state.liveCount = 1U;
    std::vector<VfxGpuParticleState> particles{VfxGpuParticleState{}};
    std::string error;

    EXPECT_FALSE(ParticleRenderBridge::BuildGpuParticleSeed(state, particles, &error));
    ASSERT_EQ(particles.size(), 1U);
    EXPECT_NE(error.find("incomplete SoA lane"), std::string::npos);
}

TEST(VfxSpriteRendererTest, ExtractVfx_ExtractsLiveParticlesFromWorldIntoBatches) {
    VFX::VfxWorld world;
    const Asset::ParticleSystemAsset sparks =
        VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Sparks);
    const VFX::VfxHandle handle = world.SpawnFromAsset("sparks", sparks, VFX::VfxOwner{});
    ASSERT_TRUE(handle.IsValid());
    world.Tick(1.0F / 60.0F);

    VfxDrawList drawList;
    ParticleRenderBridge::ExtractVfx(
        world, drawList, Math::Vector3{0.0F, 0.0F, 5.0F}, Math::Vector3{0.0F, 0.0F, -1.0F});

    EXPECT_GT(drawList.stats.batchesExtracted, 0U);
    EXPECT_GT(drawList.stats.instancesExtracted, 0U);
    EXPECT_EQ(drawList.stats.instancesTruncated, 0U);
    EXPECT_TRUE(drawList.HasTranslucentBatches());

    VFX::VfxInstance* instance = world.TryGetInstance(handle);
    ASSERT_NE(instance, nullptr);
    ASSERT_TRUE(instance->BeginEmitterSimulationTransfer(0U, VFX::VfxSimulationOwner::Gpu, 901U));

    // A pending transfer has no authoritative CPU or GPU simulator; CPU extraction must be empty.
    ParticleRenderBridge::ExtractVfx(world, drawList);
    EXPECT_EQ(drawList.stats.instancesExtracted, 0U);
    EXPECT_TRUE(drawList.batches.empty());
    EXPECT_TRUE(drawList.ribbonBatches.empty());
    EXPECT_TRUE(drawList.meshBatches.empty());
    EXPECT_TRUE(drawList.lightCandidates.empty());

    ASSERT_TRUE(instance->AbortEmitterSimulationTransfer(0U, 901U));
    ParticleRenderBridge::ExtractVfx(world, drawList);
    EXPECT_GT(drawList.stats.instancesExtracted, 0U);

    ASSERT_TRUE(instance->BeginEmitterSimulationTransfer(0U, VFX::VfxSimulationOwner::Gpu, 902U));
    ASSERT_TRUE(instance->CompleteEmitterSimulationTransfer(0U, 902U, true));
    ParticleRenderBridge::ExtractVfx(world, drawList);
    EXPECT_EQ(drawList.stats.instancesExtracted, 0U);
    EXPECT_TRUE(drawList.batches.empty());
    EXPECT_TRUE(drawList.ribbonBatches.empty());
    EXPECT_TRUE(drawList.meshBatches.empty());
    EXPECT_TRUE(drawList.lightCandidates.empty());
}

TEST(VfxSpriteRendererTest, ExtractVfx_ExtractsMeshParticleTransformsFromWorld) {
    const auto dir = ::AE::Tests::MakeTestCaseDirectory("vfx-mesh-bridge");
    {
        std::ofstream meshFile(dir / "particle.aemodel", std::ios::binary);
        meshFile << "test asset placeholder";
    }

    Asset::ParticleSystemAsset system =
        VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Sparks);
    ASSERT_FALSE(system.emitters.empty());
    system.emitters[0].render.clear();
    auto mesh = Asset::MakeDefaultParticleModule(302U, Asset::ParticleModuleType::MeshRenderer);
    mesh.strings["Mesh"] = "particle.aemodel";
    mesh.ints["Orient"] = 1;
    system.emitters[0].render.push_back(std::move(mesh));

    VFX::VfxWorld world;
    world.SetProjectRoot(dir);
    const VFX::VfxHandle handle = world.SpawnFromAsset("mesh_particles", system, VFX::VfxOwner{});
    ASSERT_TRUE(handle.IsValid());
    world.Tick(0.1F);

    VfxDrawList drawList;
    ParticleRenderBridge::ExtractVfx(
        world, drawList, Math::Vector3{0.0F, 0.0F, 5.0F}, Math::Vector3{0.0F, 0.0F, -1.0F});

    ASSERT_EQ(drawList.meshBatches.size(), 1U);
    EXPECT_EQ(drawList.meshBatches[0].meshPath, (dir / "particle.aemodel").generic_string());
    EXPECT_GT(drawList.meshBatches[0].instances.size(), 0U);
    EXPECT_EQ(drawList.stats.meshBatchesExtracted, 1U);
    EXPECT_EQ(drawList.stats.meshInstancesExtracted, drawList.meshBatches[0].instances.size());
    for (const VfxMeshInstance& instance : drawList.meshBatches[0].instances) {
        EXPECT_TRUE(std::isfinite(instance.sortDepth));
        EXPECT_TRUE(std::isfinite(instance.opacity));
        for (const auto& row : instance.worldMatrix.m) {
            for (const float value : row) {
                EXPECT_TRUE(std::isfinite(value));
            }
        }
    }

    std::filesystem::remove_all(dir);
}

TEST(VfxSpriteRendererTest, ExtractVfx_ExtractsRibbonBatchesOrderedByParticleId) {
    Asset::ParticleSystemAsset sys = VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Sparks);
    ASSERT_FALSE(sys.emitters.empty());
    sys.emitters[0].render.clear();
    auto ribbon = Asset::MakeDefaultParticleModule(301U, Asset::ParticleModuleType::RibbonRenderer);
    ribbon.ints["TrailLength"] = 16;
    sys.emitters[0].render.push_back(std::move(ribbon));

    VFX::VfxWorld world;
    const VFX::VfxHandle handle = world.SpawnFromAsset("ribbon", sys, VFX::VfxOwner{});
    ASSERT_TRUE(handle.IsValid());
    for (int i = 0; i < 4; ++i) {
        world.Tick(1.0F / 60.0F);
    }

    VfxDrawList drawList;
    ParticleRenderBridge::ExtractVfx(
        world, drawList, Math::Vector3{0.0F, 0.0F, 5.0F}, Math::Vector3{0.0F, 0.0F, -1.0F});

    EXPECT_FALSE(drawList.ribbonBatches.empty());
    EXPECT_GE(drawList.ribbonBatches[0].vertices.size(), 6U);
    EXPECT_TRUE(drawList.HasTranslucentBatches());
}

} // namespace
} // namespace AE::Render
