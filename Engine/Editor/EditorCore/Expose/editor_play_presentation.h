// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include <cstdint>

namespace AE::Editor {

enum class PlayPresentation : std::int64_t { Embedded = 0, Maximized = 1, Fullscreen = 3 };
enum class PlayAspect : std::uint8_t { Fill, Landscape, Portrait };

struct PlayArea final {
    float x = 0.F, y = 0.F, w = 0.F, h = 0.F;
};

[[nodiscard]] PlayPresentation ResolvePlayPresentation(std::int64_t preference, bool singleSurface) noexcept;
[[nodiscard]] PlayArea FitPlayArea(PlayArea available, PlayAspect aspect) noexcept;
[[nodiscard]] bool ShowPlayControls(bool focused, bool captured, bool paused, bool pointerAtTop, bool reveal) noexcept;

} // namespace AE::Editor
