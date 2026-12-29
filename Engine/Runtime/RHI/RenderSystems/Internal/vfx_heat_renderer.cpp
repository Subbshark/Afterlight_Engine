// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "vfx_heat_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "built_in_shaders.h"
#include "shader_program_desc.h"

namespace AE::Render {
namespace {
[[nodiscard]] Math::Vector4 Clip(const Math::Matrix4x4& m, const Math::Vector3& p) noexcept {
    const auto row=[&](int i){return m.m[i][0]*p.x+m.m[i][1]*p.y+m.m[i][2]*p.z+m.m[i][3];};
    return {row(0),row(1),row(2),row(3)};
}

[[nodiscard]] bool OutsideView(const VfxSpriteQuadCorners& corners, const VfxSpriteFrameContext& frame) noexcept {
    std::array<Math::Vector4,4> clip{};
    for (std::size_t i=0;i<clip.size();++i) clip[i]=Clip(frame.viewProjection,corners[i]);
    const auto all=[&](const auto& predicate){return std::all_of(clip.begin(),clip.end(),predicate);};
    if (all([](const auto& c){return c.w<=0.0F;})) return true;
    if (all([](const auto& c){return c.x < -c.w;}) || all([](const auto& c){return c.x > c.w;}) ||
        all([](const auto& c){return c.y < -c.w;}) || all([](const auto& c){return c.y > c.w;}) ||
        all([](const auto& c){return c.z > c.w;})) return true;
    return frame.depthNdcScale==1.0F ? all([](const auto& c){return c.z<0.0F;}) :
                                      all([](const auto& c){return c.z < -c.w;});
}
}

std::vector<VfxSpriteFallbackVertex> BuildVfxHeatVertices(
    std::span<const VfxHeatInstance> candidates, const VfxSpriteFrameContext& frame,
    std::size_t budget, float strengthScale) {
    if (!std::isfinite(strengthScale) || strengthScale<=0.0F) return {};
    budget=std::min(budget,kMaximumVfxHeatCandidatesPerFrame);
    struct VisibleHeat { VfxHeatInstance heat; VfxSpriteQuadCorners corners; float depth; };
    std::vector<VisibleHeat> visible;
    visible.reserve(std::min(candidates.size(),kMaximumVfxHeatCandidatesPerFrame));
    for (const auto& h : candidates.first(std::min(candidates.size(),kMaximumVfxHeatCandidatesPerFrame))) {
        if (!Math::IsFinite(h.position) || !std::isfinite(h.radius) || !(h.radius>0.0F) ||
            !std::isfinite(h.intensity) || !(h.intensity>0.0F) || !std::isfinite(h.opacity) ||
            !(h.opacity>0.0F) || !std::isfinite(h.turbulence) || !std::isfinite(h.phase) ||
            !std::isfinite(h.softDistance)) continue;
        const float radius=std::clamp(h.radius,0.02F,5.0F);
        const auto corners=ExpandVfxSpriteCorners(h.position,{radius*2.0F,radius*2.0F},0.0F,{},0,0.0F,
            {0.0F,1.0F,0.0F},frame.cameraPosition,frame.cameraRight,frame.cameraUp,frame.cameraForward);
        if (OutsideView(corners,frame)) continue;
        const float depth=Math::Dot(h.position-frame.cameraPosition,frame.cameraForward);
        if (!std::isfinite(depth)) continue;
        visible.push_back({h,corners,depth});
    }
    // Keep nearest visible effects first at the quality cap; composite back-to-front.
    std::stable_sort(visible.begin(),visible.end(),[](const auto& a,const auto& b){return a.depth<b.depth;});
    if (visible.size()>budget) visible.resize(budget);
    std::vector<VfxSpriteFallbackVertex> vertices;
    vertices.reserve(visible.size()*6U);
    constexpr std::array<unsigned,6> indices{0,1,2,0,2,3};
    constexpr std::array<Math::Vector2,4> uv{{{0.0F,1.0F},{1.0F,1.0F},{1.0F,0.0F},{0.0F,0.0F}}};
    for (auto it=visible.rbegin();it!=visible.rend();++it) {
        const auto& h=it->heat;
        for (const auto index:indices) {
            VfxSpriteFallbackVertex v{};
            v.position=it->corners[index];
            v.uv=uv[index];
            v.red=std::clamp(h.intensity*strengthScale,0.0F,20.0F);
            v.green=std::clamp(h.turbulence,0.05F,12.0F);
            v.blue=h.phase;
            v.alpha=std::clamp(h.opacity,0.0F,1.0F);
            v.frame=std::clamp(h.softDistance,0.0F,3.0F);
            vertices.push_back(v);
        }
    }
    return vertices;
}

void VfxHeatRenderer::Initialize(Shader::IShaderManager& shaderManager) {
    Shader::ShaderProgramStagesDesc desc;
    desc.vertexSource.stage=ShaderStage::Vertex;
    desc.vertexSource.virtualFilePath=std::string(Shader::BuiltIn::kVfxHeatDistortionVirtualPath);
    desc.vertexSource.embeddedFallbackSourceCode=std::string(Shader::BuiltIn::kVfxHeatDistortionSource);
    desc.vertexSource.extraDefines.push_back({"VERTEX_SHADER","1"});
    desc.fragmentSource.stage=ShaderStage::Fragment;
    desc.fragmentSource.virtualFilePath=desc.vertexSource.virtualFilePath;
    desc.fragmentSource.embeddedFallbackSourceCode=desc.vertexSource.embeddedFallbackSourceCode;
    desc.fragmentSource.extraDefines.push_back({"FRAGMENT_SHADER","1"});
    desc.vertexLayout={
        VertexAttribute{"POSITION",VertexAttributeFormat::Float3,offsetof(VfxSpriteFallbackVertex,position)},
        VertexAttribute{"TEXCOORD",VertexAttributeFormat::Float2,offsetof(VfxSpriteFallbackVertex,uv)},
        VertexAttribute{"COLOR",VertexAttributeFormat::Float4,offsetof(VfxSpriteFallbackVertex,red)},
        VertexAttribute{"TEXCOORD1",VertexAttributeFormat::Float2,offsetof(VfxSpriteFallbackVertex,frame)}};
    desc.vertexStride=sizeof(VfxSpriteFallbackVertex);
    desc.depthTestEnabled=false;
    desc.depthWriteEnabled=false;
    desc.cullMode=CullMode::None;
    desc.blendMode=PipelineBlendMode::PremultipliedAlpha;
    desc.debugName="VfxHeatDistortion";
    m_program=shaderManager.CreateProgramFromStages(desc);
}

void VfxHeatRenderer::Destroy(IRenderDevice& device) noexcept {
    m_program.reset();
    if (m_buffer!=kInvalidBufferHandle) device.DestroyBuffer(m_buffer);
    m_buffer=kInvalidBufferHandle;
    m_capacity=m_vertexCount=0U;
}

void VfxHeatRenderer::Prepare(IRenderDevice& device, std::span<const VfxHeatInstance> candidates,
                              const VfxSpriteFrameContext& frame, std::size_t budget, float strengthScale) {
    m_vertexCount=0U;
    if (candidates.empty() || budget==0U || frame.sceneDepthTexture==kInvalidTextureHandle) return;
    const auto vertices=BuildVfxHeatVertices(candidates,frame,budget,strengthScale);
    if (vertices.empty()) return;
    if (m_buffer==kInvalidBufferHandle || m_capacity<vertices.size()) {
        if (m_buffer!=kInvalidBufferHandle) device.DestroyBuffer(m_buffer);
        m_capacity=std::max<std::size_t>(vertices.size(),192U);
        m_buffer=device.CreateBuffer(BufferDesc{m_capacity*sizeof(VfxSpriteFallbackVertex),BufferUsage::Vertex,
            BufferMemory::Auto,BufferUpdateFrequency::Dynamic});
        if (m_buffer==kInvalidBufferHandle) {m_capacity=0U;return;}
    }
    if (device.UpdateBuffer(m_buffer,std::as_bytes(std::span<const VfxSpriteFallbackVertex>(vertices))))
        m_vertexCount=vertices.size();
}

bool VfxHeatRenderer::HasVisibleHeat() const noexcept {
    return m_vertexCount>0U && m_buffer!=kInvalidBufferHandle && m_program && m_program->IsValid();
}

std::size_t VfxHeatRenderer::Record(ICommandBuffer& commandBuffer,const VfxSpriteFrameContext& frame,
                                    TextureHandle backdrop,SamplerHandle colorSampler,SamplerHandle depthSampler) {
    if (!HasVisibleHeat() || backdrop==kInvalidTextureHandle || frame.sceneDepthTexture==kInvalidTextureHandle) return 0U;
    m_program->SetMatrix4x4("uViewProjection",frame.viewProjection);
    m_program->SetMatrix4x4("uInverseProjection",frame.inverseProjection);
    m_program->SetVector2("uInvViewportSize",{1.0F/static_cast<float>(std::max(1U,frame.viewportWidth)),
                                          1.0F/static_cast<float>(std::max(1U,frame.viewportHeight))});
    m_program->SetFloat("uDepthNdcScale",frame.depthNdcScale);
    m_program->SetFloat("uDepthNdcBias",frame.depthNdcBias);
    m_program->SetInt("uSceneColorTexture",0);
    m_program->SetInt("uSceneDepthTexture",1);
    m_program->ApplyTo(commandBuffer);
    commandBuffer.BindTexture(backdrop,0U);
    commandBuffer.BindTexture(frame.sceneDepthTexture,1U);
    if (colorSampler!=kInvalidSamplerHandle) commandBuffer.BindSampler(colorSampler,0U);
    if (depthSampler!=kInvalidSamplerHandle) commandBuffer.BindSampler(depthSampler,1U);
    commandBuffer.BindVertexBuffer(m_buffer);
    commandBuffer.Draw(static_cast<std::uint32_t>(m_vertexCount));
    return m_vertexCount/6U;
}

} // namespace AE::Render
