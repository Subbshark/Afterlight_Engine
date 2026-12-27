// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "i_render_device.h"

namespace AE::Render {

struct VfxSpriteFrameContext;
inline constexpr std::size_t kVfxGpuLightingMaxCapacity = 4096U;

struct alignas(16) VfxGpuSpriteLight final {
    std::array<float,4> positionRange{};
    std::array<float,4> directionCone{};
    std::array<float,4> colorIntensity{};
    std::array<std::uint32_t,4> flags{};
};
static_assert(sizeof(VfxGpuSpriteLight)==64U);

// V2 view lighting parameter block (adds a separate render-only key sidecar).
struct alignas(16) VfxGpuSpriteLightingParams final {
    std::array<float,4> cameraPosition{};
    std::array<float,4> ambient{};
    std::array<std::uint32_t,4> controls{}; // candidate count, budget, resolution, steps
    std::array<std::uint32_t,4> meta{0U,0U,2U,0U}; // capacity, mode, version, reserved
    std::array<VfxGpuSpriteLight,16> lights{};
};
static_assert(offsetof(VfxGpuSpriteLightingParams,lights)==64U);
static_assert(sizeof(VfxGpuSpriteLightingParams)==1088U);

/// Per-emitter render scratch for native desktop compute. Device outlives
/// resident draw-list references, just as for the alpha-sort resource.
class VfxGpuSpriteLighting final {
public:
    explicit VfxGpuSpriteLighting(IRenderDevice& device) noexcept : m_device(device) {}
    ~VfxGpuSpriteLighting();
    VfxGpuSpriteLighting(const VfxGpuSpriteLighting&)=delete;
    VfxGpuSpriteLighting& operator=(const VfxGpuSpriteLighting&)=delete;
    [[nodiscard]] bool Initialize(std::size_t capacity,std::string* outError=nullptr);
    [[nodiscard]] bool Prepare(BufferHandle input,BufferHandle indirect,
                               const std::shared_ptr<void>& sourceLease,
                               const VfxSpriteFrameContext& view,std::int32_t mode);
    [[nodiscard]] BufferHandle GetLitBuffer() const noexcept{return m_output;}
    [[nodiscard]] BufferHandle GetVolumeBuffer() const noexcept{return m_volume;}
    [[nodiscard]] std::uint64_t GetDispatchCount() const noexcept{return m_dispatchCount;}
private:
    IRenderDevice& m_device;
    PipelineHandle m_pipeline=kInvalidPipelineHandle;
    BufferHandle m_output=kInvalidBufferHandle,m_params=kInvalidBufferHandle,m_volume=kInvalidBufferHandle;
    std::shared_ptr<void> m_lease;
    std::size_t m_capacity=0U;
    std::uint64_t m_dispatchCount=0U;
};

} // namespace AE::Render
