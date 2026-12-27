// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <vector>
#include "vfx_instance.h"
namespace AE::Render {
inline constexpr std::uint32_t kVfxGpuEventSourceCapacity=512U;
inline constexpr std::uint32_t kVfxGpuEventSourcesPerWorld=4U;
struct alignas(16) VfxGpuEventRoutes final {
    std::uint32_t collisionTarget=0U,collisionCount=0U,deathTarget=0U,deathCount=0U;
    [[nodiscard]] bool Enabled()const noexcept{return collisionCount||deathCount;}
    bool operator==(const VfxGpuEventRoutes&)const noexcept=default;
};
struct alignas(16) VfxGpuEventHeader final {
    std::uint32_t count=0U,overflow=0U,capacity=0U,version=1U;
    VfxGpuEventRoutes routes;
};
struct alignas(16) VfxGpuEventRecord final {
    std::array<float,4> position{};
    std::array<std::uint32_t,4> meta{}; // kind (1 collision,2 death), stable ID,target,count
};
static_assert(sizeof(VfxGpuEventHeader)==32U&&sizeof(VfxGpuEventRecord)==32U);
[[nodiscard]] bool BuildVfxGpuEventRoutes(const VFX::ParticleProgram&,VfxGpuEventRoutes&) noexcept;
[[nodiscard]] bool DecodeVfxGpuEvents(std::span<const VfxGpuEventRecord>,const VfxGpuEventRoutes&,
    std::vector<VFX::VfxSubEmitEvent>&);
}
