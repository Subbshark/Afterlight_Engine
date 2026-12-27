// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <memory>
#include <span>
#include <vector>

#include "vfx_sprite_renderer.h"

namespace AE::Render {

/// Builds a bounded set of visible camera-plane heat quads. No physics or scene-state writes.
[[nodiscard]] std::vector<VfxSpriteFallbackVertex> BuildVfxHeatVertices(
    std::span<const VfxHeatInstance> candidates, const VfxSpriteFrameContext& frame,
    std::size_t budget, float strengthScale);

/// A single shared scene-color refraction draw for local heat volumes.
class VfxHeatRenderer final {
public:
    void Initialize(Shader::IShaderManager& shaderManager);
    void Destroy(IRenderDevice& device) noexcept;
    void Prepare(IRenderDevice& device, std::span<const VfxHeatInstance> candidates,
                 const VfxSpriteFrameContext& frame, std::size_t budget, float strengthScale);
    [[nodiscard]] bool HasVisibleHeat() const noexcept;
    [[nodiscard]] std::size_t Record(ICommandBuffer& commandBuffer, const VfxSpriteFrameContext& frame,
                                     TextureHandle backdrop, SamplerHandle colorSampler,
                                     SamplerHandle depthSampler);
private:
    std::shared_ptr<Shader::ShaderProgram> m_program;
    BufferHandle m_buffer=kInvalidBufferHandle;
    std::size_t m_capacity=0U;
    std::size_t m_vertexCount=0U;
};

} // namespace AE::Render
