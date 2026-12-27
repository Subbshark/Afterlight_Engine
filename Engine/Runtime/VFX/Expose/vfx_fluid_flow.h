// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include "aabb.h"
#include "vector3.h"

namespace AE::VFX {
struct VfxColliderVolume;
struct VfxFluidSource final {
    Math::Vector3 position{};
    Math::Vector3 velocity{};
    float heat{};
};
struct VfxFluidControls final {
    Math::Vector3 wind{};
    float buoyancy{1.5F};
    float turbulence{0.5F};
    float wakeStrength{3.0F};
};

/// Bounded, per-emitter world-space gas flow. Particles remain the visible carriers.
class VfxFluidFlow final {
public:
    void Reset() noexcept;
    void Step(float dt, const Math::Aabb& bounds, std::uint8_t quality,
              const VfxFluidControls& controls, std::span<const VfxFluidSource> sources,
              std::span<const VfxColliderVolume> colliders);
    [[nodiscard]] Math::Vector3 SampleVelocity(const Math::Vector3& position,
                                                const Math::Vector3& fallback) const noexcept;
    [[nodiscard]] float SampleHeat(const Math::Vector3& position) const noexcept;
    [[nodiscard]] std::size_t CellCount() const noexcept { return m_cells.size(); }
    [[nodiscard]] bool IsSolidAt(const Math::Vector3& position) const noexcept;
private:
    struct Cell { Math::Vector3 velocity{}; float heat{}; bool solid{}; };
    struct Grid { Math::Vector3 origin{}, spacing{}; int size{}; };
    [[nodiscard]] static Cell Sample(const Grid& grid, std::span<const Cell> cells,
                                     Math::Vector3 p, const Math::Vector3& fallback) noexcept;
    Grid m_grid{};
    std::vector<Cell> m_cells, m_next;
    std::vector<float> m_pressure, m_pressureNext, m_divergence, m_sourceHeat, m_sourceWeight;
    std::vector<Math::Vector3> m_sourceVelocity;
    float m_phase{};
};
} // namespace AE::VFX
