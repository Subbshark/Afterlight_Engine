// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "editor_widget_safe_zone.h"
#include "prism/Core.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace AE::Editor {

enum class WidgetPhonePreview { Off, Compact, Tall, Landscape };

struct WidgetPhonePreset {
    WidgetPhonePreview id;
    const char* label;
    prism::Vec2 size;
    WidgetSafeZone guide;
};

// Generic comparison sizes, not a claim about any specific phone's cutout or DPI.
inline constexpr std::array kWidgetPhonePresets{
    WidgetPhonePreset{WidgetPhonePreview::Compact, "Compact portrait", {720.0F, 1280.0F}, WidgetSafeZone::PhonePortrait},
    WidgetPhonePreset{WidgetPhonePreview::Tall, "Tall portrait", {1080.0F, 2340.0F}, WidgetSafeZone::PhonePortrait},
    WidgetPhonePreset{WidgetPhonePreview::Landscape, "Landscape", {2340.0F, 1080.0F}, WidgetSafeZone::PhoneLandscape},
};

[[nodiscard]] inline const WidgetPhonePreset* FindWidgetPhonePreset(const WidgetPhonePreview id) noexcept {
    for (const auto& preset : kWidgetPhonePresets) {
        if (preset.id == id) return &preset;
    }
    return nullptr;
}

struct WidgetPhoneProjection {
    prism::Rect canvas;
    float scale = 0.0F;
};

/// Model Scale With Screen's centered uniform fit. The target is the visible phone frame, not
/// the authored resolution, and never becomes a new anchor/layout target.
[[nodiscard]] inline WidgetPhoneProjection ProjectWidgetOntoPhone(const prism::Rect& frame, const prism::Vec2 design) {
    if (!(frame.w > 0.0F && frame.h > 0.0F && design.x > 0.0F && design.y > 0.0F &&
          std::isfinite(frame.w) && std::isfinite(frame.h) && std::isfinite(design.x) && std::isfinite(design.y))) {
        return {};
    }
    const float scale = std::min(frame.w / design.x, frame.h / design.y);
    const float w = design.x * scale;
    const float h = design.y * scale;
    return {{frame.x + (frame.w - w) * 0.5F, frame.y + (frame.h - h) * 0.5F, w, h}, scale};
}

} // namespace AE::Editor
