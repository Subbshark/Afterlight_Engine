// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_play_presentation.h"

#include <algorithm>
#include <cmath>

namespace AE::Editor {

PlayPresentation ResolvePlayPresentation(const std::int64_t preference, const bool singleSurface) noexcept {
    if (preference == static_cast<std::int64_t>(PlayPresentation::Fullscreen))
        return singleSurface ? PlayPresentation::Maximized : PlayPresentation::Fullscreen;
    if (preference == static_cast<std::int64_t>(PlayPresentation::Maximized))
        return PlayPresentation::Maximized;
    return PlayPresentation::Embedded;
}

PlayArea FitPlayArea(PlayArea area, const PlayAspect aspect) noexcept {
    if (!std::isfinite(area.w) || !std::isfinite(area.h) || area.w <= 0.F || area.h <= 0.F)
        return {area.x, area.y, 0.F, 0.F};
    if (aspect == PlayAspect::Fill) return area;
    const float ratio = aspect == PlayAspect::Landscape ? 16.F / 9.F : 9.F / 16.F;
    const float w = std::min(area.w, area.h * ratio);
    const float h = std::min(area.h, area.w / ratio);
    return {area.x + (area.w-w)*.5F, area.y + (area.h-h)*.5F, w, h};
}

bool ShowPlayControls(const bool focused, const bool captured, const bool paused,
                      const bool pointerAtTop, const bool reveal) noexcept {
    return focused && !captured && (paused || pointerAtTop || reveal);
}

} // namespace AE::Editor
