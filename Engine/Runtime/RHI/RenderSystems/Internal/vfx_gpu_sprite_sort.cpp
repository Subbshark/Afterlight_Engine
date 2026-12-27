// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_gpu_sprite_sort.h"

#include <span>
#include <utility>

#include "vfx_gpu_compute_shaders.h"
#include "vfx_gpu_emitter_buffers.h"
#include "vfx_draw_list.h"

namespace AE::Render {

VfxGpuSpriteSort::~VfxGpuSpriteSort() {
    if (m_pipeline != kInvalidPipelineHandle) m_device.DestroyPipeline(m_pipeline);
}

bool VfxGpuSpriteSort::Initialize(std::size_t capacity, std::string* outError) {
    const auto reject = [&](const char* message) {
        if (outError) *outError = message;
        return false;
    };
    if (outError) outError->clear();
    if (m_capacity != 0U) return capacity == m_capacity;
    const auto caps = m_device.GetCapabilities();
    if (capacity == 0U || capacity > kVfxGpuAlphaSortMaxCapacity ||
        !m_device.IsUsable() || !m_device.GetBackendName().starts_with("OpenGL") ||
        caps.storageBuffers != RenderFeatureSupport::Native ||
        caps.retainedTextures != RenderFeatureSupport::Native ||
        caps.memoryBarriers != RenderFeatureSupport::Native) {
        return reject("GPU alpha sorting requires bounded native desktop OpenGL compute; keep this emitter on CPU.");
    }
    ShaderDesc desc;
    desc.stage = ShaderStage::Compute;
    desc.sourceCode = std::string(Shader::VfxGpu::kSortSprites);
    const ShaderHandle shader = m_device.CreateShader(desc, outError);
    if (shader == kInvalidShaderHandle) return false;
    m_pipeline = m_device.CreateComputePipeline(ComputePipelineDesc{shader}, outError);
    m_device.DestroyShader(shader);
    if (m_pipeline == kInvalidPipelineHandle) return false;

    BufferDesc output;
    output.sizeBytes = capacity * sizeof(VfxSpriteGpuInstance);
    output.usage = BufferUsage::Storage;
    output.memory = BufferMemory::DeviceLocal;
    output.updateFrequency = BufferUpdateFrequency::Dynamic;
    m_output = m_device.CreateBuffer(output);
    BufferDesc params;
    params.sizeBytes = sizeof(VfxGpuSpriteSortParams);
    params.usage = BufferUsage::Storage;
    params.memory = BufferMemory::Upload;
    params.updateFrequency = BufferUpdateFrequency::Dynamic;
    m_params = m_device.CreateBuffer(params);
    if (m_output != kInvalidBufferHandle && m_params != kInvalidBufferHandle)
        m_lease = m_device.AdoptTransientBuffers({m_output, m_params});
    if (!m_lease) {
        if (m_output != kInvalidBufferHandle) m_device.DestroyBuffer(m_output);
        if (m_params != kInvalidBufferHandle) m_device.DestroyBuffer(m_params);
        m_output = m_params = kInvalidBufferHandle;
        m_device.DestroyPipeline(m_pipeline);
        m_pipeline = kInvalidPipelineHandle;
        return reject("GPU alpha sort could not allocate retained view scratch; keep this emitter on CPU.");
    }

    m_capacity = capacity;
    return true;
}

bool VfxGpuSpriteSort::Prepare(BufferHandle particles, BufferHandle sprites, BufferHandle indirect,
                               const std::shared_ptr<void>& sourceLease,
                               const Math::Vector3& cameraPosition, const Math::Vector3& cameraForward) {
    if (!m_lease || !sourceLease || m_pipeline == kInvalidPipelineHandle ||
        !m_device.IsUsable() || sprites == m_output || particles == sprites ||
        indirect == particles || indirect == sprites) return false;
    const auto valid = [&](BufferHandle handle, BufferUsage usage, std::size_t bytes) {
        BufferDesc desc;
        return m_device.GetBufferDesc(handle, desc) == RenderOperationResult::Success &&
               desc.usage == usage && desc.sizeBytes >= bytes;
    };
    if (!valid(particles, BufferUsage::Storage, m_capacity * sizeof(VfxGpuParticleState)) ||
        !valid(sprites, BufferUsage::Storage, m_capacity * sizeof(VfxSpriteGpuInstance)) ||
        !valid(indirect, BufferUsage::IndirectStorage, sizeof(DrawIndexedIndirectCommand))) return false;
    const auto pos = Math::IsFinite(cameraPosition) ? cameraPosition : Math::Vector3{};
    const bool hasForward = Math::IsFinite(cameraForward) && Math::LengthSquared(cameraForward) > 1e-8F;
    const auto forward = hasForward ? Math::Normalize(cameraForward) : Math::Vector3{};
    VfxGpuSpriteSortParams params;
    params.cameraPosition = {pos.x, pos.y, pos.z, 0.F};
    params.cameraForward = {forward.x, forward.y, forward.z, hasForward ? 1.F : 0.F};
    params.capacityVersion[0] = static_cast<std::uint32_t>(m_capacity);
    if (!m_device.UpdateBuffer(m_params, std::as_bytes(std::span{&params, 1U}))) return false;
    auto commands = m_device.CreateCommandBuffer();
    if (!commands || commands->GetMemoryBarrierSupport() != RenderFeatureSupport::Native) return false;
    const auto barrier = MemoryBarrierMask::ShaderStorage | MemoryBarrierMask::IndirectCommands;
    if (commands->MemoryBarrier(barrier) != RenderOperationResult::Success) return false;
    commands->RetainResources(sourceLease);
    commands->RetainResources(m_lease);
    commands->BindPipeline(m_pipeline);
    commands->BindStorageBuffer(particles, 0U);
    commands->BindStorageBuffer(sprites, 1U);
    commands->BindStorageBuffer(indirect, 2U);
    commands->BindStorageBuffer(m_output, 3U);
    commands->BindStorageBuffer(m_params, 4U);
    commands->Dispatch(1U, 1U, 1U);
    if (commands->MemoryBarrier(barrier) != RenderOperationResult::Success) return false;
    m_device.Submit(std::move(commands));
    ++m_dispatchCount;
    return true;
}

} // namespace AE::Render
