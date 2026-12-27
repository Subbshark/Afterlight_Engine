// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "vfx_sprite_renderer.h"
#include "vfx_flipbook.h"
#include "vfx_volume_lighting.h"
#include "vfx_gpu_sprite_sort.h"
#include "vfx_gpu_sprite_lighting.h"
#include "vfx_gpu_ribbon.h"
#include "logging_macros.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "built_in_shaders.h"
#include "shader_program_desc.h"

namespace AE::Render {

namespace {

constexpr std::uint32_t kVfxAlbedoTextureSlot = 0U;
constexpr std::uint32_t kVfxSceneDepthTextureSlot = 1U;
constexpr std::uint32_t kVfxInstanceStorageSlot = 0U;

[[nodiscard]] Math::Vector3 SafeNormalizeOr(const Math::Vector3& v,
                                                  const Math::Vector3& fallback) noexcept {
    if (!Math::IsFinite(v) || Math::LengthSquared(v) < 1.0e-8F) {
        return fallback;
    }
    return Math::Normalize(v);
}

/// Maps an IEEE-754 float to a monotonic unsigned 32-bit key suitable for descending (largest-first)
/// radix sorting: flips all bits for negative floats and flips the sign bit for non-negative floats,
/// then bitwise-inverts the ascending key so larger floats sort before smaller floats.
[[nodiscard]] constexpr std::uint32_t FloatToDescendingRadixKey(const float value) noexcept {
    const float safeVal = std::isfinite(value) ? value : 0.0F;
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(safeVal);
    const std::uint32_t mask = (bits & 0x80000000U) != 0U ? 0xFFFFFFFFU : 0x80000000U;
    const std::uint32_t ascendingKey = bits ^ mask;
    return ~ascendingKey;
}

[[nodiscard]] std::vector<VertexAttribute> VfxFallbackVertexLayout() {
    return {
        VertexAttribute{"POSITION", VertexAttributeFormat::Float3,
                           offsetof(VfxSpriteFallbackVertex, position)},
        VertexAttribute{"TEXCOORD", VertexAttributeFormat::Float2,
                           offsetof(VfxSpriteFallbackVertex, uv)},
        VertexAttribute{"COLOR", VertexAttributeFormat::Float4,
                           offsetof(VfxSpriteFallbackVertex, red)},
        VertexAttribute{"TEXCOORD1", VertexAttributeFormat::Float2,
                           offsetof(VfxSpriteFallbackVertex, frame)},
    };
}

[[nodiscard]] std::shared_ptr<Shader::ShaderProgram> CreateVfxProgramVariant(
    Shader::IShaderManager& shaderManager,
    const PipelineBlendMode blendMode,
    const bool depthTest,
    const bool depthWrite,
    const bool translucentDefines,
    const bool vertexFallback,
    const std::string_view debugName,
    const std::string_view graphFragment = {},const bool customVertex=false) {
    Shader::ShaderProgramStagesDesc desc;
    desc.vertexSource.stage = ShaderStage::Vertex;
    desc.vertexSource.virtualFilePath = std::string(Shader::BuiltIn::kVfxSpriteVirtualPath);
    desc.vertexSource.embeddedFallbackSourceCode = std::string(Shader::BuiltIn::kVfxSpriteSource);
    desc.vertexSource.extraDefines.push_back({"VERTEX_SHADER", "1"});
    if (vertexFallback) {
        desc.vertexSource.extraDefines.push_back({"AE_VFX_VERTEX_FALLBACK", "1"});
    }
    desc.vertexSource.debugName = std::string(debugName) + " VS";
    if(customVertex) {
        desc.vertexSource.virtualFilePath="shaders/"+std::string(debugName)+"_vertex.glsl";
        desc.vertexSource.embeddedFallbackSourceCode=std::string(graphFragment);
        desc.vertexSource.hotReloadEnabled=false;
    }

    desc.fragmentSource.stage = ShaderStage::Fragment;
    desc.fragmentSource.virtualFilePath = std::string(Shader::BuiltIn::kVfxSpriteVirtualPath);
    desc.fragmentSource.embeddedFallbackSourceCode = std::string(Shader::BuiltIn::kVfxSpriteSource);
    desc.fragmentSource.extraDefines.push_back({"FRAGMENT_SHADER", "1"});
    if (translucentDefines) {
        desc.fragmentSource.extraDefines.push_back({"AE_VFX_TRANSLUCENT", "1"});
    }
    desc.fragmentSource.debugName = std::string(debugName) + " FS";
    if (!graphFragment.empty()) {
        desc.fragmentSource.virtualFilePath="shaders/"+std::string(debugName)+".glsl";
        desc.fragmentSource.embeddedFallbackSourceCode=std::string(graphFragment);
        desc.fragmentSource.hotReloadEnabled=false;
    }


    if (vertexFallback) {
        desc.vertexLayout = VfxFallbackVertexLayout();
        desc.vertexStride = static_cast<std::uint32_t>(sizeof(VfxSpriteFallbackVertex));
    }
    desc.blendMode = blendMode;
    desc.cullMode = CullMode::None;
    desc.depthTestEnabled = depthTest;
    desc.depthWriteEnabled = depthWrite;
    desc.depthCompare = DepthCompare::LessOrEqual;
    desc.debugName = std::string(debugName);
    return shaderManager.CreateProgramFromStages(desc);
}

} // namespace

VfxSpriteQuadCorners ExpandVfxSpriteCorners(
    const Math::Vector3& center,
    const Math::Vector2& size,
    const float rotationRadians,
    const Math::Vector3& velocity,
    const std::int32_t facingMode,
    const float stretchScale,
    const Math::Vector3& facingAxis,
    const Math::Vector3& cameraPosition,
    const Math::Vector3& cameraRight,
    const Math::Vector3& cameraUp,
    const Math::Vector3& cameraForward) noexcept {
    const Math::Vector3 safeRight = SafeNormalizeOr(cameraRight, Math::Vector3{1.0F, 0.0F, 0.0F});
    const Math::Vector3 safeUp = SafeNormalizeOr(cameraUp, Math::Vector3{0.0F, 1.0F, 0.0F});
    const Math::Vector3 safeForward = SafeNormalizeOr(cameraForward, Math::Vector3{0.0F, 0.0F, -1.0F});

    Math::Vector3 basisRight = safeRight;
    Math::Vector3 basisUp = safeUp;
    Math::Vector2 effectiveSize{
        std::isfinite(size.x) ? std::max(0.0F, size.x) : 0.0F,
        std::isfinite(size.y) ? std::max(0.0F, size.y) : 0.0F,
    };

    if (facingMode == 1) {
        const Math::Vector3 toCamera = cameraPosition - center;
        const Math::Vector3 forwardDir = SafeNormalizeOr(toCamera, -safeForward);
        const Math::Vector3 refUp =
            std::fabs(forwardDir.y) < 0.99F ? Math::Vector3{0.0F, 1.0F, 0.0F}
                                            : Math::Vector3{1.0F, 0.0F, 0.0F};
        basisRight = SafeNormalizeOr(Math::Cross(refUp, forwardDir), safeRight);
        basisUp = SafeNormalizeOr(Math::Cross(forwardDir, basisRight), safeUp);
    } else if (facingMode == 2) {
        const float speed = Math::IsFinite(velocity) ? Math::Length(velocity) : 0.0F;
        const Math::Vector3 velDir = speed > 1.0e-5F ? (velocity * (1.0F / speed)) : safeUp;
        const Math::Vector3 viewDir = SafeNormalizeOr(cameraPosition - center, -safeForward);
        const Math::Vector3 side = Math::Cross(viewDir, velDir);
        basisRight = SafeNormalizeOr(side, safeRight);
        basisUp = velDir;
        const float safeStretch = std::isfinite(stretchScale) ? std::max(0.0F, stretchScale) : 0.0F;
        effectiveSize.y += speed * safeStretch;
    } else if (facingMode == 3) {
        const Math::Vector3 normalAxis = SafeNormalizeOr(facingAxis, Math::Vector3{0.0F, 1.0F, 0.0F});
        const Math::Vector3 refUp =
            std::fabs(normalAxis.y) < 0.99F ? Math::Vector3{0.0F, 1.0F, 0.0F}
                                            : Math::Vector3{0.0F, 0.0F, 1.0F};
        basisRight = SafeNormalizeOr(Math::Cross(refUp, normalAxis), Math::Vector3{1.0F, 0.0F, 0.0F});
        basisUp = SafeNormalizeOr(Math::Cross(normalAxis, basisRight), Math::Vector3{0.0F, 0.0F, 1.0F});
    }

    const float angle = std::isfinite(rotationRadians) ? rotationRadians : 0.0F;
    const float cosA = std::cos(angle);
    const float sinA = std::sin(angle);

    constexpr std::array<Math::Vector2, 4U> kUnitCorners{{
        {-0.5F, -0.5F},
        { 0.5F, -0.5F},
        { 0.5F,  0.5F},
        {-0.5F,  0.5F},
    }};

    VfxSpriteQuadCorners out{};
    for (std::size_t i = 0U; i < 4U; ++i) {
        const float lx = kUnitCorners[i].x * effectiveSize.x;
        const float ly = kUnitCorners[i].y * effectiveSize.y;
        const float rx = lx * cosA - ly * sinA;
        const float ry = lx * sinA + ly * cosA;
        out[i] = center + basisRight * rx + basisUp * ry;
    }
    return out;
}

void RadixSortVfxSprites(std::vector<VfxSpriteGpuInstance>& instances,
                            std::vector<float>& depths) {
    const std::size_t count = std::min(instances.size(), depths.size());
    if (count <= 1U) {
        return;
    }

    static thread_local std::vector<std::uint32_t> indices;
    static thread_local std::vector<std::uint32_t> keys;
    static thread_local std::vector<std::uint32_t> scratchIndices;
    static thread_local std::vector<std::uint32_t> scratchKeys;
    static thread_local std::vector<VfxSpriteGpuInstance> sortedInstances;
    static thread_local std::vector<float> sortedDepths;

    indices.resize(count);
    keys.resize(count);
    for (std::size_t i = 0U; i < count; ++i) {
        indices[i] = static_cast<std::uint32_t>(i);
        keys[i] = FloatToDescendingRadixKey(depths[i]);
    }

    scratchIndices.resize(count);
    scratchKeys.resize(count);

    for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
        std::array<std::size_t, 256U> histogram{};
        for (std::size_t i = 0U; i < count; ++i) {
            const std::uint32_t bucket = (keys[i] >> shift) & 0xFFU;
            ++histogram[bucket];
        }

        std::size_t prefix = 0U;
        for (std::size_t bucket = 0U; bucket < 256U; ++bucket) {
            const std::size_t bucketCount = histogram[bucket];
            histogram[bucket] = prefix;
            prefix += bucketCount;
        }

        for (std::size_t i = 0U; i < count; ++i) {
            const std::uint32_t bucket = (keys[i] >> shift) & 0xFFU;
            const std::size_t dst = histogram[bucket]++;
            scratchKeys[dst] = keys[i];
            scratchIndices[dst] = indices[i];
        }

        keys.swap(scratchKeys);
        indices.swap(scratchIndices);
    }

    sortedInstances.resize(count);
    sortedDepths.resize(count);
    for (std::size_t i = 0U; i < count; ++i) {
        const std::size_t src = indices[i];
        sortedInstances[i] = instances[src];
        sortedDepths[i] = depths[src];
    }
    instances.swap(sortedInstances);
    depths.swap(sortedDepths);
}

float ComputeVfxSoftParticleFade(const float sceneLinearDepth,
                                    const float particleLinearDepth,
                                    const float softDistance) noexcept {
    if (!std::isfinite(softDistance) || softDistance <= 0.0F) {
        return 1.0F;
    }
    if (!std::isfinite(sceneLinearDepth) || !std::isfinite(particleLinearDepth)) {
        return 1.0F;
    }
    return std::clamp((sceneLinearDepth - particleLinearDepth) / std::max(softDistance, 1.0e-5F), 0.0F, 1.0F);
}

float ComputeVfxCameraFade(const float distanceToCamera,
                              const float nearDist,
                              const float farDist) noexcept {
    if (!std::isfinite(nearDist) || !std::isfinite(farDist) || farDist <= nearDist || farDist <= 0.0F) {
        return 1.0F;
    }
    if (!std::isfinite(distanceToCamera)) {
        return 1.0F;
    }
    return std::clamp((distanceToCamera - nearDist) / std::max(farDist - nearDist, 1.0e-5F), 0.0F, 1.0F);
}

VfxFlipbookUvSample ComputeVfxFlipbookUvs(const Math::Vector2& cornerUv,
                                                const float frame,
                                                const std::int32_t rows,
                                                const std::int32_t cols,
                                                const bool frameBlend) noexcept {
    const std::int32_t safeRows = std::max(rows, 1);
    const std::int32_t safeCols = std::max(cols, 1);
    const std::int32_t totalFrames = safeRows * safeCols;
    const float safeFrame = std::isfinite(frame)
        ? std::clamp(frame, 0.0F, static_cast<float>( std::max(totalFrames - 1, 0)))
        : 0.0F;
    const std::int32_t frame0 =
        std::clamp(static_cast<std::int32_t>(std::floor(safeFrame)), 0, std::max(totalFrames - 1, 0));
    const std::int32_t frame1 = frameBlend ? std::min(frame0 + 1, std::max(totalFrames - 1, 0)) : frame0;
    const float blendFactor = (frameBlend && totalFrames > 1) ? (safeFrame - std::floor(safeFrame)) : 0.0F;

    const float uClamped = std::isfinite(cornerUv.x) ? std::clamp(cornerUv.x, 0.0F, 1.0F) : 0.0F;
    const float vClamped = std::isfinite(cornerUv.y) ? std::clamp(cornerUv.y, 0.0F, 1.0F) : 0.0F;
    const float invCols = 1.0F / static_cast<float>(safeCols);
    const float invRows = 1.0F / static_cast<float>(safeRows);

    const auto cellUv = [&](const std::int32_t f) noexcept -> Math::Vector2 {
        const std::int32_t col = f % safeCols;
        const std::int32_t row = f / safeCols;
        return Math::Vector2{
            (static_cast<float>(col) + uClamped) * invCols,
            (static_cast<float>(row) + vClamped) * invRows,
        };
    };

    VfxFlipbookUvSample out{};
    out.uv0 = cellUv(frame0);
    out.uv1 = cellUv(frame1);
    out.frame0 = frame0;
    out.frame1 = frame1;
    out.blendFactor = std::clamp(blendFactor, 0.0F, 1.0F);
    return out;
}

std::size_t ApplyVfxSpriteBudget(VfxDrawList& drawList, const std::size_t maxInstances) noexcept {
    std::size_t keptTotal = 0U;
    std::size_t newlyTruncated = 0U;
    std::size_t opaqueCount = 0U;
    std::size_t translucentCount = 0U;

    for (auto it = drawList.batches.begin(); it != drawList.batches.end();) {
        const std::size_t batchSize = it->instances.size();
        const std::size_t remaining = keptTotal < maxInstances ? (maxInstances - keptTotal) : 0U;
        if (remaining == 0U) {
            newlyTruncated += batchSize;
            it = drawList.batches.erase(it);
            continue;
        }
        if (batchSize > remaining) {
            newlyTruncated += (batchSize - remaining);
            it->instances.resize(remaining);
            if (it->sortDepths.size() > remaining) {
                it->sortDepths.resize(remaining);
            }
        }
        keptTotal += it->instances.size();
        if (it->blend == 2) {
            ++opaqueCount;
        } else {
            ++translucentCount;
        }
        ++it;
    }

    drawList.stats.batchesExtracted = drawList.batches.size();
    drawList.stats.opaqueBatchesExtracted = opaqueCount;
    drawList.stats.translucentBatchesExtracted = translucentCount;
    drawList.stats.instancesExtracted = keptTotal;
    drawList.stats.instancesTruncated += newlyTruncated;
    return newlyTruncated;
}

void VfxSpriteRenderer::Initialize(IRenderDevice& renderDevice,
                                         Shader::IShaderManager& shaderManager) {
    m_shaderManager=&shaderManager;
    if (renderDevice.GetCapabilities().storageBuffers != RenderFeatureSupport::Unsupported) {
        m_opaqueSsboProgram = CreateVfxProgramVariant(
            shaderManager, PipelineBlendMode::Opaque, true, true, false, false, "VfxSpriteOpaqueSSBO");
        m_alphaSsboProgram = CreateVfxProgramVariant(
            shaderManager, PipelineBlendMode::PremultipliedAlpha, false, false, true, false, "VfxSpriteAlphaSSBO");
        m_additiveSsboProgram = CreateVfxProgramVariant(
            shaderManager, PipelineBlendMode::Additive, false, false, true, false, "VfxSpriteAdditiveSSBO");
    }

    m_opaqueFallbackProgram = CreateVfxProgramVariant(
        shaderManager, PipelineBlendMode::Opaque, true, true, false, true, "VfxSpriteOpaqueFallback");
    m_alphaFallbackProgram = CreateVfxProgramVariant(
        shaderManager, PipelineBlendMode::PremultipliedAlpha, false, false, true, true, "VfxSpriteAlphaFallback");
    m_additiveFallbackProgram = CreateVfxProgramVariant(
        shaderManager, PipelineBlendMode::Additive, false, false, true, true, "VfxSpriteAdditiveFallback");

    if (m_dummyVertexBuffer == kInvalidBufferHandle) {
        const std::array<float, 6U> dummyZeros{};
        m_dummyVertexBuffer = renderDevice.CreateBuffer(
            BufferDesc{sizeof(dummyZeros), BufferUsage::Vertex},
            std::as_bytes(std::span<const float>(dummyZeros)));
    }
    if (m_quadIndexBuffer == kInvalidBufferHandle) {
        const std::array<std::uint32_t, 6U> quadIndices{{0U, 1U, 2U, 3U, 4U, 5U}};
        m_quadIndexBuffer = renderDevice.CreateBuffer(
            BufferDesc{sizeof(quadIndices), BufferUsage::Index},
            std::as_bytes(std::span<const std::uint32_t>(quadIndices)));
    }

    if (m_albedoSampler == kInvalidSamplerHandle) {
        SamplerDesc albedoDesc;
        albedoDesc.magFilter = SamplerFilter::Linear;
        albedoDesc.minFilter = SamplerFilter::Linear;
        albedoDesc.mipMode = SamplerMipMode::None;
        albedoDesc.wrapU = SamplerWrap::ClampToEdge;
        albedoDesc.wrapV = SamplerWrap::ClampToEdge;
        albedoDesc.wrapW = SamplerWrap::ClampToEdge;
        albedoDesc.maxAnisotropy = 1.0F;
        m_albedoSampler = renderDevice.CreateSampler(albedoDesc);
    }

    if (m_depthSampler == kInvalidSamplerHandle) {
        SamplerDesc depthDesc;
        depthDesc.magFilter = SamplerFilter::Point;
        depthDesc.minFilter = SamplerFilter::Point;
        depthDesc.mipMode = SamplerMipMode::None;
        depthDesc.wrapU = SamplerWrap::ClampToEdge;
        depthDesc.wrapV = SamplerWrap::ClampToEdge;
        depthDesc.wrapW = SamplerWrap::ClampToEdge;
        m_depthSampler = renderDevice.CreateSampler(depthDesc);
    }
}

void VfxSpriteRenderer::Destroy(IRenderDevice& renderDevice) noexcept {
    for (auto& texture : m_builtinGasTextures) {
        if (texture != kInvalidTextureHandle) renderDevice.DestroyTexture(texture);
        texture = kInvalidTextureHandle;
    }
    m_builtinGasAttempted.fill(false);
    if (m_albedoSampler != kInvalidSamplerHandle) {
        renderDevice.DestroySampler(m_albedoSampler);
        m_albedoSampler = kInvalidSamplerHandle;
    }
    if (m_depthSampler != kInvalidSamplerHandle) {
        renderDevice.DestroySampler(m_depthSampler);
        m_depthSampler = kInvalidSamplerHandle;
    }

    if (m_instanceStorageBuffer != kInvalidBufferHandle) {
        renderDevice.DestroyBuffer(m_instanceStorageBuffer);
        m_instanceStorageBuffer = kInvalidBufferHandle;
    }
    m_instanceStorageCapacity = 0U;
    if(m_volumeStorageBuffer!=kInvalidBufferHandle)renderDevice.DestroyBuffer(m_volumeStorageBuffer);
    m_volumeStorageBuffer=kInvalidBufferHandle; m_volumeStorageCapacity=0U; m_volumeUploadReady=false;
    m_stagingVolumeFractions.clear();

    if (m_dummyVertexBuffer != kInvalidBufferHandle) {
        renderDevice.DestroyBuffer(m_dummyVertexBuffer);
        m_dummyVertexBuffer = kInvalidBufferHandle;
    }
    if (m_quadIndexBuffer != kInvalidBufferHandle) {
        renderDevice.DestroyBuffer(m_quadIndexBuffer);
        m_quadIndexBuffer = kInvalidBufferHandle;
    }
    if (m_indirectDrawBuffer != kInvalidBufferHandle) {
        renderDevice.DestroyBuffer(m_indirectDrawBuffer);
        m_indirectDrawBuffer = kInvalidBufferHandle;
    }
    m_indirectDrawCapacity = 0U;

    if (m_fallbackVertexBuffer != kInvalidBufferHandle) {
        renderDevice.DestroyBuffer(m_fallbackVertexBuffer);
        m_fallbackVertexBuffer = kInvalidBufferHandle;
    }
    m_fallbackVertexCapacity = 0U;

    if (m_ribbonVertexBuffer != kInvalidBufferHandle) {
        renderDevice.DestroyBuffer(m_ribbonVertexBuffer);
        m_ribbonVertexBuffer = kInvalidBufferHandle;
    }
    m_ribbonVertexCapacity = 0U;

    m_graphPrograms.clear();
    m_shaderManager=nullptr;
    m_graphDrawCalls=0;
    m_graphFrame=0;
    m_opaqueSsboProgram.reset();
    m_alphaSsboProgram.reset();
    m_additiveSsboProgram.reset();
    m_opaqueFallbackProgram.reset();
    m_alphaFallbackProgram.reset();
    m_additiveFallbackProgram.reset();

    m_preparedBatches.clear();
    m_preparedVolumeKeys.clear();
    m_preparedGpuBatches.clear();
    m_preparedGpuRibbons.clear();
    m_preparedRibbons.clear();
    m_opaqueRanges.clear();
    m_translucentRanges.clear();
    m_ribbonRanges.clear();
    m_stagingInstances.clear();
    m_stagingFallbackVertices.clear();
    m_stagingRibbonVertices.clear();
    m_stagingIndirectCommands.clear();
    m_ssboUploadReady = false;
    m_indirectUploadReady = false;
    m_fallbackUploadReady = false;
    m_ribbonUploadReady = false;
}

bool VfxSpriteRenderer::AreOpaqueProgramsReady() const noexcept {
    return (m_opaqueSsboProgram != nullptr && m_opaqueSsboProgram->IsValid()) ||
           (m_opaqueFallbackProgram != nullptr && m_opaqueFallbackProgram->IsValid());
}

bool VfxSpriteRenderer::AreTranslucentProgramsReady() const noexcept {
    const bool ssboReady = m_alphaSsboProgram != nullptr && m_alphaSsboProgram->IsValid() &&
                           m_additiveSsboProgram != nullptr && m_additiveSsboProgram->IsValid();
    const bool fallbackReady = m_alphaFallbackProgram != nullptr && m_alphaFallbackProgram->IsValid() &&
                               m_additiveFallbackProgram != nullptr && m_additiveFallbackProgram->IsValid();
    return ssboReady || fallbackReady;
}

bool VfxSpriteRenderer::EnsureStorageBufferCapacity(IRenderDevice& renderDevice,
                                                          const std::size_t instanceCount) {
    if (instanceCount == 0U) {
        return true;
    }
    if (m_instanceStorageBuffer != kInvalidBufferHandle && m_instanceStorageCapacity >= instanceCount) {
        return true;
    }
    std::size_t newCapacity = std::max<std::size_t>(256U, m_instanceStorageCapacity);
    while (newCapacity < instanceCount) {
        newCapacity = std::min(newCapacity * 2U, kMaximumVfxSpriteInstancesPerFrame);
        if (newCapacity < instanceCount) {
            newCapacity = instanceCount;
            break;
        }
    }
    if (m_instanceStorageBuffer != kInvalidBufferHandle) {
        renderDevice.DestroyBuffer(m_instanceStorageBuffer);
        m_instanceStorageBuffer = kInvalidBufferHandle;
        m_instanceStorageCapacity = 0U;
    }
    m_instanceStorageBuffer = renderDevice.CreateBuffer(
        BufferDesc{newCapacity * sizeof(VfxSpriteGpuInstance), BufferUsage::Storage,
                   BufferMemory::Auto, BufferUpdateFrequency::Dynamic});
    if (m_instanceStorageBuffer == kInvalidBufferHandle) {
        return false;
    }
    m_instanceStorageCapacity = newCapacity;
    return true;
}

bool VfxSpriteRenderer::EnsureFallbackBufferCapacity(IRenderDevice& renderDevice,
                                                           const std::size_t vertexCount) {
    if (vertexCount == 0U) {
        return true;
    }
    if (m_fallbackVertexBuffer != kInvalidBufferHandle && m_fallbackVertexCapacity >= vertexCount) {
        return true;
    }
    std::size_t newCapacity = std::max<std::size_t>(1536U, m_fallbackVertexCapacity);
    while (newCapacity < vertexCount) {
        newCapacity *= 2U;
    }
    if (m_fallbackVertexBuffer != kInvalidBufferHandle) {
        renderDevice.DestroyBuffer(m_fallbackVertexBuffer);
        m_fallbackVertexBuffer = kInvalidBufferHandle;
        m_fallbackVertexCapacity = 0U;
    }
    m_fallbackVertexBuffer = renderDevice.CreateBuffer(
        BufferDesc{newCapacity * sizeof(VfxSpriteFallbackVertex), BufferUsage::Vertex,
                   BufferMemory::Auto, BufferUpdateFrequency::Dynamic});
    if (m_fallbackVertexBuffer == kInvalidBufferHandle) {
        return false;
    }
    m_fallbackVertexCapacity = newCapacity;
    return true;
}

bool VfxSpriteRenderer::EnsureRibbonBufferCapacity(IRenderDevice& renderDevice,
                                                          const std::size_t vertexCount) {
    if (vertexCount == 0U) {
        return true;
    }
    if (m_ribbonVertexBuffer != kInvalidBufferHandle && m_ribbonVertexCapacity >= vertexCount) {
        return true;
    }
    std::size_t newCapacity = std::max<std::size_t>(512U, m_ribbonVertexCapacity);
    while (newCapacity < vertexCount) {
        newCapacity *= 2U;
    }
    if (m_ribbonVertexBuffer != kInvalidBufferHandle) {
        renderDevice.DestroyBuffer(m_ribbonVertexBuffer);
        m_ribbonVertexBuffer = kInvalidBufferHandle;
        m_ribbonVertexCapacity = 0U;
    }
    m_ribbonVertexBuffer = renderDevice.CreateBuffer(
        BufferDesc{newCapacity * sizeof(VfxSpriteFallbackVertex), BufferUsage::Vertex,
                   BufferMemory::Auto, BufferUpdateFrequency::Dynamic});
    if (m_ribbonVertexBuffer == kInvalidBufferHandle) {
        return false;
    }
    m_ribbonVertexCapacity = newCapacity;
    return true;
}

bool VfxSpriteRenderer::EnsureIndirectBufferCapacity(IRenderDevice& renderDevice,
                                                            const std::size_t commandCount) {
    if (commandCount == 0U) {
        return true;
    }
    if (m_indirectDrawBuffer != kInvalidBufferHandle && m_indirectDrawCapacity >= commandCount) {
        return true;
    }
    std::size_t newCapacity = std::max<std::size_t>(16U, m_indirectDrawCapacity);
    while (newCapacity < commandCount) {
        newCapacity *= 2U;
    }
    if (m_indirectDrawBuffer != kInvalidBufferHandle) {
        renderDevice.DestroyBuffer(m_indirectDrawBuffer);
        m_indirectDrawBuffer = kInvalidBufferHandle;
        m_indirectDrawCapacity = 0U;
    }
    m_indirectDrawBuffer = renderDevice.CreateBuffer(
        BufferDesc{newCapacity * sizeof(DrawIndexedIndirectCommand), BufferUsage::IndirectStorage,
                   BufferMemory::Auto, BufferUpdateFrequency::Dynamic});
    if (m_indirectDrawBuffer == kInvalidBufferHandle) {
        return false;
    }
    m_indirectDrawCapacity = newCapacity;
    return true;
}

namespace {
[[nodiscard]] VfxSpriteFrameContext SelectBatchScatteringLights(
    std::span<const VfxSpriteGpuInstance> instances, const VfxSpriteFrameContext& input) noexcept {
    auto output = input;
    output.scatteringLightCount = 0U;
    bool haveBounds = false;
    Math::Vector3 lo{}, hi{};
    for (const auto& particle : instances) {
        const Math::Vector3 pos{particle.posX,particle.posY,particle.posZ};
        if (!Math::IsFinite(pos) || (std::bit_cast<std::uint32_t>(particle.packedColorBits) >> 24U) == 0U) continue;
        if (!haveBounds) { lo = hi = pos; haveBounds = true; }
        else {
            lo={std::min(lo.x,pos.x),std::min(lo.y,pos.y),std::min(lo.z,pos.z)};
            hi={std::max(hi.x,pos.x),std::max(hi.y,pos.y),std::max(hi.z,pos.z)};
        }
    }
    if (!haveBounds) return output;
    const auto center = lo + (hi-lo)*0.5F;
    const float boundsRadius = Math::Length(hi-lo)*0.5F;
    std::array<float,16> scores{};
    const auto budget = std::min<std::size_t>(input.scatteringLightBudget,4U);
    for (std::size_t i=0; i<std::min(input.scatteringLightCount,input.scatteringLights.size()); ++i) {
        const auto& light=input.scatteringLights[i];
        if (!Math::IsFinite(light.color) || !std::isfinite(light.intensity) || !(light.intensity>0.0F)) continue;
        float score = std::min(light.intensity,32.0F) *
                      std::max({0.0F,light.color.x,light.color.y,light.color.z});
        if (!light.directional) {
            if (!Math::IsFinite(light.position) || !std::isfinite(light.range) || !(light.range>0.0F)) continue;
            const auto p=light.position;
            const Math::Vector3 nearest{std::clamp(p.x,lo.x,hi.x),std::clamp(p.y,lo.y,hi.y),std::clamp(p.z,lo.z,hi.z)};
            const float d2 = Math::LengthSquared(p-nearest);
            if (!std::isfinite(d2) || d2>=light.range*light.range) continue;
            const float fade = 1.0F-d2/(light.range*light.range);
            score *= fade*fade/(1.0F+d2);
            // Conservative cone test using the batch bounding sphere; do not discard a
            // light merely because the center is outside its cone.
            const auto delta=center-p;
            const float distance=Math::Length(delta);
            if (light.coneCos > -1.0F && distance>boundsRadius && distance>1.0e-5F) {
                const float cosCenter=std::clamp(Math::Dot(delta*(1.0F/distance),
                    SafeNormalizeOr(light.direction,{0.0F,-1.0F,0.0F})),-1.0F,1.0F);
                const float sinRadius=std::clamp(boundsRadius/distance,0.0F,1.0F);
                const float cosRadius=std::sqrt(std::max(0.0F,1.0F-sinRadius*sinRadius));
                const float maxCos=cosCenter>=cosRadius ? 1.0F :
                    cosCenter*cosRadius+std::sqrt(std::max(0.0F,1.0F-cosCenter*cosCenter))*sinRadius;
                score*=std::clamp((maxCos-light.coneCos)/std::max(0.001F,1.0F-light.coneCos),0.0F,1.0F);
            }
        }
        if (!(score>0.0F) || !std::isfinite(score)) continue;
        // Stable bounded top-K insertion. Equal scores preserve the active-list order.
        std::size_t slot=0U;
        while (slot<output.scatteringLightCount) {
            const bool existingDirectional=output.scatteringLights[slot].directional;
            // Keep a stable directional key first. Do not let a changing point-light
            // intensity or moving batch bounds replace the illumination of the whole plume.
            if (slot == 0U && existingDirectional != light.directional) {
                if (existingDirectional) { ++slot; continue; }
                break;
            }
            if (scores[slot] < score) break;
            ++slot;
        }
        if (slot>=budget) continue;
        const auto end=std::min(output.scatteringLightCount,budget-1U);
        for (std::size_t j=end;j>slot;--j) {
            scores[j]=scores[j-1U];
            output.scatteringLights[j]=output.scatteringLights[j-1U];
        }
        scores[slot]=score;
        output.scatteringLights[slot]=light;
        output.scatteringLightCount=std::min(output.scatteringLightCount+1U,budget);
    }
    return output;
}

void ApplyScattering(VfxSpriteGpuInstance& instance, const VfxSpriteFrameContext& context,
                     float transmission, std::size_t shadowLight, std::array<float,4>* keyFraction=nullptr) noexcept {
    const Math::Vector3 position{instance.posX, instance.posY, instance.posZ};
    Math::Vector3 illumination = Math::IsFinite(context.scatteringAmbient)
        ? context.scatteringAmbient : Math::Vector3{0.12F,0.12F,0.12F};
    Math::Vector3 keyContribution{};
    const auto view = SafeNormalizeOr(context.cameraPosition - position, {0.0F,0.0F,1.0F});
    const auto count = std::min({context.scatteringLightCount, context.scatteringLightBudget, context.scatteringLights.size()});
    for (std::size_t i = 0; i < count; ++i) {
        const auto& light = context.scatteringLights[i];
        if (!Math::IsFinite(light.color) || !std::isfinite(light.intensity) || light.intensity <= 0.0F) continue;
        Math::Vector3 toward = -light.direction;
        float attenuation = 1.0F;
        if (!light.directional) {
            if (!(light.range > 0.0F) || !Math::IsFinite(light.position)) continue;
            const auto delta = light.position - position;
            const float distanceSq = Math::LengthSquared(delta);
            if (!std::isfinite(distanceSq) || distanceSq >= light.range*light.range) continue;
            toward = SafeNormalizeOr(delta, {0.0F,1.0F,0.0F});
            const float fade = 1.0F - distanceSq / (light.range*light.range);
            attenuation = fade*fade / (1.0F + distanceSq);
            if (light.coneCos > -1.0F) {
                const float cone = Math::Dot(-toward, SafeNormalizeOr(light.direction,{0.0F,-1.0F,0.0F}));
                attenuation *= std::clamp((cone-light.coneCos)/std::max(0.001F,1.0F-light.coneCos),0.0F,1.0F);
            }
        } else {
            toward = SafeNormalizeOr(toward, {0.0F,1.0F,0.0F});
        }
        // Soft forward/back scattering rather than a hard billboard surface normal.
        const float phase = 0.5F + 0.5F * std::max(0.0F, Math::Dot(view, toward));
        const auto contribution=light.color * (std::min(light.intensity,32.0F) * attenuation * phase *
                                      (i == shadowLight ? transmission : 1.0F));
        illumination += contribution;
        if(i==0U)keyContribution=contribution;
    }
    if(keyFraction) {
        const auto fill=illumination-keyContribution;
        *keyFraction={VfxVolumeKeyFraction(fill.x,keyContribution.x),VfxVolumeKeyFraction(fill.y,keyContribution.y),
            VfxVolumeKeyFraction(fill.z,keyContribution.z),0.F};
    }
    float r,g,b,a;
    UnpackVfxRgba8Unorm(std::bit_cast<std::uint32_t>(instance.packedColorBits), instance.colorHdrScale, r,g,b,a);
    const auto bounded = [](float x) { return std::clamp(x,0.03F,4.0F); };
    instance.packedColorBits = std::bit_cast<float>(PackVfxRgba8Unorm(
        r*bounded(illumination.x),g*bounded(illumination.y),b*bounded(illumination.z),a,&instance.colorHdrScale));
}

} // namespace

void ApplyVfxScatteringLighting(VfxSpriteGpuInstance& instance, const VfxSpriteFrameContext& context) noexcept {
    ApplyScattering(instance, context, 1.0F, context.scatteringLights.size());
}

void ApplyVfxSmokeLighting(std::span<VfxSpriteGpuInstance> instances, const VfxSpriteFrameContext& frameContext,
    std::span<std::array<float,4>> keyFractions) {
    const bool capture=keyFractions.size()==instances.size();
    const auto fraction=[&](const VfxSpriteGpuInstance& p)->std::array<float,4>* {
        return capture?&keyFractions[static_cast<std::size_t>(&p-instances.data())]:nullptr;
    };
    const auto context = SelectBatchScatteringLights(instances,frameContext);
    const auto center = [](const VfxSpriteGpuInstance& p) { return Math::Vector3{p.posX,p.posY,p.posZ}; };
    const auto opacity = [](const VfxSpriteGpuInstance& p) {
        return static_cast<float>(std::bit_cast<std::uint32_t>(p.packedColorBits) >> 24U) / 255.0F;
    };
    const auto fallback = [&] {
        for (auto& p : instances) ApplyScattering(p,context,1.F,0U,fraction(p));
    };
    if (instances.size() < 2U || context.scatteringLightCount == 0U) {
        fallback();
        return;
    }
    // One dominant selected scene light, never an unbounded traversal of scene lights.
    const auto& key = context.scatteringLights[0];
    if (!Math::IsFinite(key.color) || !(key.intensity > 0.0F) ||
        (!key.directional && (!Math::IsFinite(key.position) || !(key.range > 0.0F)))) {
        fallback();
        return;
    }
    const auto resolution = std::clamp(context.smokeGridResolution, 4U, 16U);
    const auto steps = std::clamp(context.smokeRaySteps, 1U, 8U);
    Math::Vector3 low{}, high{};
    bool haveBounds = false;
    for (const auto& p : instances) {
        const auto pos = center(p);
        if (!Math::IsFinite(pos) || opacity(p) <= 0.0F) continue;
        if (!haveBounds) { low = high = pos; haveBounds = true; }
        else {
            low = {std::min(low.x,pos.x),std::min(low.y,pos.y),std::min(low.z,pos.z)};
            high = {std::max(high.x,pos.x),std::max(high.y,pos.y),std::max(high.z,pos.z)};
        }
    }
    if (!haveBounds) { fallback(); return; }
    const auto extent = high - low;
    const float cell = std::max(0.10F, std::max({extent.x,extent.y,extent.z}) /
                                              static_cast<float>(resolution - 3U));
    if (!std::isfinite(cell)) { fallback(); return; }
    const auto origin = low - Math::Vector3{cell,cell,cell};
    std::array<float, 16U*16U*16U> density{};
    // Trilinear splatting and sampling avoids snapping as the emitter moves across cells.
    const auto visit = [&](const Math::Vector3& pos, const auto& fn) {
        const auto grid = (pos - origin) * (1.0F / cell);
        if (!Math::IsFinite(grid) || grid.x < 0.0F || grid.y < 0.0F || grid.z < 0.0F ||
            grid.x >= static_cast<float>(resolution-1U) || grid.y >= static_cast<float>(resolution-1U) ||
            grid.z >= static_cast<float>(resolution-1U)) return;
        const auto x = static_cast<std::uint32_t>(grid.x);
        const auto y = static_cast<std::uint32_t>(grid.y);
        const auto z = static_cast<std::uint32_t>(grid.z);
        const float fx=grid.x-static_cast<float>(x), fy=grid.y-static_cast<float>(y), fz=grid.z-static_cast<float>(z);
        for (std::uint32_t dz=0; dz<2; ++dz) for (std::uint32_t dy=0; dy<2; ++dy) for (std::uint32_t dx=0; dx<2; ++dx) {
            const float weight=(dx?fx:1.0F-fx)*(dy?fy:1.0F-fy)*(dz?fz:1.0F-fz);
            fn((z+dz)*256U+(y+dy)*16U+x+dx,weight);
        }
    };
    for (const auto& p : instances) {
        if (!std::isfinite(p.sizeX) || !std::isfinite(p.sizeY)) continue;
        const float area = std::max(0.0F,p.sizeX)*std::max(0.0F,p.sizeY);
        const float optical = opacity(p)*std::clamp(area/(cell*cell),0.0F,2.0F);
        visit(center(p),[&](std::uint32_t index, float weight) { density[index] = std::min(8.0F,density[index]+optical*weight); });
    }
    for (auto& p : instances) {
        const auto pos = center(p);
        const auto delta = key.position - pos;
        const float lightDistance = key.directional ? cell*static_cast<float>(steps+1U) : Math::Length(delta);
        const auto toward = SafeNormalizeOr(key.directional ? -key.direction : delta,{0.0F,1.0F,0.0F});
        float opticalDepth = 0.0F;
        for (std::uint32_t step=0; step<steps; ++step) {
            // Start beyond the particle's own splat; opaque geometry occlusion remains a separate pass.
            const float distance = (1.75F+static_cast<float>(step))*cell;
            if (distance >= lightDistance) break;
            visit(pos+toward*distance,[&](std::uint32_t index,float weight) { opticalDepth += density[index]*weight; });
        }
        ApplyScattering(p,context,std::exp(-std::min(opticalDepth,8.0F)),0U,fraction(p));
    }
}

void VfxSpriteRenderer::PrepareBuiltinTexture(IRenderDevice& device, std::string_view path) {
    const auto kind = VFX::ParseBuiltinFlipbook(path);
    if (kind == VFX::BuiltinFlipbook::None) return;
    const std::size_t index = kind == VFX::BuiltinFlipbook::Fire ? 0U : 1U;
    if (m_builtinGasAttempted[index]) return;
    m_builtinGasAttempted[index] = true;
    const auto pixels = VFX::BakeBuiltinFlipbook(kind);
    TextureDesc desc;
    desc.width = desc.height = VFX::kBuiltinFlipbookSize;
    desc.format = TextureFormat::RGBA8Unorm;
    desc.usage = TextureUsage::Sampled;
    m_builtinGasTextures[index] = device.CreateTexture(desc, std::span<const std::byte>(pixels));
}

VfxResolvedBatchAppearance VfxSpriteRenderer::ResolveSpriteAppearance(
    const VfxSpriteBatch& batch, const AppearanceResolver& resolver) const {
    const auto kind = VFX::ParseBuiltinFlipbook(batch.texturePath);
    if (kind == VFX::BuiltinFlipbook::None)
        return resolver ? resolver(batch.texturePath, batch.materialPath) : VfxResolvedBatchAppearance{};
    auto appearance = resolver ? resolver({}, batch.materialPath) : VfxResolvedBatchAppearance{};
    appearance.albedoTexture = m_builtinGasTextures[kind == VFX::BuiltinFlipbook::Fire ? 0U : 1U];
    appearance.ready = appearance.ready && appearance.albedoTexture != kInvalidTextureHandle;
    return appearance;
}

std::shared_ptr<Shader::ShaderProgram> VfxSpriteRenderer::ReadyGraphProgram(
    const VfxResolvedBatchAppearance& appearance,const std::int32_t blend,const bool vertexFallback,const bool volume,const bool ribbon) {
    const bool graph=appearance.graph && appearance.graph->IsValid();
    if(!m_shaderManager || (!graph&&!volume&&!ribbon) || blend<0 || blend>2 || (volume&&blend==2))return {};
    const std::string_view source=graph?std::string_view(appearance.graph->fragmentSource):Shader::BuiltIn::kVfxSpriteSource;
    std::string key=(volume?"volume_":ribbon?"ribbon_":"graph_")+std::to_string(blend)+(vertexFallback?"_vertex_":"_ssbo_")+std::string(source);
    auto it=m_graphPrograms.find(key);
    if(it==m_graphPrograms.end()) {
        if(m_graphPrograms.size()>=kMaximumVfxGraphVariants)return {};
        std::uint64_t hash=1469598103934665603ULL;
        for(unsigned char c:key){hash^=c;hash*=1099511628211ULL;}
        const auto mode=blend==2?PipelineBlendMode::Opaque:blend==0?PipelineBlendMode::Additive:PipelineBlendMode::PremultipliedAlpha;
        const auto customSource=volume?BuildVfxVolumeFragment(source):ribbon?BuildVfxGpuRibbonShader(source,vertexFallback):std::string{};
        if((volume||ribbon)&&customSource.empty())return {};
        auto program=CreateVfxProgramVariant(*m_shaderManager,mode,blend==2,blend==2,blend!=2,
            vertexFallback,(volume?"vfx_volume_":ribbon?"vfx_ribbon_":"vfx_material_graph_")+std::to_string(hash),
            (volume||ribbon)?std::string_view(customSource):source,volume||ribbon);
        it=m_graphPrograms.emplace(std::move(key),GraphVariant{std::move(program),m_graphFrame}).first;
    }
    it->second.lastUsed=m_graphFrame;
    return it->second.program && it->second.program->IsValid()?it->second.program:nullptr;
}

void VfxSpriteRenderer::ApplyGraphUniforms(Shader::ShaderProgram& p,const VfxResolvedBatchAppearance& a,
                                           const VfxSpriteFrameContext& context) {
    p.SetFloat("uGraphTime",std::isfinite(context.graphTimeSeconds)?context.graphTimeSeconds:0.F);
    for(const auto& v:a.graphParameters){
        if(v.type==Asset::MaterialPinType::Float)p.SetFloat(v.uniform,v.value[0]);
        else if(v.type==Asset::MaterialPinType::Vec2)p.SetVector2(v.uniform,{v.value[0],v.value[1]});
        else if(v.type==Asset::MaterialPinType::Vec3)p.SetVector3(v.uniform,{v.value[0],v.value[1],v.value[2]});
        else if(v.type==Asset::MaterialPinType::Vec4)p.SetVector4(v.uniform,{v.value[0],v.value[1],v.value[2],v.value[3]});
    }
    for(std::size_t i=0;i<a.graph->textureSlots.size();++i)
        p.SetInt(a.graph->textureSlots[i].sampler,static_cast<std::int32_t>(i+2U));
}

void VfxSpriteRenderer::BindGraphTextures(ICommandBuffer& commandBuffer,const VfxResolvedBatchAppearance& a) {
    for(std::size_t i=0;i<a.graph->textureSlots.size();++i){
        const auto slot=static_cast<std::uint32_t>(i+2U);
        if(a.graphTextures[i]!=kInvalidTextureHandle)commandBuffer.BindTexture(a.graphTextures[i],slot);
        if(m_albedoSampler!=kInvalidSamplerHandle)commandBuffer.BindSampler(m_albedoSampler,slot);
    }
}

void VfxSpriteRenderer::ApplyVolumeUniforms(Shader::ShaderProgram& p,const VfxSpriteBatch& batch,
    const VfxScatteringLight& key,const VfxSpriteFrameContext& context) {
    p.SetInt("uVolumeSteps",static_cast<std::int32_t>(std::min(context.volumeRaySteps,8U)));
    p.SetFloat("uVolumeDensity",batch.volumeDensity);
    p.SetFloat("uVolumeAnisotropy",batch.volumeAnisotropy);
    p.SetFloat("uVolumeShadowStrength",batch.volumeShadowStrength);
    const auto type=key.intensity>0.F?(key.directional?1:2):0;
    p.SetInt("uVolumeKeyType",type);
    p.SetVector3("uVolumeKeyPosition",key.position);
    p.SetVector3("uVolumeKeyDirection",SafeNormalizeOr(key.direction,{0,-1,0}));
    p.SetVector3("uVolumeCameraForward",context.cameraForward);
    p.SetVector3("uVolumeShadowDirection",SafeNormalizeOr(context.volumeShadowDirection,{0,-1,0}));
    std::uint32_t shadows=std::min(context.volumeShadowCount,3U);
    for(std::uint32_t i=0;i<shadows;++i)if(context.volumeShadowMaps[i]==kInvalidTextureHandle){shadows=0;break;}
    p.SetInt("uVolumeShadowCount",static_cast<std::int32_t>(shadows));
    p.SetVector3("uVolumeShadowSplits",context.volumeShadowSplits);
    p.SetFloat("uVolumeShadowBias",context.volumeShadowBias);
    p.SetFloat("uVolumeShadowOpacity",context.volumeShadowOpacity);
    // Set every declared sampler to a distinct slot, even when no shadow map
    // is active, so its default cannot alias the graph's named textures.
    for(std::uint32_t i=0;i<3;++i){
        p.SetInt("uVolumeShadow"+std::to_string(i),static_cast<std::int32_t>(6U+i));
        p.SetMatrix4x4("uVolumeShadowMatrix"+std::to_string(i),context.volumeShadowMatrices[i]);
    }
}
void VfxSpriteRenderer::BindVolumeTextures(ICommandBuffer& cmd,const VfxSpriteFrameContext& context) {
    for(std::uint32_t i=0;i<std::min(context.volumeShadowCount,3U);++i) {
        if(context.volumeShadowMaps[i]==kInvalidTextureHandle)continue;
        cmd.BindTexture(context.volumeShadowMaps[i],6U+i);
        if(m_depthSampler!=kInvalidSamplerHandle)cmd.BindSampler(m_depthSampler,6U+i);
    }
}

void VfxSpriteRenderer::PrepareFrameBatches(IRenderDevice& renderDevice,
                                                  const VfxDrawList& drawList,
                                                  const VfxSpriteFrameContext& frameContext) {
    m_graphDrawCalls=0;
    m_volumeDrawCalls=0;
    ++m_graphFrame;
    if(m_graphPrograms.size()>=kMaximumVfxGraphVariants)
        std::erase_if(m_graphPrograms,[this](const auto& entry){return m_graphFrame-entry.second.lastUsed>2U;});

    m_preparedBatches.clear();
    m_preparedVolumeKeys.clear();
    m_preparedGpuBatches.clear();
    m_preparedGpuRibbons.clear();
    m_preparedGpuBatches.reserve(drawList.gpuSpriteBatches.size());
    // Desktop GL executes the view dispatch before this view's render passes.
    // A failed sort never silently submits unordered premultiplied transparency.
    for (auto batch : drawList.gpuSpriteBatches) {
        if (batch.appearance.blend == 1) {
            if (!batch.alphaSort ||
                !batch.alphaSort->Prepare(batch.particleBuffer, batch.spriteInstanceBuffer,
                                          batch.indirectDrawCommandBuffer, batch.resourceLease,
                                          frameContext.cameraPosition, frameContext.cameraForward)) {
                AE_WARNING("GPU alpha sprite view preparation failed; skipped unsorted batch.");
                continue;
            }
            batch.spriteInstanceBuffer = batch.alphaSort->GetSortedBuffer();
        }
        if(batch.appearance.lighting!=0) {
            if(!batch.lighting || !batch.lighting->Prepare(batch.spriteInstanceBuffer,
                batch.indirectDrawCommandBuffer,batch.resourceLease,frameContext,batch.appearance.lighting)) {
                AE_WARNING("GPU smoke lighting view preparation failed; skipped unlit substitute.");
                continue;
            }
            batch.spriteInstanceBuffer=batch.lighting->GetLitBuffer();
        }
        m_preparedGpuBatches.push_back(std::move(batch));
    }
    for(const auto& batch:drawList.gpuRibbonBatches){
        if(batch.geometry&&batch.geometry->Prepare(batch.particleBuffer,batch.sourceDraw,batch.resourceLease,
                frameContext,batch.width,batch.tileLength,batch.trailLength)){
            m_preparedGpuRibbons.push_back(batch);
            PrepareBuiltinTexture(renderDevice,batch.appearance.texturePath);
        }else AE_WARNING("GPU ribbon view preparation failed; skipped invalid batch.");
    }
    for (const auto& batch : drawList.batches) PrepareBuiltinTexture(renderDevice, batch.texturePath);
    for (const auto& batch : drawList.gpuSpriteBatches) PrepareBuiltinTexture(renderDevice, batch.appearance.texturePath);
    m_preparedRibbons.clear();
    m_opaqueRanges.clear();
    m_translucentRanges.clear();
    m_ribbonRanges.clear();
    m_stagingInstances.clear();
    m_stagingFallbackVertices.clear();
    m_stagingRibbonVertices.clear();
    m_stagingIndirectCommands.clear();
    m_ssboUploadReady = false;
    m_indirectUploadReady = false;
    m_fallbackUploadReady = false;
    m_ribbonUploadReady = false;

    if (!drawList.ribbonBatches.empty()) {
        m_preparedRibbons = drawList.ribbonBatches;
        for (std::size_t rIdx = 0U; rIdx < m_preparedRibbons.size(); ++rIdx) {
            const VfxRibbonBatch& ribbon = m_preparedRibbons[rIdx];
            if (ribbon.vertices.empty()) {
                continue;
            }
            PreparedRibbonRange range{};
            range.ribbonIndex = rIdx;
            range.firstVertex = static_cast<std::uint32_t>(m_stagingRibbonVertices.size());
            range.vertexCount = static_cast<std::uint32_t>(ribbon.vertices.size());
            m_stagingRibbonVertices.insert(m_stagingRibbonVertices.end(),
                                           ribbon.vertices.begin(), ribbon.vertices.end());
            m_ribbonRanges.push_back(range);
        }
        if (!m_stagingRibbonVertices.empty() &&
            EnsureRibbonBufferCapacity(renderDevice, m_stagingRibbonVertices.size())) {
            const std::span<const VfxSpriteFallbackVertex> ribbonSpan(m_stagingRibbonVertices);
            m_ribbonUploadReady =
                renderDevice.UpdateBuffer(m_ribbonVertexBuffer, std::as_bytes(ribbonSpan));
        }
    }

    if (drawList.batches.empty()) {
        return;
    }

    m_preparedBatches = drawList.batches;
    m_preparedVolumeKeys.resize(m_preparedBatches.size());
    m_stagingVolumeFractions.clear();m_volumeUploadReady=false;
    const bool captureVolume=frameContext.volumeRaySteps>0&&std::ranges::any_of(m_preparedBatches,
        [](const auto& b){return b.lighting==3&&b.facing<=1&&b.blend!=2&&!b.instances.empty();});
    std::size_t totalInstances = 0U;
    for (std::size_t batchIndex=0;batchIndex<m_preparedBatches.size();++batchIndex) {
        VfxSpriteBatch& batch=m_preparedBatches[batchIndex];
        if (batch.instances.empty()) {
            continue;
        }
        const bool localVolume=captureVolume&&batch.lighting==3&&batch.facing<=1&&batch.blend!=2;
        if(captureVolume)m_stagingVolumeFractions.resize(totalInstances+batch.instances.size());
        if(localVolume&&batch.blend==1&&batch.sortDepths.size()==batch.instances.size())
            RadixSortVfxSprites(batch.instances,batch.sortDepths);
        if (batch.lighting == 2 || batch.lighting == 3) {
            if(localVolume) {
                const auto selected=SelectBatchScatteringLights(batch.instances,frameContext);
                if(selected.scatteringLightCount>0)m_preparedVolumeKeys[batchIndex]=selected.scatteringLights[0];
                ApplyVfxSmokeLighting(batch.instances,frameContext,
                    std::span{m_stagingVolumeFractions}.subspan(totalInstances,batch.instances.size()));
            }else ApplyVfxSmokeLighting(batch.instances,frameContext);
        } else if (batch.lighting != 0) {
            const auto lightingContext = SelectBatchScatteringLights(batch.instances,frameContext);
            for (auto& instance : batch.instances) ApplyVfxScatteringLighting(instance, lightingContext);
        }
        if (!localVolume && batch.blend == 1 && batch.sortDepths.size() == batch.instances.size()) {
            RadixSortVfxSprites(batch.instances, batch.sortDepths);
        }
        totalInstances += batch.instances.size();
    }

    if (totalInstances == 0U) {
        return;
    }

    m_stagingInstances.reserve(totalInstances);
    for (std::size_t batchIdx = 0U; batchIdx < m_preparedBatches.size(); ++batchIdx) {
        const VfxSpriteBatch& batch = m_preparedBatches[batchIdx];
        if (batch.instances.empty()) {
            continue;
        }

        PreparedBatchRange range{};
        range.batchIndex = batchIdx;
        range.firstInstance = static_cast<std::uint32_t>(m_stagingInstances.size());
        range.instanceCount = static_cast<std::uint32_t>(batch.instances.size());
        range.indirectOffsetBytes =
            static_cast<std::uint64_t>(m_stagingIndirectCommands.size()) *
            sizeof(DrawIndexedIndirectCommand);
        m_stagingIndirectCommands.push_back(DrawIndexedIndirectCommand{
            static_cast<std::uint32_t>(kVfxSpriteVerticesPerQuad),
            range.instanceCount,
            0U,
            0,
            0U,
        });
        m_stagingInstances.insert(m_stagingInstances.end(), batch.instances.begin(), batch.instances.end());

        if (batch.blend == 2) {
            m_opaqueRanges.push_back(range);
        } else {
            m_translucentRanges.push_back(range);
        }
    }

    if (EnsureStorageBufferCapacity(renderDevice, m_stagingInstances.size())) {
        const std::span<const VfxSpriteGpuInstance> instSpan(m_stagingInstances);
        m_ssboUploadReady = renderDevice.UpdateBuffer(m_instanceStorageBuffer, std::as_bytes(instSpan));
        if (m_ssboUploadReady && m_quadIndexBuffer != kInvalidBufferHandle &&
            !m_stagingIndirectCommands.empty() &&
            EnsureIndirectBufferCapacity(renderDevice, m_stagingIndirectCommands.size())) {
            const std::span<const DrawIndexedIndirectCommand> indirectSpan(m_stagingIndirectCommands);
            m_indirectUploadReady =
                renderDevice.UpdateBuffer(m_indirectDrawBuffer, std::as_bytes(indirectSpan));
        }
    }

    if(m_ssboUploadReady&&captureVolume&&!m_stagingVolumeFractions.empty()) {
        if(m_volumeStorageCapacity<m_stagingVolumeFractions.size()||m_volumeStorageBuffer==kInvalidBufferHandle) {
            if(m_volumeStorageBuffer!=kInvalidBufferHandle)renderDevice.DestroyBuffer(m_volumeStorageBuffer);
            m_volumeStorageCapacity=std::max(m_stagingVolumeFractions.size(),m_stagingInstances.capacity());
            m_volumeStorageBuffer=renderDevice.CreateBuffer(BufferDesc{m_volumeStorageCapacity*sizeof(std::array<float,4>),
                BufferUsage::Storage,BufferMemory::Auto,BufferUpdateFrequency::Dynamic});
        }
        m_volumeUploadReady=m_volumeStorageBuffer!=kInvalidBufferHandle&&
            renderDevice.UpdateBuffer(m_volumeStorageBuffer,std::as_bytes(std::span{m_stagingVolumeFractions}));
    }
    // If SSBO upload is unavailable, expand vertices on CPU for the fallback attribute pipeline.
    if (!m_ssboUploadReady) {
        m_stagingFallbackVertices.reserve(m_stagingInstances.size() * kVfxSpriteVerticesPerQuad);
        constexpr std::array<Math::Vector2, 4U> kCornerUvs{{
            {0.0F, 1.0F},
            {1.0F, 1.0F},
            {1.0F, 0.0F},
            {0.0F, 0.0F},
        }};
        constexpr std::array<std::size_t, 6U> kTriOrder{{0U, 1U, 2U, 0U, 2U, 3U}};

        auto populateRanges = [&](std::vector<PreparedBatchRange>& ranges) {
            for (PreparedBatchRange& range : ranges) {
                const VfxSpriteBatch& batch = m_preparedBatches[range.batchIndex];
                range.firstFallbackVertex = static_cast<std::uint32_t>(m_stagingFallbackVertices.size());
                for (const VfxSpriteGpuInstance& inst : batch.instances) {
                    const VfxSpriteQuadCorners corners = ExpandVfxSpriteCorners(
                        Math::Vector3{inst.posX, inst.posY, inst.posZ},
                        Math::Vector2{inst.sizeX, inst.sizeY},
                        inst.rotationRad,
                        Math::Vector3{inst.velX, inst.velY, inst.velZ},
                        batch.facing,
                        batch.stretchScale,
                        batch.axis,
                        frameContext.cameraPosition,
                        frameContext.cameraRight,
                        frameContext.cameraUp,
                        frameContext.cameraForward);

                    float r = 1.0F;
                    float g = 1.0F;
                    float b = 1.0F;
                    float a = 1.0F;
                    UnpackVfxRgba8Unorm(std::bit_cast<std::uint32_t>(inst.packedColorBits),
                                           inst.colorHdrScale, r, g, b, a);
                    for (const std::size_t cornerIdx : kTriOrder) {
                        VfxSpriteFallbackVertex vtx{};
                        vtx.position = corners[cornerIdx];
                        vtx.uv = kCornerUvs[cornerIdx];
                        vtx.red = r;
                        vtx.green = g;
                        vtx.blue = b;
                        vtx.alpha = a;
                        vtx.frame = inst.frame;
                        if(captureVolume){
                            const auto& f=m_stagingVolumeFractions[range.firstInstance+static_cast<std::size_t>(&inst-batch.instances.data())];
                            const auto byte=[](float x){return static_cast<std::uint32_t>(std::lround(std::clamp(x,0.F,1.F)*255.F));};
                            vtx.pad0=static_cast<float>(byte(f[0])|(byte(f[1])<<8U)|(byte(f[2])<<16U));
                        }
                        m_stagingFallbackVertices.push_back(vtx);
                    }
                }
                range.fallbackVertexCount =
                    static_cast<std::uint32_t>(m_stagingFallbackVertices.size()) - range.firstFallbackVertex;
            }
        };
        populateRanges(m_opaqueRanges);
        populateRanges(m_translucentRanges);

        if (EnsureFallbackBufferCapacity(renderDevice, m_stagingFallbackVertices.size())) {
            const std::span<const VfxSpriteFallbackVertex> vtxSpan(m_stagingFallbackVertices);
            m_fallbackUploadReady = renderDevice.UpdateBuffer(m_fallbackVertexBuffer, std::as_bytes(vtxSpan));
        }
    }
}

std::size_t VfxSpriteRenderer::RecordOpaqueBatches(ICommandBuffer& commandBuffer,
                                                         const VfxSpriteFrameContext& frameContext,
                                                         const AppearanceResolver& resolver,
                                                         std::size_t* const outInstancesDrawn,
                                                         std::size_t* const outGpuIndirectDrawCalls) {
    std::size_t drawCalls = RecordBatchList(
        m_opaqueRanges, false, commandBuffer, frameContext, resolver, outInstancesDrawn,
        outGpuIndirectDrawCalls);
    for (const VfxGpuSpriteBatch& batch : m_preparedGpuBatches) {
        if (batch.appearance.blend == 2 &&
            (batch.resourceLease ? (commandBuffer.RetainResources(batch.resourceLease), true) : false) &&
            (batch.appearance.lighting == 0 ||
             (batch.lighting && (commandBuffer.RetainResources(batch.lighting), true))) &&
            RecordGpuEmitterBatch(commandBuffer, frameContext, batch.appearance,
                                  batch.spriteInstanceBuffer, batch.indirectDrawCommandBuffer,
                                  resolver, outGpuIndirectDrawCalls, batch.lighting?batch.lighting->GetVolumeBuffer():kInvalidBufferHandle)) {
            ++drawCalls;
        }
    }
    return drawCalls;
}

std::size_t VfxSpriteRenderer::RecordTranslucentBatches(ICommandBuffer& commandBuffer,
                                                              const VfxSpriteFrameContext& frameContext,
                                                              const AppearanceResolver& resolver,
                                                              std::size_t* const outInstancesDrawn,
                                                              std::size_t* const outRibbonDrawCalls,
                                                              std::size_t* const outGpuIndirectDrawCalls) {
    std::size_t drawCalls = RecordBatchList(
        m_translucentRanges, true, commandBuffer, frameContext, resolver, outInstancesDrawn,
        outGpuIndirectDrawCalls);
    for (const VfxGpuSpriteBatch& batch : m_preparedGpuBatches) {
        if (batch.appearance.blend != 2 &&
            (batch.resourceLease ? (commandBuffer.RetainResources(batch.resourceLease), true) : false) &&
            (batch.appearance.blend != 1 ||
             (batch.alphaSort && (commandBuffer.RetainResources(batch.alphaSort), true))) &&
            (batch.appearance.lighting == 0 ||
             (batch.lighting && (commandBuffer.RetainResources(batch.lighting), true))) &&
            RecordGpuEmitterBatch(commandBuffer, frameContext, batch.appearance,
                                  batch.spriteInstanceBuffer, batch.indirectDrawCommandBuffer,
                                  resolver, outGpuIndirectDrawCalls, batch.lighting?batch.lighting->GetVolumeBuffer():kInvalidBufferHandle)) {
            ++drawCalls;
        }
    }
    for(const auto& batch:m_preparedGpuRibbons){
        commandBuffer.RetainResources(batch.resourceLease);commandBuffer.RetainResources(batch.geometry);
        if(RecordGpuEmitterBatch(commandBuffer,frameContext,batch.appearance,batch.geometry->GetSegments(),
            batch.geometry->GetDrawCommand(),resolver,outGpuIndirectDrawCalls,kInvalidBufferHandle,true)){
            ++drawCalls;if(outRibbonDrawCalls)++*outRibbonDrawCalls;
        }
    }
    if (m_ribbonUploadReady && m_ribbonVertexBuffer != kInvalidBufferHandle &&
        !m_ribbonRanges.empty()) {
        const Math::Vector2 invViewport{
            1.0F / static_cast<float>(std::max(frameContext.viewportWidth, 1U)),
            1.0F / static_cast<float>(std::max(frameContext.viewportHeight, 1U)),
        };
        for (const PreparedRibbonRange& range : m_ribbonRanges) {
            if (range.vertexCount == 0U) {
                continue;
            }
            const VfxRibbonBatch& ribbon = m_preparedRibbons[range.ribbonIndex];
            const VfxResolvedBatchAppearance appearance =
                resolver ? resolver(ribbon.texturePath, ribbon.materialPath)
                         : VfxResolvedBatchAppearance{};
            if (!appearance.ready || appearance.albedoTexture == kInvalidTextureHandle) {
                continue;
            }
            Shader::ShaderProgram* program =
                ribbon.blend == 2 ? m_opaqueFallbackProgram.get()
                : ribbon.blend == 0 ? m_additiveFallbackProgram.get()
                                    : m_alphaFallbackProgram.get();
            if (program == nullptr || !program->IsValid()) {
                continue;
            }
            const auto graphProgram=ReadyGraphProgram(appearance,ribbon.blend,true,false,ribbon.connectedTrail);
            if(graphProgram)program=graphProgram.get();
            program->SetMatrix4x4("uViewProjection", frameContext.viewProjection);
            program->SetVector3("uCameraPosition", frameContext.cameraPosition);
            program->SetInt("uAlbedoTexture", static_cast<std::int32_t>(kVfxAlbedoTextureSlot));
            program->SetVector4("uMaterialTint", appearance.materialTint);
            program->SetVector3("uMaterialEmissive", appearance.materialEmissive);
            program->SetInt("uFlipbookRows", 1);
            program->SetInt("uFlipbookCols", 1);
            program->SetInt("uFrameBlend", 0);
            program->SetInt("uBlendMode", ribbon.blend);
            program->SetInt("uFacingMode", 0);
            program->SetFloat("uAlphaCutoff", ribbon.alphaCutoff);
            program->SetFloat("uCameraFadeNear", ribbon.cameraFadeNear);
            program->SetFloat("uCameraFadeFar", ribbon.cameraFadeFar);
            program->SetFloat("uEmissive", ribbon.emissive);
            program->SetInt("uSceneDepthTexture", static_cast<std::int32_t>(kVfxSceneDepthTextureSlot));
            program->SetMatrix4x4("uInverseProjection", frameContext.inverseProjection);
            program->SetVector2("uInvViewportSize", invViewport);
            program->SetFloat("uSoftDistance", ribbon.softDistance);
            program->SetFloat("uDepthNdcScale", frameContext.depthNdcScale);
            program->SetFloat("uDepthNdcBias", frameContext.depthNdcBias);
            if(graphProgram)commandBuffer.RetainResources(graphProgram);
            const bool hasGraph=graphProgram&&appearance.graph&&appearance.graph->IsValid();
            if(hasGraph){ApplyGraphUniforms(*program,appearance,frameContext);++m_graphDrawCalls;}
            program->ApplyTo(commandBuffer);
            if(hasGraph)BindGraphTextures(commandBuffer,appearance);
            commandBuffer.BindTexture(appearance.albedoTexture, kVfxAlbedoTextureSlot);
            if (m_albedoSampler != kInvalidSamplerHandle) {
                commandBuffer.BindSampler(m_albedoSampler, kVfxAlbedoTextureSlot);
            }
            if (frameContext.sceneDepthTexture != kInvalidTextureHandle) {
                commandBuffer.BindTexture(frameContext.sceneDepthTexture, kVfxSceneDepthTextureSlot);
                if (m_depthSampler != kInvalidSamplerHandle) {
                    commandBuffer.BindSampler(m_depthSampler, kVfxSceneDepthTextureSlot);
                }
            }
            commandBuffer.BindVertexBuffer(m_ribbonVertexBuffer);
            commandBuffer.DrawRange(range.vertexCount, 1U, range.firstVertex);
            ++drawCalls;
            if (outRibbonDrawCalls != nullptr) {
                ++(*outRibbonDrawCalls);
            }
        }
    }
    return drawCalls;
}

bool VfxSpriteRenderer::RecordGpuEmitterBatch(
    ICommandBuffer& commandBuffer,
    const VfxSpriteFrameContext& frameContext,
    const VfxSpriteBatch& batch,
    const BufferHandle spriteInstanceBuffer,
    const BufferHandle indirectDrawCommandBuffer,
    const AppearanceResolver& resolver,
    std::size_t* const outGpuIndirectDrawCalls, const BufferHandle volumeData,const bool ribbon) {
    if (batch.blend < 0 || batch.blend > 2 ||
        spriteInstanceBuffer == kInvalidBufferHandle ||
        indirectDrawCommandBuffer == kInvalidBufferHandle ||
        m_dummyVertexBuffer == kInvalidBufferHandle || m_quadIndexBuffer == kInvalidBufferHandle) {
        return false;
    }

    const VfxResolvedBatchAppearance appearance = ResolveSpriteAppearance(batch, resolver);
    if (!appearance.ready || appearance.albedoTexture == kInvalidTextureHandle) {
        return false;
    }

    Shader::ShaderProgram* program =
        batch.blend == 2 ? m_opaqueSsboProgram.get()
        : batch.blend == 0 ? m_additiveSsboProgram.get()
                           : m_alphaSsboProgram.get();
    if (program == nullptr || !program->IsValid()) {
        return false;
    }

    const bool wantsVolume=batch.blend!=2&&batch.lighting==3&&batch.facing<=1&&frameContext.volumeRaySteps>0&&
        volumeData!=kInvalidBufferHandle;
    const auto volumeProgram=wantsVolume?ReadyGraphProgram(appearance,batch.blend,false,true):nullptr;
    const auto graphProgram=volumeProgram?volumeProgram:ReadyGraphProgram(appearance,batch.blend,false,false,ribbon);
    if(ribbon&&!graphProgram)return false;
    const bool hasGraph=graphProgram&&appearance.graph&&appearance.graph->IsValid();
    if(graphProgram)program=graphProgram.get();
    const bool translucentPass = batch.blend != 2;
    const Math::Vector2 invViewport{
        1.0F / static_cast<float>(std::max(frameContext.viewportWidth, 1U)),
        1.0F / static_cast<float>(std::max(frameContext.viewportHeight, 1U)),
    };

    program->SetMatrix4x4("uViewProjection", frameContext.viewProjection);
    program->SetVector3("uCameraPosition", frameContext.cameraPosition);
    program->SetInt("uAlbedoTexture", static_cast<std::int32_t>(kVfxAlbedoTextureSlot));
    program->SetVector4("uMaterialTint", appearance.materialTint);
    program->SetVector3("uMaterialEmissive", appearance.materialEmissive);
    program->SetInt("uFlipbookRows", batch.rows);
    program->SetInt("uFlipbookCols", batch.cols);
    program->SetInt("uFrameBlend", batch.frameBlend);
    program->SetInt("uBlendMode", batch.blend);
    program->SetInt("uFacingMode", batch.facing);
    program->SetFloat("uAlphaCutoff", batch.alphaCutoff);
    program->SetFloat("uCameraFadeNear", batch.cameraFadeNear);
    program->SetFloat("uCameraFadeFar", batch.cameraFadeFar);
    program->SetFloat("uEmissive", batch.emissive);
    program->SetVector3("uCameraRight", frameContext.cameraRight);
    program->SetVector3("uCameraUp", frameContext.cameraUp);
    program->SetVector3("uCameraForward", frameContext.cameraForward);
    program->SetVector3("uFacingAxis", batch.axis);
    program->SetInt("uInstanceBaseIndex", 0);
    program->SetFloat("uStretchScale", batch.stretchScale);

    if (translucentPass) {
        program->SetInt("uSceneDepthTexture", static_cast<std::int32_t>(kVfxSceneDepthTextureSlot));
        program->SetMatrix4x4("uInverseProjection", frameContext.inverseProjection);
        program->SetVector2("uInvViewportSize", invViewport);
        program->SetFloat("uSoftDistance", batch.softDistance);
        program->SetFloat("uDepthNdcScale", frameContext.depthNdcScale);
        program->SetFloat("uDepthNdcBias", frameContext.depthNdcBias);
    }

    if(graphProgram)commandBuffer.RetainResources(graphProgram);
    if(hasGraph){ApplyGraphUniforms(*program,appearance,frameContext);++m_graphDrawCalls;}
    if(volumeProgram){ApplyVolumeUniforms(*program,batch,{},frameContext);program->SetInt("uVolumeGpuKey",1);++m_volumeDrawCalls;}
    program->ApplyTo(commandBuffer);
    if(hasGraph)BindGraphTextures(commandBuffer,appearance);
    if(volumeProgram){BindVolumeTextures(commandBuffer,frameContext);commandBuffer.BindStorageBuffer(volumeData,1U);}
    commandBuffer.BindTexture(appearance.albedoTexture, kVfxAlbedoTextureSlot);
    if (m_albedoSampler != kInvalidSamplerHandle) {
        commandBuffer.BindSampler(m_albedoSampler, kVfxAlbedoTextureSlot);
    }
    if (translucentPass && frameContext.sceneDepthTexture != kInvalidTextureHandle) {
        commandBuffer.BindTexture(frameContext.sceneDepthTexture, kVfxSceneDepthTextureSlot);
        if (m_depthSampler != kInvalidSamplerHandle) {
            commandBuffer.BindSampler(m_depthSampler, kVfxSceneDepthTextureSlot);
        }
    }

    commandBuffer.BindVertexBuffer(m_dummyVertexBuffer);
    commandBuffer.BindStorageBuffer(spriteInstanceBuffer, kVfxInstanceStorageSlot);
    commandBuffer.BindIndexBuffer(m_quadIndexBuffer);
    commandBuffer.DrawIndexedIndirect(indirectDrawCommandBuffer, 0U);
    if (outGpuIndirectDrawCalls != nullptr) {
        ++(*outGpuIndirectDrawCalls);
    }
    return true;
}

std::size_t VfxSpriteRenderer::RecordBatchList(const std::vector<PreparedBatchRange>& ranges,
                                                     const bool translucentPass,
                                                     ICommandBuffer& commandBuffer,
                                                     const VfxSpriteFrameContext& frameContext,
                                                     const AppearanceResolver& resolver,
                                                     std::size_t* const outInstancesDrawn,
                                                     std::size_t* const outGpuIndirectDrawCalls) {
    if (ranges.empty()) {
        return 0U;
    }

    std::size_t drawCalls = 0U;
    std::size_t instancesDrawn = 0U;
    const Math::Vector2 invViewport{
        1.0F / static_cast<float>(std::max(frameContext.viewportWidth, 1U)),
        1.0F / static_cast<float>(std::max(frameContext.viewportHeight, 1U)),
    };

    for (const PreparedBatchRange& range : ranges) {
        if (range.instanceCount == 0U) {
            continue;
        }
        const VfxSpriteBatch& batch = m_preparedBatches[range.batchIndex];
        const VfxResolvedBatchAppearance appearance = ResolveSpriteAppearance(batch, resolver);
        if (!appearance.ready || appearance.albedoTexture == kInvalidTextureHandle) {
            continue;
        }

        Shader::ShaderProgram* program = nullptr;
        bool useSsboPath = false;

        if (m_ssboUploadReady && m_instanceStorageBuffer != kInvalidBufferHandle) {
            Shader::ShaderProgram* const candidate =
                batch.blend == 2 ? m_opaqueSsboProgram.get()
                : batch.blend == 0 ? m_additiveSsboProgram.get()
                                   : m_alphaSsboProgram.get();
            if (candidate != nullptr && candidate->IsValid()) {
                program = candidate;
                useSsboPath = true;
            }
        }
        if (program == nullptr && m_fallbackUploadReady && m_fallbackVertexBuffer != kInvalidBufferHandle) {
            Shader::ShaderProgram* const candidate =
                batch.blend == 2 ? m_opaqueFallbackProgram.get()
                : batch.blend == 0 ? m_additiveFallbackProgram.get()
                                   : m_alphaFallbackProgram.get();
            if (candidate != nullptr && candidate->IsValid()) {
                program = candidate;
                useSsboPath = false;
            }
        }
        if (program == nullptr) {
            continue;
        }

        const bool wantsVolume=translucentPass&&batch.lighting==3&&batch.facing<=1&&frameContext.volumeRaySteps>0&&
            (!useSsboPath||m_volumeUploadReady);
        const auto volumeProgram=wantsVolume?ReadyGraphProgram(appearance,batch.blend,!useSsboPath,true):nullptr;
        const auto graphProgram=volumeProgram?volumeProgram:ReadyGraphProgram(appearance,batch.blend,!useSsboPath);
        const bool hasGraph=graphProgram&&appearance.graph&&appearance.graph->IsValid();
        if(graphProgram)program=graphProgram.get();
        program->SetMatrix4x4("uViewProjection", frameContext.viewProjection);
        program->SetVector3("uCameraPosition", frameContext.cameraPosition);
        program->SetInt("uAlbedoTexture", static_cast<std::int32_t>(kVfxAlbedoTextureSlot));
        program->SetVector4("uMaterialTint", appearance.materialTint);
        program->SetVector3("uMaterialEmissive", appearance.materialEmissive);
        program->SetInt("uFlipbookRows", batch.rows);
        program->SetInt("uFlipbookCols", batch.cols);
        program->SetInt("uFrameBlend", batch.frameBlend);
        program->SetInt("uBlendMode", batch.blend);
        program->SetInt("uFacingMode", batch.facing);
        program->SetFloat("uAlphaCutoff", batch.alphaCutoff);
        program->SetFloat("uCameraFadeNear", batch.cameraFadeNear);
        program->SetFloat("uCameraFadeFar", batch.cameraFadeFar);
        program->SetFloat("uEmissive", batch.emissive);

        if (useSsboPath) {
            program->SetVector3("uCameraRight", frameContext.cameraRight);
            program->SetVector3("uCameraUp", frameContext.cameraUp);
            program->SetVector3("uCameraForward", frameContext.cameraForward);
            program->SetVector3("uFacingAxis", batch.axis);
            program->SetInt("uInstanceBaseIndex", static_cast<std::int32_t>(range.firstInstance));
            program->SetFloat("uStretchScale", batch.stretchScale);
        }

        if (translucentPass) {
            program->SetInt("uSceneDepthTexture", static_cast<std::int32_t>(kVfxSceneDepthTextureSlot));
            program->SetMatrix4x4("uInverseProjection", frameContext.inverseProjection);
            program->SetVector2("uInvViewportSize", invViewport);
            program->SetFloat("uSoftDistance", batch.softDistance);
            program->SetFloat("uDepthNdcScale", frameContext.depthNdcScale);
            program->SetFloat("uDepthNdcBias", frameContext.depthNdcBias);
        }

        if(graphProgram)commandBuffer.RetainResources(graphProgram);
        if(hasGraph){ApplyGraphUniforms(*program,appearance,frameContext);++m_graphDrawCalls;}
        if(volumeProgram){ApplyVolumeUniforms(*program,batch,m_preparedVolumeKeys[range.batchIndex],frameContext);
            program->SetInt("uVolumeGpuKey",0);++m_volumeDrawCalls;}
        program->ApplyTo(commandBuffer);
        if(hasGraph)BindGraphTextures(commandBuffer,appearance);
        if(volumeProgram){BindVolumeTextures(commandBuffer,frameContext);
            if(useSsboPath)commandBuffer.BindStorageBuffer(m_volumeStorageBuffer,1U);}
        commandBuffer.BindTexture(appearance.albedoTexture, kVfxAlbedoTextureSlot);
        if (m_albedoSampler != kInvalidSamplerHandle) {
            commandBuffer.BindSampler(m_albedoSampler, kVfxAlbedoTextureSlot);
        }
        if (translucentPass && frameContext.sceneDepthTexture != kInvalidTextureHandle) {
            commandBuffer.BindTexture(frameContext.sceneDepthTexture, kVfxSceneDepthTextureSlot);
            if (m_depthSampler != kInvalidSamplerHandle) {
                commandBuffer.BindSampler(m_depthSampler, kVfxSceneDepthTextureSlot);
            }
        }

        if (useSsboPath) {
            if (m_dummyVertexBuffer != kInvalidBufferHandle) {
                commandBuffer.BindVertexBuffer(m_dummyVertexBuffer);
            }
            commandBuffer.BindStorageBuffer(m_instanceStorageBuffer, kVfxInstanceStorageSlot);
            if (m_indirectUploadReady && m_indirectDrawBuffer != kInvalidBufferHandle &&
                m_quadIndexBuffer != kInvalidBufferHandle) {
                commandBuffer.BindIndexBuffer(m_quadIndexBuffer);
                commandBuffer.DrawIndexedIndirect(m_indirectDrawBuffer, range.indirectOffsetBytes);
                if (outGpuIndirectDrawCalls != nullptr) {
                    ++(*outGpuIndirectDrawCalls);
                }
            } else {
                commandBuffer.Draw(
                    static_cast<std::uint32_t>(kVfxSpriteVerticesPerQuad), range.instanceCount);
            }
        } else {
            commandBuffer.BindVertexBuffer(m_fallbackVertexBuffer);
            commandBuffer.DrawRange(range.fallbackVertexCount, 1U, range.firstFallbackVertex);
        }

        ++drawCalls;
        instancesDrawn += range.instanceCount;
    }

    if (outInstancesDrawn != nullptr) {
        *outInstancesDrawn += instancesDrawn;
    }
    return drawCalls;
}

} // namespace AE::Render
