// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "i_render_device.h"
#include "vector3.h"

namespace AE::Render {

inline constexpr std::size_t kVfxGpuAlphaSortMaxCapacity = 4096U;

// Version 1 view-dependent rendering ABI. This does not change the simulation ABI.
struct alignas(16) VfxGpuSpriteSortParams final {
    std::array<float, 4> cameraPosition{};
    std::array<float, 4> cameraForward{};
    std::array<std::uint32_t, 4> capacityVersion{0U, 1U, 0U, 0U};
};
static_assert(sizeof(VfxGpuSpriteSortParams) == 48U);
static_assert(offsetof(VfxGpuSpriteSortParams, cameraForward) == 16U);
static_assert(offsetof(VfxGpuSpriteSortParams, capacityVersion) == 32U);

/// Per-emitter view scratch. Desktop OpenGL executes commands in order, so each
/// Prepare is followed by its view's draw before another view overwrites scratch.
/// The device must outlive this resource and all retained draw-list references.
class VfxGpuSpriteSort final {
public:
    explicit VfxGpuSpriteSort(IRenderDevice& device) noexcept : m_device(device) {}
    ~VfxGpuSpriteSort();
    VfxGpuSpriteSort(const VfxGpuSpriteSort&) = delete;
    VfxGpuSpriteSort& operator=(const VfxGpuSpriteSort&) = delete;

    [[nodiscard]] bool Initialize(std::size_t capacity, std::string* outError = nullptr);
    [[nodiscard]] bool Prepare(BufferHandle particles, BufferHandle sprites, BufferHandle indirect,
                               const std::shared_ptr<void>& sourceLease,
                               const Math::Vector3& cameraPosition, const Math::Vector3& cameraForward);
    [[nodiscard]] BufferHandle GetSortedBuffer() const noexcept { return m_output; }
    [[nodiscard]] std::size_t GetCapacity() const noexcept { return m_capacity; }
    [[nodiscard]] std::uint64_t GetDispatchCount() const noexcept { return m_dispatchCount; }

private:
    IRenderDevice& m_device;
    PipelineHandle m_pipeline = kInvalidPipelineHandle;
    BufferHandle m_output = kInvalidBufferHandle;
    BufferHandle m_params = kInvalidBufferHandle;
    std::shared_ptr<void> m_lease;
    std::size_t m_capacity = 0U;
    std::uint64_t m_dispatchCount = 0U;
};

} // namespace AE::Render
