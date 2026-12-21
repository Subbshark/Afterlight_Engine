// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <cstdint>

namespace ae::render {

/// A transfer started for a transient splitter size is usually obsolete by the
/// next frame. Prime on first use and resume once the new render extent repeats.
struct HostDepthExtent final {
    int width = 0;
    int height = 0;

    [[nodiscard]] constexpr bool ObserveResize(int nextWidth, int nextHeight) noexcept {
        const bool changed = width > 0 && height > 0 && (width != nextWidth || height != nextHeight);
        width = nextWidth;
        height = nextHeight;
        return changed;
    }
};

/// A moving Play overlay may not use an older authoring snapshot as scene depth.
[[nodiscard]] constexpr bool IsFreshPlayDepth(std::uint64_t capturedFrame, std::uint64_t currentFrame) noexcept {
    return capturedFrame != 0U && capturedFrame <= currentFrame && currentFrame - capturedFrame <= 2U;
}

/// A matching depth snapshot is an occlusion aid for editor gizmos, not the rendered scene.
/// Budget exports in rendered viewport frames, including when a stationary finger is held.
[[nodiscard]] constexpr bool ShouldExportHostDepth(bool hasUsableSnapshot, bool viewChanged,
                                                    bool pointerActive, std::uint64_t frame) noexcept {
    if (!hasUsableSnapshot) {
        return true; // Bootstrap/drain both asynchronous PBOs; also applies to resized targets.
    }
    const std::uint64_t period = viewChanged || pointerActive ? 8U : 32U;
    return frame % period == 0U;
}

} // namespace ae::render
