// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "vfx_gpu_emitter_simulation.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "logging_macros.h"
#include "vfx_gpu_compute_shaders.h"
#include "particle_render_bridge.h"
#include "matrix4x4.h"

namespace AE::Render {

VfxGpuEmitterSimulation::VfxGpuEmitterSimulation(IRenderDevice& device,
                                                 IComputeSystem& computeSystem) noexcept
    : m_device(device), m_computeSystem(computeSystem), m_ownedBuffers(device),
      m_buffers(&m_ownedBuffers) {}

VfxGpuEmitterSimulation::VfxGpuEmitterSimulation(IRenderDevice& device,
                                                 IComputeSystem& computeSystem,
                                                 VfxGpuEmitterBuffers& buffers) noexcept
    : m_device(device), m_computeSystem(computeSystem), m_ownedBuffers(device),
      m_buffers(&buffers) {}

VfxGpuEmitterSimulation::~VfxGpuEmitterSimulation() {
    DestroyPrograms();
}

bool VfxGpuEmitterSimulation::Initialize(const std::size_t initialCapacity,
                                         std::string* const outInfoLog) {
    if (IsReady()) {
        return m_buffers->EnsureCapacity(initialCapacity);
    }

    const RenderDeviceCapabilities capabilities = m_device.GetCapabilities();
    if (!m_device.IsUsable() || !m_device.GetBackendName().starts_with("OpenGL") ||
        capabilities.storageBuffers != RenderFeatureSupport::Native ||
        capabilities.retainedTextures != RenderFeatureSupport::Native) {
        const std::string message =
            "VFX GPU simulation currently requires desktop OpenGL 4.3+ with native storage "
            "buffers and retained buffer leases; this backend must use CPU fallback.";
        if (outInfoLog != nullptr) {
            *outInfoLog = message;
        }
        AE_WARNING("VfxGpuEmitterSimulation: {}", message);
        return false;
    }

    ComputeProgramDesc clearDesc;
    clearDesc.sourceCode = std::string(Shader::VfxGpu::kClearCounters);
    clearDesc.debugName = "VfxParticleCounterClear";
    m_clearProgram = m_computeSystem.CreateProgram(clearDesc, outInfoLog);
    if (m_clearProgram == kInvalidPipelineHandle) {
        return false;
    }

    ComputeProgramDesc simulationDesc;
    simulationDesc.sourceCode = std::string(Shader::VfxGpu::kSimulate);
    simulationDesc.debugName = "VfxParticleSimulation";
    m_simulationProgram = m_computeSystem.CreateProgram(simulationDesc, outInfoLog);
    if (m_simulationProgram == kInvalidPipelineHandle) {
        DestroyPrograms();
        return false;
    }

    if (!m_buffers->IsInitialized() && !m_buffers->Initialize(initialCapacity)) {
        DestroyPrograms();
        if (outInfoLog != nullptr) {
            *outInfoLog = "VFX GPU emitter storage allocation failed; keep this emitter on CPU.";
        }
        return false;
    }
    return true;
}

bool VfxGpuEmitterSimulation::EnableEvents(const VfxGpuEventRoutes& routes,std::string* error){
    if(!IsReady()||!routes.Enabled())return false;
    if(m_eventProgram==kInvalidPipelineHandle){
        ComputeProgramDesc desc;desc.sourceCode=std::string(Shader::VfxGpu::kSimulate);
        const auto line=desc.sourceCode.find('\n');
        if(line==std::string::npos)return false;
        desc.sourceCode.insert(line+1,"#define AE_VFX_GPU_EVENTS 1\n");
        desc.debugName="VfxParticleEventSimulation";
        m_eventProgram=m_computeSystem.CreateProgram(desc,error);
    }
    return m_eventProgram!=kInvalidPipelineHandle&&m_buffers->EnsureEventTable(routes,error);
}

bool VfxGpuEmitterSimulation::EnableFluid(std::string* error){
    if(!IsReady()||m_buffers->HasEvents())return false;
    if(m_fluidProgram==kInvalidPipelineHandle){
        ComputeProgramDesc desc;desc.sourceCode=std::string(Shader::VfxGpu::kFluidField);
        desc.debugName="VfxResidentFluidField";
        m_fluidProgram=m_computeSystem.CreateProgram(desc,error);
    }
    if(m_fluidProgram==kInvalidPipelineHandle)return false;
    if(m_fluidSimulation==kInvalidPipelineHandle){
        ComputeProgramDesc desc;desc.sourceCode=std::string(Shader::VfxGpu::kSimulate);
        const auto line=desc.sourceCode.find('\n');if(line==std::string::npos)return false;
        desc.sourceCode.insert(line+1,"#define AE_VFX_GPU_FLUID 1\n");
        desc.debugName="VfxParticleFluidSimulation";
        m_fluidSimulation=m_computeSystem.CreateProgram(desc,error);
    }
    return m_fluidSimulation!=kInvalidPipelineHandle&&m_buffers->EnsureFluidTable(error);
}

bool VfxGpuEmitterSimulation::IsReady() const noexcept {
    return m_device.IsUsable() && m_clearProgram != kInvalidPipelineHandle &&
           m_simulationProgram != kInvalidPipelineHandle &&
           m_computeSystem.IsProgramLive(m_clearProgram) &&
           m_computeSystem.IsProgramLive(m_simulationProgram) &&
           m_buffers->IsInitialized();
}

bool VfxGpuEmitterSimulation::Seed(
    const std::span<const VfxGpuParticleState> particles) {
    m_stepRecordedThisFrame = false;
    if (!IsReady() || !m_buffers->UploadInitialState(particles)) {
        return false;
    }
    m_scheduleState = {};
    m_pendingScheduleState = {};
    m_previousFluidSize=0U;m_nextFluidParity=0U;m_previousFluidOriginDx={};
    return true;
}

bool VfxGpuEmitterSimulation::SeedFromCpuState(
    const VFX::VfxEmitterState& state, std::string* const outInfoLog) {
    std::vector<VfxGpuParticleState> particles;
    std::string validationError;
    if (!ParticleRenderBridge::BuildGpuParticleSeed(state, particles, &validationError)) {
        if (outInfoLog != nullptr) {
            *outInfoLog = std::move(validationError);
        }
        return false;
    }
    if (!Seed(particles)) {
        if (outInfoLog != nullptr) {
            *outInfoLog = "GPU emitter rejected the validated CPU particle snapshot.";
        }
        return false;
    }
    if (outInfoLog != nullptr) {
        outInfoLog->clear();
    }
    return true;
}

bool VfxGpuEmitterSimulation::AppendDrawBatch(VfxDrawList& drawList,
                                                    VfxSpriteBatch appearance) {
    if (!IsReady() || !m_buffers->HasSeedState() || !m_stepRecordedThisFrame ||
        appearance.blend < 0 || appearance.blend > 2) {
        return false;
    }

    // GPU-owned particles do not carry CPU staging arrays. The shader writes its compacted
    // VfxSpriteGpuInstance records and indirect instance count directly into these buffers.
    appearance.instances.clear();
    appearance.sortDepths.clear();

    VfxGpuSpriteBatch batch;
    batch.appearance = std::move(appearance);
    batch.spriteInstanceBuffer = m_buffers->GetSpriteInstanceBuffer();
    batch.indirectDrawCommandBuffer = m_buffers->GetIndirectDrawCommandBuffer();
    batch.resourceLease = m_buffers->GetResourceLease();
    if (batch.appearance.blend == 1) {
        if (!m_buffers->EnsureAlphaSort()) return false;
        batch.alphaSort = m_buffers->GetAlphaSort();
        batch.particleBuffer = m_buffers->GetCurrentParticleBuffer();
    }
    if (batch.appearance.lighting!=0) {
        if(batch.appearance.lighting>3 || !m_buffers->EnsureLighting())return false;
        batch.lighting=m_buffers->GetLighting();
    }
    if (batch.spriteInstanceBuffer == kInvalidBufferHandle ||
        batch.indirectDrawCommandBuffer == kInvalidBufferHandle || !batch.resourceLease) {
        return false;
    }
    if (std::any_of(drawList.gpuSpriteBatches.begin(),drawList.gpuSpriteBatches.end(),
                    [&](const VfxGpuSpriteBatch& existing){
                        return existing.spriteInstanceBuffer==batch.spriteInstanceBuffer;
                    })) return false;
    drawList.gpuSpriteBatches.push_back(std::move(batch));
    return true;
}

bool VfxGpuEmitterSimulation::AppendRibbonBatch(VfxDrawList& drawList,VfxGpuRibbonBatch batch){
    if(!IsReady()||!m_buffers->HasSeedState()||!m_stepRecordedThisFrame||
       batch.appearance.blend<0||batch.appearance.blend>2||!m_buffers->EnsureRibbon())return false;
    batch.particleBuffer=m_buffers->GetCurrentParticleBuffer();
    batch.sourceDraw=m_buffers->GetIndirectDrawCommandBuffer();batch.resourceLease=m_buffers->GetResourceLease();
    batch.geometry=m_buffers->GetRibbon();
    if(!batch.geometry||!batch.resourceLease||batch.particleBuffer==kInvalidBufferHandle||batch.sourceDraw==kInvalidBufferHandle)return false;
    if(std::ranges::any_of(drawList.gpuRibbonBatches,[&](const auto& b){return b.particleBuffer==batch.particleBuffer;}))return false;
    drawList.gpuRibbonBatches.push_back(std::move(batch));return true;
}

bool VfxGpuEmitterSimulation::Step(ICommandBuffer& commands,
                                   const VfxGpuSimulationParams& params) {
    m_stepRecordedThisFrame = false;
    auto safe=params;
    if(m_buffers->HasFluid()){
        const auto n=safe.fluidMeta[0];safe.fluidMeta[2]=m_nextFluidParity;safe.fluidMeta[3]=1U;
        safe.fluidMeta[1]=m_previousFluidSize;
        safe.fluidPreviousOriginDx=m_previousFluidOriginDx;
        if(n!=m_previousFluidSize||n==0U||std::abs(safe.fluidOriginDx[3]-m_previousFluidOriginDx[3])>.001F)
            safe.fluidMeta[1]=0U;
        const Math::Vector3 delta{safe.fluidOriginDx[0]-m_previousFluidOriginDx[0],
            safe.fluidOriginDx[1]-m_previousFluidOriginDx[1],safe.fluidOriginDx[2]-m_previousFluidOriginDx[2]};
        const float extent=.5F*static_cast<float>(n)*safe.fluidOriginDx[3];
        if(Math::LengthSquared(delta)>extent*extent)safe.fluidMeta[1]=0U;
    }
    if (!IsReady() || !m_buffers->UploadParameters(safe)) return false;
    m_stepRecordedThisFrame =
        m_buffers->RecordStep(commands,m_computeSystem,m_clearProgram,
            m_buffers->HasEvents()?m_eventProgram:m_buffers->HasFluid()?m_fluidSimulation:m_simulationProgram,
            m_fluidProgram);
    if(m_stepRecordedThisFrame&&m_buffers->HasFluid()){
        m_previousFluidOriginDx=safe.fluidOriginDx;m_previousFluidSize=safe.fluidMeta[0];
        if(m_previousFluidSize)m_nextFluidParity=1U-m_nextFluidParity;
    }
    return m_stepRecordedThisFrame;
}

bool VfxGpuEmitterSimulation::StepScheduled(
    ICommandBuffer& commands,
    const VFX::VfxInstance& instance,
    const std::size_t emitterIndex,
    const float deltaSeconds,
    const float effectiveSpawnScale,
    std::string* const outInfoLog,
    const VFX::VfxOwner* const owner,
    const std::span<const VFX::VfxColliderVolume> colliders) {
    if (outInfoLog != nullptr) outInfoLog->clear();
    if (!IsReady() || !m_buffers->HasSeedState() || !instance.IsInitialized() ||
        emitterIndex >= instance.GetEmitterCount()) {
        if (outInfoLog != nullptr) {
            *outInfoLog = "Scheduled GPU VFX step requires ready seeded resources and a valid initialized emitter.";
        }
        return false;
    }

    const VFX::ParticleProgram& program = instance.GetProgram(emitterIndex);
    const VFX::VfxEmitterState& cpuState = instance.GetEmitterState(emitterIndex);
    m_pendingScheduleState = m_scheduleState;

    std::uint32_t spawnCount = 0U;
    const auto& tier=instance.GetScalability(owner ? owner->qualityLevel : 2U);
    const float spawnScale=effectiveSpawnScale*std::max(0.0F,tier.spawnScale);
    if (!BuildVfxGpuSpawnSchedule(
            program, cpuState, deltaSeconds, instance.GetDuration(), instance.IsLooping(),
            instance.IsStopped() || cpuState.completed, spawnScale,
            instance.GetParameters(), m_pendingScheduleState, spawnCount, outInfoLog)) {
        return false;
    }

    VfxGpuSimulationParams params{};
    if (!BuildVfxGpuSimulationParams(
            program, deltaSeconds, params, outInfoLog, instance.GetInstanceSeed(), spawnCount)) {
        return false;
    }
    if (!m_buffers->HasLifetimeTables()) {
        VfxGpuLifetimeTables tables;
        if (!BuildVfxGpuLifetimeTables(program,tables)||!m_buffers->UploadLifetimeTables(tables)) {
            if(outInfoLog) *outInfoLog="GPU lifetime table upload failed.";
            return false;
        }
    }
    params.updatePhaseSeconds=m_pendingScheduleState.emitterAgeSeconds;
    params.emitterStream=static_cast<std::uint32_t>(emitterIndex);
    params.qualityLevel=owner ? std::min<std::uint32_t>(owner->qualityLevel,2U) : 2U;
    if (tier.maxParticlesCap>0U) params.spawnCapacity=std::min(program.maxParticles,tier.maxParticlesCap);
    if (params.collisionMode==2U) {
        constexpr std::uint32_t limits[]{2000U,8000U,16384U};
        params.spawnCapacity=std::min(params.spawnCapacity==0U?program.maxParticles:params.spawnCapacity,
                                      limits[params.qualityLevel]);
    }
    if(params.collisionMode==2U||(params.updateFlags&(kVfxGpuObjectWake|kVfxGpuFluidFlow))!=0U) {
        if(colliders.size()>kVfxGpuMaxColliders) {
            if(outInfoLog)*outInfoLog="GPU collider snapshot exceeded its bounded capacity.";return false;
        }
        for(const auto& col:colliders) {
            if(!Math::IsFinite(col.center)||!Math::IsFinite(col.velocity))continue;
            // A malformed shape cannot be represented safely; the scene bridge normally emits
            // finite unit rotations and positive geometry. Ignore invalid records as the CPU sweep does.
            if(!Math::IsFinite(col.rotation)||!Math::IsFinite(col.halfExtents)||
               !std::isfinite(col.radius)||!std::isfinite(col.height))continue;
            const auto kind=static_cast<std::uint32_t>(col.kind);
            if(kind>2U)continue;
            auto& packed=params.colliders[params.colliderCount++];
            packed.centerKind={col.center.x,col.center.y,col.center.z,static_cast<float>(kind)};
            packed.rotation={col.rotation.x,col.rotation.y,col.rotation.z,col.rotation.w};
            packed.extentsRadius={col.halfExtents.x,col.halfExtents.y,col.halfExtents.z,col.radius};
            packed.velocityHeight={col.velocity.x,col.velocity.y,col.velocity.z,col.height};
            const auto angular=Math::IsFinite(col.angularVelocity)?col.angularVelocity:Math::Vector3{};
            packed.angularVelocity={angular.x,angular.y,angular.z,0.F};
        }
    }
    if (owner) {
        params.spawnPositionX=owner->position.x;
        params.spawnPositionY=owner->position.y;
        params.spawnPositionZ=owner->position.z;
        params.ownerRotationX=owner->rotation.x;params.ownerRotationY=owner->rotation.y;
        params.ownerRotationZ=owner->rotation.z;params.ownerRotationW=owner->rotation.w;
        params.ownerVelocity={owner->velocity.x,owner->velocity.y,owner->velocity.z,0.F};
        const Math::Vector3 velocity=Math::RotateVector(owner->rotation,
            {params.spawnVelocityX,params.spawnVelocityY,params.spawnVelocityZ});
        params.spawnVelocityX=velocity.x; params.spawnVelocityY=velocity.y; params.spawnVelocityZ=velocity.z;
    }
    if(m_buffers->HasFluid()){
        params.fluidControls[3]=std::fmod(params.updatePhaseSeconds*1.7F,6.2831853F);
        if(params.qualityLevel>0U&&instance.IsFluidFieldAllowed(emitterIndex)){
            const auto n=params.qualityLevel>=2U?12U:8U;
            const auto bounds=owner?instance.GetFixedBounds().Transform(Math::Matrix4x4::ComposeTrs(owner->position,owner->rotation,{1,1,1})):instance.GetFixedBounds();
            const auto center=bounds.GetCenter(),extents=bounds.GetExtents();
            if(Math::IsFinite(center)&&Math::IsFinite(extents)&&extents.x>0&&extents.y>0&&extents.z>0){
                const float extent=std::clamp(std::max({extents.x,extents.y,extents.z}),.25F,20.F);
                params.fluidMeta[0]=n;
                params.fluidOriginDx={center.x-extent,center.y-extent,center.z-extent,2.F*extent/static_cast<float>(n)};
            }
        }
    }
    if (!Step(commands, params)) {
        if (outInfoLog != nullptr) {
            *outInfoLog = "GPU VFX scheduled step could not upload parameters or record compute dispatches.";
        }
        return false;
    }

    std::swap(m_scheduleState, m_pendingScheduleState);
    if (outInfoLog != nullptr) outInfoLog->clear();
    return true;
}

bool VfxGpuEmitterSimulation::EnsureCapacity(const std::size_t capacity) {
    if (!IsReady()) {
        return false;
    }
    return m_buffers->EnsureCapacity(capacity);
}

BufferHandle VfxGpuEmitterSimulation::GetParticleBuffer() const noexcept {
    return m_buffers->GetCurrentParticleBuffer();
}

BufferHandle VfxGpuEmitterSimulation::GetIndirectDrawCommandBuffer() const noexcept {
    return m_buffers->GetIndirectDrawCommandBuffer();
}

BufferHandle VfxGpuEmitterSimulation::GetSpriteInstanceBuffer() const noexcept {
    return m_buffers->GetSpriteInstanceBuffer();
}

BufferHandle VfxGpuEmitterSimulation::GetCounterBuffer() const noexcept {
    return m_buffers->GetCurrentCounterBuffer();
}

std::size_t VfxGpuEmitterSimulation::GetCapacity() const noexcept {
    return m_buffers->GetCapacity();
}

const VfxGpuEmitterBufferDiagnostics& VfxGpuEmitterSimulation::GetDiagnostics() const noexcept {
    return m_buffers->GetDiagnostics();
}

bool VfxGpuEmitterSimulation::NeedsCompletionReadback(
    const VFX::VfxInstance& instance, const std::size_t emitterIndex) const noexcept {
    if (emitterIndex >= instance.GetEmitterCount()) {
        return false;
    }
    if (instance.IsStopped()) {
        return true;
    }
    return !instance.IsLooping() && m_scheduleState.initialized &&
           std::isfinite(instance.GetDuration()) &&
           m_scheduleState.emitterAgeSeconds >= std::max(0.0F, instance.GetDuration());
}

void VfxGpuEmitterSimulation::DestroyPrograms() noexcept {
    if(m_fluidProgram!=kInvalidPipelineHandle){m_computeSystem.DestroyProgram(m_fluidProgram);m_fluidProgram=kInvalidPipelineHandle;}
    if(m_fluidSimulation!=kInvalidPipelineHandle){m_computeSystem.DestroyProgram(m_fluidSimulation);m_fluidSimulation=kInvalidPipelineHandle;}
    if(m_eventProgram!=kInvalidPipelineHandle){m_computeSystem.DestroyProgram(m_eventProgram);m_eventProgram=kInvalidPipelineHandle;}
    if (m_clearProgram != kInvalidPipelineHandle) {
        m_computeSystem.DestroyProgram(m_clearProgram);
        m_clearProgram = kInvalidPipelineHandle;
    }
    if (m_simulationProgram != kInvalidPipelineHandle) {
        m_computeSystem.DestroyProgram(m_simulationProgram);
        m_simulationProgram = kInvalidPipelineHandle;
    }
}

} // namespace AE::Render
