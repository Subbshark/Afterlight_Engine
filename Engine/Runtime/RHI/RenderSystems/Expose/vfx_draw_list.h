// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "buffer_handle.h"
#include "matrix4x4.h"
#include "vector2.h"
#include "vector3.h"

namespace AE::Render {

inline constexpr std::size_t kMaximumVfxSpriteInstancesPerFrame = 1'000'000U;
inline constexpr std::size_t kMaximumVfxMeshInstancesPerFrame = 100'000U;
inline constexpr std::size_t kMaximumVfxLightCandidatesPerFrame = 256U;
inline constexpr std::size_t kMaximumVfxHeatCandidatesPerFrame = 256U;
inline constexpr std::size_t kVfxSpriteVerticesPerQuad = 6U;

/// 48-byte GPU instance record uploaded to `layout(std430, binding = 0)` for instanced sprite drawing.
struct alignas(16) VfxSpriteGpuInstance final {
    float posX = 0.0F;
    float posY = 0.0F;
    float posZ = 0.0F;
    float rotationRad = 0.0F;

    float velX = 0.0F;
    float velY = 0.0F;
    float velZ = 0.0F;
    float frame = 0.0F;

    float sizeX = 1.0F;
    float sizeY = 1.0F;
    float packedColorBits = 0.0F;
    float colorHdrScale = 1.0F;
};
static_assert(sizeof(VfxSpriteGpuInstance) == 48U,
              "VfxSpriteGpuInstance must match GLSL std430 VfxSpriteInstanceData (3 x vec4 = 48 bytes)");

/// CPU-expanded sprite vertex used by the vertex-attribute fallback path (`AE_VFX_VERTEX_FALLBACK`).
struct VfxSpriteFallbackVertex final {
    Math::Vector3 position{};
    Math::Vector2 uv{};
    float red = 1.0F;
    float green = 1.0F;
    float blue = 1.0F;
    float alpha = 1.0F;
    float frame = 0.0F;
    float pad0 = 0.0F;
};

/// Packs linear RGBA color (with separate HDR RGB multiplier) into an `unpackUnorm4x8`-compatible 32-bit word.
[[nodiscard]] inline std::uint32_t PackVfxRgba8Unorm(const float r,
                                                        const float g,
                                                        const float b,
                                                        const float a,
                                                        float* const outHdrScale = nullptr) noexcept {
    const float safeR = std::isfinite(r) ? std::max(0.0F, r) : 0.0F;
    const float safeG = std::isfinite(g) ? std::max(0.0F, g) : 0.0F;
    const float safeB = std::isfinite(b) ? std::max(0.0F, b) : 0.0F;
    const float safeA = std::isfinite(a) ? std::clamp(a, 0.0F, 1.0F) : 0.0F;
    const float maxRgb = std::max({safeR, safeG, safeB, 1.0F});
    if (outHdrScale != nullptr) {
        *outHdrScale = maxRgb;
    }
    const float invScale = 1.0F / maxRgb;
    const auto toByte = [](const float v) noexcept -> std::uint32_t {
        return static_cast<std::uint32_t>(std::clamp(std::lround(v * 255.0F), 0L, 255L));
    };
    const std::uint32_t r8 = toByte(safeR * invScale);
    const std::uint32_t g8 = toByte(safeG * invScale);
    const std::uint32_t b8 = toByte(safeB * invScale);
    const std::uint32_t a8 = toByte(safeA);
    return r8 | (g8 << 8U) | (b8 << 16U) | (a8 << 24U);
}

/// Unpacks a 32-bit `unpackUnorm4x8` word and multiplies RGB by `hdrScale`.
inline void UnpackVfxRgba8Unorm(const std::uint32_t packed,
                                   const float hdrScale,
                                   float& outR,
                                   float& outG,
                                   float& outB,
                                   float& outA) noexcept {
    const float scale = (std::isfinite(hdrScale) ? std::max(0.0F, hdrScale) : 1.0F) / 255.0F;
    outR = static_cast<float>(packed & 0xFFU) * scale;
    outG = static_cast<float>((packed >> 8U) & 0xFFU) * scale;
    outB = static_cast<float>((packed >> 16U) & 0xFFU) * scale;
    outA = static_cast<float>((packed >> 24U) & 0xFFU) / 255.0F;
}

/// Creates a `VfxSpriteGpuInstance` from unpacked particle attributes.
[[nodiscard]] inline VfxSpriteGpuInstance MakeVfxSpriteGpuInstance(
    const Math::Vector3& position,
    const float rotationRadians,
    const Math::Vector3& velocity,
    const float frame,
    const Math::Vector2& size,
    const float r,
    const float g,
    const float b,
    const float a) noexcept {
    float hdrScale = 1.0F;
    const std::uint32_t packed = PackVfxRgba8Unorm(r, g, b, a, &hdrScale);
    VfxSpriteGpuInstance inst{};
    inst.posX = position.x;
    inst.posY = position.y;
    inst.posZ = position.z;
    inst.rotationRad = rotationRadians;
    inst.velX = velocity.x;
    inst.velY = velocity.y;
    inst.velZ = velocity.z;
    inst.frame = frame;
    inst.sizeX = size.x;
    inst.sizeY = size.y;
    inst.packedColorBits = std::bit_cast<float>(packed);
    inst.colorHdrScale = hdrScale;
    return inst;
}

/// Single emitter-renderer batch extracted from `VfxWorld` for `Renderer3D`.
struct VfxSpriteBatch final {
    std::int32_t facing = 0;      ///< 0 CameraPlane, 1 Spherical, 2 Velocity, 3 FixedAxis.
    std::int32_t blend = 0;       ///< 0 Additive, 1 AlphaBlend (Premultiplied), 2 OpaqueCutout.
    std::int32_t rows = 1;
    std::int32_t cols = 1;
    std::int32_t frameBlend = 0;
    std::int32_t lighting = 0; ///< 0 unlit, 1 center scattering, 2 smoke center volume, 3 local volume transport.
    float stretchScale = 0.1F;
    float alphaCutoff = 0.5F;
    float softDistance = 0.0F;
    float cameraFadeNear = 0.0F;
    float cameraFadeFar = 0.0F;
    float volumeDensity = 1.6F;
    float volumeAnisotropy = 0.25F;
    float volumeShadowStrength = 0.85F;
    float emissive = 1.0F;
    Math::Vector3 axis{0.0F, 1.0F, 0.0F};
    std::string texturePath;
    std::string materialPath;
    std::uint64_t attachEntityKey = 0ULL;

    std::vector<VfxSpriteGpuInstance> instances;
    std::vector<float> sortDepths;
};

/// One transparent local refraction volume driven by a live particle.
struct VfxHeatInstance final {
    Math::Vector3 position{};
    float radius=0.45F;
    float intensity=6.0F;
    float turbulence=2.0F;
    float phase=0.0F;
    float opacity=1.0F;
    float softDistance=0.25F;
};

/// One point light emitted by a live VFX particle. The renderer merges these candidates with
/// scene lights before applying the engine-wide fixed light-slot budget.
struct VfxLightInstance final {
    Math::Vector3 position{};
    Math::Vector3 color{1.0F, 1.0F, 1.0F};
    float intensity = 1.0F;
    float range = 2.0F;
};

/// One world-space transform produced for a live VFX mesh particle.
struct VfxMeshInstance final {
    Math::Matrix4x4 worldMatrix{};
    float sortDepth = 0.0F;
    float opacity = 1.0F;
};

/// Single mesh-renderer batch extracted from `VfxWorld`. Asset handles are resolved by Renderer3D.
struct VfxMeshBatch final {
    std::string meshPath;
    std::string materialPath;
    std::uint64_t attachEntityKey = 0ULL;
    std::vector<VfxMeshInstance> instances;
};

/// Single ribbon trail batch extracted from `VfxWorld` for `Renderer3D`.
struct VfxRibbonBatch final {
    std::int32_t blend = 1;       ///< 0 Additive, 1 AlphaBlend, 2 OpaqueCutout.
    float alphaCutoff = 0.5F;
    float softDistance = 0.0F;
    float cameraFadeNear = 0.0F;
    float cameraFadeFar = 0.0F;
    float emissive = 1.0F;
    std::string texturePath;
    std::string materialPath;
    std::uint64_t attachEntityKey = 0ULL;
    std::vector<VfxSpriteFallbackVertex> vertices;
    bool connectedTrail=false; // Arc/beam geometry retains its existing shader.
};

/// Frame-level extraction and rendering statistics for VFX sprite, ribbon, and mesh particles.
struct VfxDrawStats final {
    std::size_t batchesExtracted = 0U;
    std::size_t opaqueBatchesExtracted = 0U;
    std::size_t translucentBatchesExtracted = 0U;
    std::size_t instancesExtracted = 0U;
    std::size_t instancesTruncated = 0U;
    std::size_t ribbonBatchesExtracted = 0U;
    std::size_t ribbonVerticesExtracted = 0U;
    std::size_t meshBatchesExtracted = 0U;
    std::size_t meshInstancesExtracted = 0U;
    std::size_t meshInstancesTruncated = 0U;
    std::size_t lightCandidatesExtracted = 0U;
    std::size_t lightCandidatesTruncated = 0U;
    std::size_t heatCandidatesExtracted = 0U;
    std::size_t heatCandidatesTruncated = 0U;
};

/// Per-frame collection of CPU- and GPU-owned VFX sprite, ribbon, mesh, and light batches.
/// GPU-owned sprite emitter draw item. The particle state and compacted sprite records remain
/// in the emitter's resident SSBOs; only material/facing metadata travels through the draw list.
class VfxGpuSpriteSort;
class VfxGpuSpriteLighting;
class VfxGpuRibbon;

struct VfxGpuSpriteBatch final {
    VfxSpriteBatch appearance;
    BufferHandle spriteInstanceBuffer = kInvalidBufferHandle;
    BufferHandle indirectDrawCommandBuffer = kInvalidBufferHandle;
    std::shared_ptr<void> resourceLease;
    // Current compacted particle state provides stable IDs for view-specific alpha sorting.
    BufferHandle particleBuffer = kInvalidBufferHandle;
    std::shared_ptr<VfxGpuSpriteSort> alphaSort;
    std::shared_ptr<VfxGpuSpriteLighting> lighting;
};

struct VfxGpuRibbonBatch final {
    VfxSpriteBatch appearance;
    BufferHandle particleBuffer=kInvalidBufferHandle,sourceDraw=kInvalidBufferHandle;
    std::shared_ptr<void> resourceLease;
    std::shared_ptr<VfxGpuRibbon> geometry;
    float width=1.F,tileLength=1.F;
    std::uint32_t trailLength=2U;
};
struct VfxDrawList final {
    std::vector<VfxSpriteBatch> batches;
    std::vector<VfxGpuSpriteBatch> gpuSpriteBatches;
    std::vector<VfxGpuRibbonBatch> gpuRibbonBatches;
    std::vector<VfxRibbonBatch> ribbonBatches;
    std::vector<VfxMeshBatch> meshBatches;
    std::vector<VfxLightInstance> lightCandidates;
    std::vector<VfxHeatInstance> heatCandidates;
    VfxDrawStats stats{};

    void Clear() noexcept {
        batches.clear();
        gpuSpriteBatches.clear();
        gpuRibbonBatches.clear();
        ribbonBatches.clear();
        meshBatches.clear();
        lightCandidates.clear();
        heatCandidates.clear();
        stats = VfxDrawStats{};
    }

    [[nodiscard]] bool HasOpaqueBatches() const noexcept {
        return stats.opaqueBatchesExtracted > 0U ||
               std::any_of(gpuSpriteBatches.begin(), gpuSpriteBatches.end(),
                           [](const VfxGpuSpriteBatch& batch) { return batch.appearance.blend == 2; });
    }
    [[nodiscard]] bool HasTranslucentBatches() const noexcept {
        return stats.translucentBatchesExtracted > 0U || stats.ribbonBatchesExtracted > 0U || !gpuRibbonBatches.empty() || !heatCandidates.empty() ||
               std::any_of(gpuSpriteBatches.begin(), gpuSpriteBatches.end(),
                           [](const VfxGpuSpriteBatch& batch) { return batch.appearance.blend != 2; });
    }
};

} // namespace AE::Render
