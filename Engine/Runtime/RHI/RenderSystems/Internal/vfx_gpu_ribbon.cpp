// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_gpu_ribbon.h"
#include "vfx_gpu_compute_shaders.h"
#include "vfx_gpu_emitter_buffers.h"
#include "vfx_sprite_renderer.h"
#include <algorithm>
#include <span>

namespace AE::Render {
VfxGpuRibbon::~VfxGpuRibbon(){if(m_pipeline!=kInvalidPipelineHandle)m_device.DestroyPipeline(m_pipeline);}
bool VfxGpuRibbon::Initialize(std::size_t capacity,std::string* error){
    const auto reject=[&](const char* message){if(error)*error=message;return false;};
    if(error)error->clear();
    if(m_capacity)return capacity==m_capacity;
    const auto caps=m_device.GetCapabilities();
    if(!capacity||capacity>kVfxGpuRibbonMaxCapacity||!m_device.IsUsable()||
       !m_device.GetBackendName().starts_with("OpenGL")||caps.storageBuffers!=RenderFeatureSupport::Native||
       caps.retainedTextures!=RenderFeatureSupport::Native||caps.memoryBarriers!=RenderFeatureSupport::Native)
        return reject("GPU ribbons require bounded native desktop compute.");
    ShaderDesc desc;desc.stage=ShaderStage::Compute;desc.sourceCode=std::string(Shader::VfxGpu::kBuildRibbon);
    auto shader=m_device.CreateShader(desc,error);if(shader==kInvalidShaderHandle)return false;
    m_pipeline=m_device.CreateComputePipeline(ComputePipelineDesc{shader},error);m_device.DestroyShader(shader);
    if(m_pipeline==kInvalidPipelineHandle)return false;
    m_segments=m_device.CreateBuffer(BufferDesc{capacity*sizeof(VfxGpuRibbonSegment),BufferUsage::Storage,BufferMemory::DeviceLocal,BufferUpdateFrequency::Dynamic});
    m_draw=m_device.CreateBuffer(BufferDesc{sizeof(DrawIndexedIndirectCommand),BufferUsage::IndirectStorage,BufferMemory::DeviceLocal,BufferUpdateFrequency::Dynamic});
    m_params=m_device.CreateBuffer(BufferDesc{sizeof(VfxGpuRibbonParams),BufferUsage::Storage,BufferMemory::Upload,BufferUpdateFrequency::Dynamic});
    if(m_segments!=kInvalidBufferHandle&&m_draw!=kInvalidBufferHandle&&m_params!=kInvalidBufferHandle)
        m_lease=m_device.AdoptTransientBuffers({m_segments,m_draw,m_params});
    if(!m_lease){
        for(auto b:{m_segments,m_draw,m_params})if(b!=kInvalidBufferHandle)m_device.DestroyBuffer(b);
        m_segments=m_draw=m_params=kInvalidBufferHandle;m_device.DestroyPipeline(m_pipeline);m_pipeline=kInvalidPipelineHandle;
        return reject("GPU ribbon scratch allocation failed; retain CPU ownership.");
    }
    m_capacity=capacity;return true;
}
bool VfxGpuRibbon::Prepare(BufferHandle particles,BufferHandle sourceDraw,const std::shared_ptr<void>& lease,
    const VfxSpriteFrameContext& view,float width,float tileLength,std::uint32_t trailLength){
    if(!m_lease||!lease||!m_device.IsUsable()||particles==sourceDraw||sourceDraw==m_draw||particles==m_segments)return false;
    BufferDesc p,d;
    if(m_device.GetBufferDesc(particles,p)!=RenderOperationResult::Success||p.usage!=BufferUsage::Storage||
       p.sizeBytes<m_capacity*sizeof(VfxGpuParticleState)||m_device.GetBufferDesc(sourceDraw,d)!=RenderOperationResult::Success||
       d.usage!=BufferUsage::IndirectStorage||d.sizeBytes<sizeof(DrawIndexedIndirectCommand))return false;
    VfxGpuRibbonParams params;
    const auto camera=Math::IsFinite(view.cameraPosition)?view.cameraPosition:Math::Vector3{};
    const auto forward=Math::IsFinite(view.cameraForward)&&Math::LengthSquared(view.cameraForward)>1e-6F?
        Math::Normalize(view.cameraForward):Math::Vector3{0,0,-1};
    params.camera={camera.x,camera.y,camera.z,0};params.forward={forward.x,forward.y,forward.z,0};
    params.dimensions={std::isfinite(width)?std::max(width,.01F):.01F,std::isfinite(tileLength)?std::max(tileLength,.05F):.05F,0,0};
    params.controls[0]=static_cast<std::uint32_t>(m_capacity);
    params.controls[1]=std::clamp(trailLength,2U,static_cast<std::uint32_t>(kVfxGpuRibbonMaxCapacity));
    if(!m_device.UpdateBuffer(m_params,std::as_bytes(std::span{&params,1U})))return false;
    const auto barrier=MemoryBarrierMask::ShaderStorage|MemoryBarrierMask::IndirectCommands;
    auto cmd=m_device.CreateCommandBuffer();
    if(!cmd||cmd->GetMemoryBarrierSupport()!=RenderFeatureSupport::Native||
       cmd->MemoryBarrier(barrier)!=RenderOperationResult::Success)return false;
    cmd->RetainResources(lease);cmd->RetainResources(m_lease);cmd->BindPipeline(m_pipeline);
    cmd->BindStorageBuffer(particles,0);cmd->BindStorageBuffer(sourceDraw,1);cmd->BindStorageBuffer(m_segments,2);
    cmd->BindStorageBuffer(m_draw,3);cmd->BindStorageBuffer(m_params,4);cmd->Dispatch(1,1,1);
    if(cmd->MemoryBarrier(barrier)!=RenderOperationResult::Success)return false;
    m_device.Submit(std::move(cmd));return true;
}
std::string BuildVfxGpuRibbonShader(std::string_view source,bool vertexFallback){
    const auto begin=source.find("#ifdef VERTEX_SHADER"),end=source.find("#ifdef FRAGMENT_SHADER");
    if(begin==std::string_view::npos||end==std::string_view::npos||begin>=end)return {};
    constexpr std::string_view vertex=R"GLSL(#ifdef VERTEX_SHADER
struct RibbonSegment {vec4 startU,endU,sideWidth,color0,color1,endWidthFrames;};
layout(std430,binding=0) readonly buffer RibbonSegments {RibbonSegment segments[];};
uniform mat4 uViewProjection;
out vec2 vCornerUv;out vec4 vColor;out vec3 vWorldPosition;out float vFrame;
void main(){
    RibbonSegment s=segments[gl_InstanceID];
    int corner=gl_VertexID%6;
    bool atEnd=corner==2||corner==4||corner==5;
    bool positive=corner==1||corner==2||corner==4;
    vec4 p=atEnd?s.endU:s.startU;
    float w=atEnd?s.endWidthFrames.x:s.sideWidth.w;
    vWorldPosition=p.xyz+(positive?1.0:-1.0)*s.sideWidth.xyz*w;
    vCornerUv=vec2(p.w,positive?1.0:0.0);
    vColor=atEnd?s.color1:s.color0;
    vFrame=atEnd?s.endWidthFrames.z:s.endWidthFrames.y;
    gl_Position=uViewProjection*vec4(vWorldPosition,1.0);
}
#endif
)GLSL";
    std::string result=vertexFallback?std::string(source):
        std::string(source.substr(0,begin))+std::string(vertex)+std::string(source.substr(end));
    auto replace=[&](std::string_view from,std::string_view to){
        auto at=result.find(from);if(at==std::string::npos||result.find(from,at+from.size())!=std::string::npos)return false;
        result.replace(at,from.size(),to);return true;};
    if(!replace("vec2 uv0 = ComputeFlipbookUv(vCornerUv, frame0, rows, cols);",
                "vec2 uv0 = vec2(fract(vCornerUv.x),clamp(vCornerUv.y,0.0,1.0));")||
       !replace("vec2 uv1 = ComputeFlipbookUv(vCornerUv, frame1, rows, cols);",
                "vec2 uv1 = uv0;"))return {};
    const auto shapeStart=result.find("    if (albedoDims.x <= 1 && albedoDims.y <= 1) {");
    const auto shapeEnd=result.find("    vec4 base = texSample * vColor * uMaterialTint;",shapeStart);
    if(shapeStart==std::string::npos||shapeEnd==std::string::npos)return {};
    result.replace(shapeStart,shapeEnd-shapeStart,R"GLSL(    if(albedoDims.x<=1&&albedoDims.y<=1){
        float across=abs(vCornerUv.y*2.0-1.0);
        texSample.a*=1.0-smoothstep(0.45,1.0,across);
    }

)GLSL");
    return result;
}
}
