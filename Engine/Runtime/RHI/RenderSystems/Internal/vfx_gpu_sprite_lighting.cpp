// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_gpu_sprite_lighting.h"
#include "vfx_gpu_compute_shaders.h"
#include "vfx_sprite_renderer.h"

#include <algorithm>
#include <span>
#include <utility>

namespace AE::Render {

VfxGpuSpriteLighting::~VfxGpuSpriteLighting() {
    if(m_pipeline!=kInvalidPipelineHandle)m_device.DestroyPipeline(m_pipeline);
}

bool VfxGpuSpriteLighting::Initialize(std::size_t capacity,std::string* outError) {
    const auto reject=[&](const char* message){if(outError)*outError=message;return false;};
    if(outError)outError->clear();
    if(m_capacity!=0U)return capacity==m_capacity;
    const auto caps=m_device.GetCapabilities();
    if(capacity==0U || capacity>kVfxGpuLightingMaxCapacity || !m_device.IsUsable() ||
       !m_device.GetBackendName().starts_with("OpenGL") ||
       caps.storageBuffers!=RenderFeatureSupport::Native ||
       caps.retainedTextures!=RenderFeatureSupport::Native ||
       caps.memoryBarriers!=RenderFeatureSupport::Native)
        return reject("GPU smoke lighting requires bounded native desktop compute; keep this emitter on CPU.");
    ShaderDesc desc;desc.stage=ShaderStage::Compute;
    desc.sourceCode=std::string(Shader::VfxGpu::kLightSprites);
    const auto shader=m_device.CreateShader(desc,outError);
    if(shader==kInvalidShaderHandle)return false;
    m_pipeline=m_device.CreateComputePipeline(ComputePipelineDesc{shader},outError);
    m_device.DestroyShader(shader);
    if(m_pipeline==kInvalidPipelineHandle)return false;
    BufferDesc output;output.sizeBytes=capacity*sizeof(VfxSpriteGpuInstance);
    output.usage=BufferUsage::Storage;output.memory=BufferMemory::DeviceLocal;
    output.updateFrequency=BufferUpdateFrequency::Dynamic;
    m_output=m_device.CreateBuffer(output);
    output.sizeBytes=(capacity+2U)*sizeof(std::array<float,4>);
    m_volume=m_device.CreateBuffer(output);
    BufferDesc params;params.sizeBytes=sizeof(VfxGpuSpriteLightingParams);
    params.usage=BufferUsage::Storage;params.memory=BufferMemory::Upload;
    params.updateFrequency=BufferUpdateFrequency::Dynamic;
    m_params=m_device.CreateBuffer(params);
    if(m_output!=kInvalidBufferHandle && m_params!=kInvalidBufferHandle && m_volume!=kInvalidBufferHandle)
        m_lease=m_device.AdoptTransientBuffers({m_output,m_params,m_volume});
    if(!m_lease){
        if(m_output!=kInvalidBufferHandle)m_device.DestroyBuffer(m_output);
        if(m_params!=kInvalidBufferHandle)m_device.DestroyBuffer(m_params);
        if(m_volume!=kInvalidBufferHandle)m_device.DestroyBuffer(m_volume);
        m_output=m_params=m_volume=kInvalidBufferHandle;
        m_device.DestroyPipeline(m_pipeline);m_pipeline=kInvalidPipelineHandle;
        return reject("GPU smoke lighting could not allocate retained view scratch; keep this emitter on CPU.");
    }
    m_capacity=capacity;return true;
}

bool VfxGpuSpriteLighting::Prepare(BufferHandle input,BufferHandle indirect,
    const std::shared_ptr<void>& sourceLease,const VfxSpriteFrameContext& view,std::int32_t mode) {
    if(!m_lease || !sourceLease || !m_device.IsUsable() || m_pipeline==kInvalidPipelineHandle ||
       input==m_output || input==indirect || (mode<1||mode>3))return false;
    BufferDesc src,draw;
    if(m_device.GetBufferDesc(input,src)!=RenderOperationResult::Success ||
       src.usage!=BufferUsage::Storage || src.sizeBytes<m_capacity*sizeof(VfxSpriteGpuInstance) ||
       m_device.GetBufferDesc(indirect,draw)!=RenderOperationResult::Success ||
       draw.usage!=BufferUsage::IndirectStorage || draw.sizeBytes<sizeof(DrawIndexedIndirectCommand))return false;
    VfxGpuSpriteLightingParams params;
    const auto position=Math::IsFinite(view.cameraPosition)?view.cameraPosition:Math::Vector3{};
    const auto ambient=Math::IsFinite(view.scatteringAmbient)?view.scatteringAmbient:Math::Vector3{.12F,.12F,.12F};
    params.cameraPosition={position.x,position.y,position.z,0.F};
    params.ambient={ambient.x,ambient.y,ambient.z,0.F};
    const auto count=std::min(view.scatteringLightCount,params.lights.size());
    params.controls={static_cast<std::uint32_t>(count),static_cast<std::uint32_t>(std::min<std::size_t>(view.scatteringLightBudget,4U)),
                     std::clamp(view.smokeGridResolution,4U,16U),std::clamp(view.smokeRaySteps,1U,8U)};
    params.meta[0]=static_cast<std::uint32_t>(m_capacity);params.meta[1]=static_cast<std::uint32_t>(mode);
    for(std::size_t i=0;i<count;++i) {
        const auto& l=view.scatteringLights[i];auto& p=params.lights[i];
        p.positionRange={l.position.x,l.position.y,l.position.z,l.range};
        p.directionCone={l.direction.x,l.direction.y,l.direction.z,l.coneCos};
        p.colorIntensity={l.color.x,l.color.y,l.color.z,l.intensity};
        p.flags[0]=l.directional?1U:0U;
    }
    if(!m_device.UpdateBuffer(m_params,std::as_bytes(std::span{&params,1U})))return false;
    auto cmd=m_device.CreateCommandBuffer();
    const auto barrier=MemoryBarrierMask::ShaderStorage|MemoryBarrierMask::IndirectCommands;
    if(!cmd || cmd->GetMemoryBarrierSupport()!=RenderFeatureSupport::Native ||
       cmd->MemoryBarrier(barrier)!=RenderOperationResult::Success)return false;
    cmd->RetainResources(sourceLease);cmd->RetainResources(m_lease);
    cmd->BindPipeline(m_pipeline);cmd->BindStorageBuffer(input,0U);cmd->BindStorageBuffer(indirect,1U);
    cmd->BindStorageBuffer(m_output,2U);cmd->BindStorageBuffer(m_params,3U);cmd->BindStorageBuffer(m_volume,4U);cmd->Dispatch(1U,1U,1U);
    if(cmd->MemoryBarrier(barrier)!=RenderOperationResult::Success)return false;
    m_device.Submit(std::move(cmd));++m_dispatchCount;return true;
}

} // namespace AE::Render
