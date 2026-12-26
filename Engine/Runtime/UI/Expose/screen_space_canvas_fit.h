// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

namespace AE::UI {

struct ScreenSpaceCanvasFit final {
    float scaleX;
    float scaleY;
    float offsetX;
    float offsetY;
};

/// Fit in presentation coordinates to preserve aspect on screen, then project into the UI
/// render target. Adaptive resolution can round the two target axes independently. Use the
/// same presentation-to-target factors as pointer input to keep visible and touch bounds aligned.
[[nodiscard]] inline std::optional<ScreenSpaceCanvasFit> ComputeScreenSpaceCanvasFit(
    const float width, const float height, const float referenceWidth, const float referenceHeight,
    const float presentationToTargetX, const float presentationToTargetY) noexcept {
    const auto positive = [](const float value) { return value > 0.0F && std::isfinite(value); };
    if (!positive(width) || !positive(height) || !positive(referenceWidth) || !positive(referenceHeight) ||
        !positive(presentationToTargetX) || !positive(presentationToTargetY)) {
        return std::nullopt;
    }
    const float fit = std::min(width / referenceWidth, height / referenceHeight);
    const ScreenSpaceCanvasFit result{
        fit * presentationToTargetX,
        fit * presentationToTargetY,
        (width - referenceWidth * fit) * 0.5F * presentationToTargetX,
        (height - referenceHeight * fit) * 0.5F * presentationToTargetY};
    if (!positive(result.scaleX) || !positive(result.scaleY) ||
        !std::isfinite(result.offsetX) || !std::isfinite(result.offsetY)) {
        return std::nullopt;
    }
    return result;
}

} // namespace AE::UI
