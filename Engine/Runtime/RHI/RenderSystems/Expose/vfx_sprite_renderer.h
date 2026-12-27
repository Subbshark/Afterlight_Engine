// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <unordered_map>
#include "vfx_material_graph.h"
#include <vector>

#include "i_command_buffer.h"
#include "i_render_device.h"
#include "i_shader_manager.h"
#include "matrix4x4.h"
#include "shader_program.h"
#include "vector2.h"
#include "vector3.h"
#include "vector4.h"
#include "vfx_draw_list.h"

namespace AE::Render {

/// Four world-space quad corners in counter-clockwise order:
/// [0] bottom-left (-0.5,-0.5), [1] bottom-right (+0.5,-0.5),
/// [2] top-right (+0.5,+0.5), [3] top-left (-0.5,+0.5).
using VfxSpriteQuadCorners = std::array<Math::Vector3, 4U>;

/// Flipbook UV sample pair for `FrameBlend == 0` (`uv0` only, `blendFactor == 0`) or
/// `FrameBlend == 1` (`mix(sample(uv0), sample(uv1), blendFactor)`).
struct VfxFlipbookUvSample final {
    Math::Vector2 uv0{};
    Math::Vector2 uv1{};
    std::int32_t frame0 = 0;
    std::int32_t frame1 = 0;
    float blendFactor = 0.0F;
};

/// Material and texture bindings resolved by `Renderer3D` for a single sprite batch.
struct VfxResolvedBatchAppearance final {
    TextureHandle albedoTexture = kInvalidTextureHandle;
    Math::Vector4 materialTint{1.0F, 1.0F, 1.0F, 1.0F};
    Math::Vector3 materialEmissive{0.0F, 0.0F, 0.0F};
    bool ready = true;
    std::shared_ptr<const VfxMaterialGraphData> graph;
    std::vector<VfxGraphParameterValue> graphParameters;
    std::array<TextureHandle,kMaximumVfxGraphTextures> graphTextures{};
};

/// Camera/frame parameters passed to `VfxSpriteRenderer` when recording batches.
/// Small per-frame light sample for opt-in translucent particles. Bounds CPU work independently
/// of scene light count and requires no new shader variant or GPU buffer layout.
struct VfxScatteringLight final {
    Math::Vector3 position{};
    Math::Vector3 direction{0.0F, -1.0F, 0.0F};
    Math::Vector3 color{1.0F, 1.0F, 1.0F};
    float intensity{};
    float range{};
    float coneCos{-1.0F};
    bool directional{};
};

struct VfxSpriteFrameContext final {
    Math::Matrix4x4 viewProjection = Math::Matrix4x4::Identity();
    Math::Matrix4x4 inverseProjection = Math::Matrix4x4::Identity();
    Math::Vector3 cameraPosition{};
    Math::Vector3 cameraRight{1.0F, 0.0F, 0.0F};
    Math::Vector3 cameraUp{0.0F, 1.0F, 0.0F};
    Math::Vector3 cameraForward{0.0F, 0.0F, -1.0F};
    TextureHandle sceneDepthTexture = kInvalidTextureHandle;
    std::uint32_t viewportWidth = 1U;
    std::uint32_t viewportHeight = 1U;
    float depthNdcScale = 2.0F;
    float depthNdcBias = -1.0F;
    Math::Vector3 scatteringAmbient{0.12F,0.12F,0.12F};
    std::array<VfxScatteringLight,16> scatteringLights{};
    std::size_t scatteringLightCount{};
    std::size_t scatteringLightBudget = 4U;
    std::uint32_t smokeGridResolution = 16U;
    std::uint32_t smokeRaySteps = 8U;
    float graphTimeSeconds = 0.F;
    // Zero steps is the inexpensive center-volume fallback (Compatibility).
    std::uint32_t volumeRaySteps = 0U;
    std::array<TextureHandle,3U> volumeShadowMaps{};
    std::array<Math::Matrix4x4,3U> volumeShadowMatrices{};
    Math::Vector3 volumeShadowSplits{};
    Math::Vector3 volumeShadowDirection{};
    std::uint32_t volumeShadowCount = 0U;
    float volumeShadowBias = 0.0002F;
    float volumeShadowOpacity = 1.F;
};

/// Approximate opt-in volumetric scattering at a sprite center. Preserves particle alpha.
void ApplyVfxScatteringLighting(VfxSpriteGpuInstance& instance, const VfxSpriteFrameContext& context) noexcept;
/// Opt-in local smoke self-shadow approximation; does not alter opacity or particle positions.
void ApplyVfxSmokeLighting(std::span<VfxSpriteGpuInstance> instances, const VfxSpriteFrameContext& context,
    std::span<std::array<float,4>> keyFractions = {});

/// Computes the 4 world-space quad corners for one sprite instance across all 4 facing modes:
/// `0 = CameraPlane`, `1 = Spherical`, `2 = Velocity` (stretched by `|velocity| * stretchScale`),
/// `3 = FixedAxis` (`facingAxis`), with `rotationRadians` applied in the quad plane.
[[nodiscard]] VfxSpriteQuadCorners ExpandVfxSpriteCorners(
    const Math::Vector3& center,
    const Math::Vector2& size,
    float rotationRadians,
    const Math::Vector3& velocity,
    std::int32_t facingMode,
    float stretchScale,
    const Math::Vector3& facingAxis,
    const Math::Vector3& cameraPosition,
    const Math::Vector3& cameraRight,
    const Math::Vector3& cameraUp,
    const Math::Vector3& cameraForward) noexcept;

/// Sorts `instances` and `depths` in-place back-to-front (descending depth: largest depth first)
/// using a 4-pass 8-bit radix sort over IEEE-754 float keys (handling negative and positive depths).
void RadixSortVfxSprites(std::vector<VfxSpriteGpuInstance>& instances,
                            std::vector<float>& depths);

/// Evaluates the soft-particle fade factor `clamp((sceneLinearDepth - particleLinearDepth) / softDistance, 0, 1)`.
/// Returns `1.0F` when `softDistance <= 0.0F`.
[[nodiscard]] float ComputeVfxSoftParticleFade(float sceneLinearDepth,
                                                  float particleLinearDepth,
                                                  float softDistance) noexcept;

/// Evaluates the near-camera fade factor `clamp((distanceToCamera - nearDist) / (farDist - nearDist), 0, 1)`.
/// Returns `1.0F` when `farDist <= nearDist` or `farDist <= 0.0F`.
[[nodiscard]] float ComputeVfxCameraFade(float distanceToCamera,
                                            float nearDist,
                                            float farDist) noexcept;

/// Evaluates flipbook UV coordinates for `cornerUv` in `[0,1]^2` at continuous `frame` in a
/// `rows x cols` sheet (`rows >= 1`, `cols >= 1`), with optional sub-frame blending (`frameBlend != 0`).
[[nodiscard]] VfxFlipbookUvSample ComputeVfxFlipbookUvs(const Math::Vector2& cornerUv,
                                                              float frame,
                                                              std::int32_t rows,
                                                              std::int32_t cols,
                                                              bool frameBlend) noexcept;

/// Enforces `maxInstances` across `drawList.batches`, truncating excess instances and returning the
/// number of instances removed by this cap (also added to `drawList.stats.instancesTruncated`).
std::size_t ApplyVfxSpriteBudget(VfxDrawList& drawList,
                                    std::size_t maxInstances = kMaximumVfxSpriteInstancesPerFrame) noexcept;

/// Manages built-in `vfx_sprite.glsl` pipeline variants, dynamic SSBO/vertex buffers, back-to-front
/// sorting for translucent alpha batches, and draw-call recording for `Renderer3D`.
class VfxSpriteRenderer final {
public:
    using AppearanceResolver =
        std::function<VfxResolvedBatchAppearance(std::string_view texturePath, std::string_view materialPath)>;

    VfxSpriteRenderer() = default;
    ~VfxSpriteRenderer() = default;

    VfxSpriteRenderer(const VfxSpriteRenderer&) = delete;
    VfxSpriteRenderer& operator=(const VfxSpriteRenderer&) = delete;

    void Initialize(IRenderDevice& renderDevice, Shader::IShaderManager& shaderManager);
    void Destroy(IRenderDevice& renderDevice) noexcept;
    void InvalidateGraphPrograms() noexcept { m_graphPrograms.clear(); }
    [[nodiscard]] std::size_t GetGraphDrawCalls() const noexcept { return m_graphDrawCalls; }
    [[nodiscard]] std::size_t GetVolumeDrawCalls() const noexcept { return m_volumeDrawCalls; }

    [[nodiscard]] bool AreOpaqueProgramsReady() const noexcept;
    [[nodiscard]] bool AreTranslucentProgramsReady() const noexcept;
    [[nodiscard]] bool HasOpaqueBatches() const noexcept {
        return !m_opaqueRanges.empty() ||
               std::any_of(m_preparedGpuBatches.begin(), m_preparedGpuBatches.end(),
                           [](const VfxGpuSpriteBatch& batch) { return batch.appearance.blend == 2; });
    }
    [[nodiscard]] bool HasTranslucentBatches() const noexcept {
        return !m_translucentRanges.empty() || !m_ribbonRanges.empty() || !m_preparedGpuRibbons.empty() ||
               std::any_of(m_preparedGpuBatches.begin(), m_preparedGpuBatches.end(),
                           [](const VfxGpuSpriteBatch& batch) { return batch.appearance.blend != 2; });
    }

    /// Sorts translucent `Blend == 1` batches back-to-front and uploads all visible batches for the frame.
    void PrepareFrameBatches(IRenderDevice& renderDevice,
                                const VfxDrawList& drawList,
                                const VfxSpriteFrameContext& frameContext);

    /// Records opaque cutout (`Blend == 2`) sprite batches inside the `MainColor` pass.
    /// Returns the number of draw calls issued.
    [[nodiscard]] std::size_t RecordOpaqueBatches(ICommandBuffer& commandBuffer,
                                                     const VfxSpriteFrameContext& frameContext,
                                                     const AppearanceResolver& resolver,
                                                     std::size_t* outInstancesDrawn = nullptr,
                                                     std::size_t* outGpuIndirectDrawCalls = nullptr);

    /// Records translucent (`Blend == 0` Additive and `Blend == 1` AlphaBlend) sprite & ribbon batches
    /// inside the dedicated `VfxParticles` pass. Returns the number of draw calls issued.
    [[nodiscard]] std::size_t RecordTranslucentBatches(ICommandBuffer& commandBuffer,
                                                          const VfxSpriteFrameContext& frameContext,
                                                          const AppearanceResolver& resolver,
                                                          std::size_t* outInstancesDrawn = nullptr,
                                                          std::size_t* outRibbonDrawCalls = nullptr,
                                                          std::size_t* outGpuIndirectDrawCalls = nullptr);

    /// Records one GPU-owned emitter directly from its resident sprite-instance SSBO and
    /// compute-generated indexed-indirect command. No particle count or instance data is read
    /// back to the CPU. Call inside the appropriate opaque or VfxParticles render pass, after
    /// the emitter's compute dispatch has been recorded earlier in the same command buffer.
    [[nodiscard]] bool RecordGpuEmitterBatch(
        ICommandBuffer& commandBuffer,
        const VfxSpriteFrameContext& frameContext,
        const VfxSpriteBatch& batch,
        BufferHandle spriteInstanceBuffer,
        BufferHandle indirectDrawCommandBuffer,
        const AppearanceResolver& resolver,
        std::size_t* outGpuIndirectDrawCalls = nullptr,
        BufferHandle volumeData = kInvalidBufferHandle,bool ribbon=false);

private:
    struct PreparedBatchRange final {
        std::size_t batchIndex = 0U;
        std::uint32_t firstInstance = 0U;
        std::uint32_t instanceCount = 0U;
        std::uint32_t firstFallbackVertex = 0U;
        std::uint32_t fallbackVertexCount = 0U;
        std::uint64_t indirectOffsetBytes = 0U;
    };

    struct PreparedRibbonRange final {
        std::size_t ribbonIndex = 0U;
        std::uint32_t firstVertex = 0U;
        std::uint32_t vertexCount = 0U;
    };

    [[nodiscard]] bool EnsureStorageBufferCapacity(IRenderDevice& renderDevice, std::size_t instanceCount);
    [[nodiscard]] bool EnsureFallbackBufferCapacity(IRenderDevice& renderDevice, std::size_t vertexCount);
    [[nodiscard]] bool EnsureRibbonBufferCapacity(IRenderDevice& renderDevice, std::size_t vertexCount);
    [[nodiscard]] bool EnsureIndirectBufferCapacity(IRenderDevice& renderDevice, std::size_t commandCount);

    [[nodiscard]] std::size_t RecordBatchList(const std::vector<PreparedBatchRange>& ranges,
                                                 bool translucentPass,
                                                 ICommandBuffer& commandBuffer,
                                                 const VfxSpriteFrameContext& frameContext,
                                                 const AppearanceResolver& resolver,
                                                 std::size_t* outInstancesDrawn,
                                                 std::size_t* outGpuIndirectDrawCalls);

    [[nodiscard]] std::shared_ptr<Shader::ShaderProgram> ReadyGraphProgram(
        const VfxResolvedBatchAppearance& appearance,std::int32_t blend,bool vertexFallback,bool volume=false,bool ribbon=false);
    void ApplyGraphUniforms(Shader::ShaderProgram& program,const VfxResolvedBatchAppearance& appearance,
                            const VfxSpriteFrameContext& context);
    void BindGraphTextures(ICommandBuffer& commandBuffer,const VfxResolvedBatchAppearance& appearance);
    void ApplyVolumeUniforms(Shader::ShaderProgram&,const VfxSpriteBatch&,const VfxScatteringLight&,const VfxSpriteFrameContext&);
    void BindVolumeTextures(ICommandBuffer&,const VfxSpriteFrameContext&);
    Shader::IShaderManager* m_shaderManager=nullptr;
    struct GraphVariant final {
        std::shared_ptr<Shader::ShaderProgram> program;
        std::uint64_t lastUsed=0;
    };
    std::unordered_map<std::string,GraphVariant> m_graphPrograms;
    std::uint64_t m_graphFrame=0;
    std::size_t m_graphDrawCalls=0;
    std::size_t m_volumeDrawCalls=0;
    void PrepareBuiltinTexture(IRenderDevice& renderDevice, std::string_view path);
    [[nodiscard]] VfxResolvedBatchAppearance ResolveSpriteAppearance(
        const VfxSpriteBatch& batch, const AppearanceResolver& resolver) const;
    std::array<TextureHandle, 2> m_builtinGasTextures{kInvalidTextureHandle,kInvalidTextureHandle};
    std::array<bool, 2> m_builtinGasAttempted{};

    std::shared_ptr<Shader::ShaderProgram> m_opaqueSsboProgram;
    std::shared_ptr<Shader::ShaderProgram> m_alphaSsboProgram;
    std::shared_ptr<Shader::ShaderProgram> m_additiveSsboProgram;

    std::shared_ptr<Shader::ShaderProgram> m_opaqueFallbackProgram;
    std::shared_ptr<Shader::ShaderProgram> m_alphaFallbackProgram;
    std::shared_ptr<Shader::ShaderProgram> m_additiveFallbackProgram;

    BufferHandle m_instanceStorageBuffer = kInvalidBufferHandle;
    std::size_t m_instanceStorageCapacity = 0U;
    BufferHandle m_volumeStorageBuffer=kInvalidBufferHandle;
    std::size_t m_volumeStorageCapacity=0U;
    bool m_volumeUploadReady=false;
    BufferHandle m_dummyVertexBuffer = kInvalidBufferHandle;
    BufferHandle m_quadIndexBuffer = kInvalidBufferHandle;
    BufferHandle m_indirectDrawBuffer = kInvalidBufferHandle;
    std::size_t m_indirectDrawCapacity = 0U;

    BufferHandle m_fallbackVertexBuffer = kInvalidBufferHandle;
    std::size_t m_fallbackVertexCapacity = 0U;
    BufferHandle m_ribbonVertexBuffer = kInvalidBufferHandle;
    std::size_t m_ribbonVertexCapacity = 0U;
    SamplerHandle m_albedoSampler = kInvalidSamplerHandle;
    SamplerHandle m_depthSampler = kInvalidSamplerHandle;

    std::vector<VfxSpriteBatch> m_preparedBatches;
    std::vector<VfxScatteringLight> m_preparedVolumeKeys;
    std::vector<VfxGpuSpriteBatch> m_preparedGpuBatches;
    std::vector<VfxGpuRibbonBatch> m_preparedGpuRibbons;
    std::vector<VfxRibbonBatch> m_preparedRibbons;
    std::vector<PreparedBatchRange> m_opaqueRanges;
    std::vector<PreparedBatchRange> m_translucentRanges;
    std::vector<PreparedRibbonRange> m_ribbonRanges;
    std::vector<VfxSpriteGpuInstance> m_stagingInstances;
    std::vector<std::array<float,4>> m_stagingVolumeFractions;
    std::vector<VfxSpriteFallbackVertex> m_stagingFallbackVertices;
    std::vector<VfxSpriteFallbackVertex> m_stagingRibbonVertices;
    std::vector<DrawIndexedIndirectCommand> m_stagingIndirectCommands;
    bool m_ssboUploadReady = false;
    bool m_indirectUploadReady = false;
    bool m_fallbackUploadReady = false;
    bool m_ribbonUploadReady = false;
};

} // namespace AE::Render
