// Copyright (c) 2026 Westward Studio. All Rights Reserved.
//
// How big the level viewport's picture is drawn while the panels around it are resized: exactly the viewport's rect,
// every frame, as the Entity Editor's viewport always is. The picture is remade whenever the rect's size changes (while a
// divider drags too), so it is never a stretched or cropped picture of an older size, and its aspect always matches
// what the rect shows.

#pragma once

#include <algorithm>
#include <cmath>
#include <chrono>
#include "application_window_settings.h"
#include "editor_viewport_input.h"

namespace AE::Editor {

/// Resolve at the host, before sizing the target or mapping input. The opt-in
/// trial must never carry over from the authoring view to the game workspace.
[[nodiscard]] inline constexpr float ViewportProfileScale(const Platform::RendererProfile profile,
                                                          const bool authoringTrial) noexcept {
    switch (profile) {
        case Platform::RendererProfile::Compatibility: return authoringTrial ? 0.82F : 0.85F;
        case Platform::RendererProfile::Mobile: return authoringTrial ? 0.92F : 0.95F;
        default: return 1.0F;
    }
}

#if defined(__ANDROID__)
inline constexpr bool kViewportHostIsAndroid = true;
#else
inline constexpr bool kViewportHostIsAndroid = false;
#endif

// Keep the panel and its UI native-sized; bound only the image rendered behind it.
// A pixel budget, rather than per-axis limits, handles both landscape and portrait.
inline constexpr double kAndroidAuthoringViewportPixelBudget = 1280.0 * 720.0;

[[nodiscard]] inline float ResolveViewportRenderScale(
    const Platform::RendererProfile profile, const bool authoringTrial,
    const Math::Vector2& displayExtent, const float displayDpiScale, const bool androidAuthoring) noexcept {
    const float requested = ViewportProfileScale(profile, authoringTrial);
    if (!androidAuthoring ||
        (profile != Platform::RendererProfile::Compatibility &&
         profile != Platform::RendererProfile::Mobile) ||
        !(displayExtent.x > 0.0F && displayExtent.y > 0.0F) ||
        !std::isfinite(displayExtent.x) || !std::isfinite(displayExtent.y)) {
        return requested;
    }
    const double displayPixels = static_cast<double>(displayExtent.x) * displayExtent.y;
    const double budgetScale = std::sqrt(kAndroidAuthoringViewportPixelBudget / displayPixels);
    const float base = ViewportProfileScale(profile, false);
    if (budgetScale >= base) {
        return requested;
    }
    // Preserve the Level editor's separate lower-resolution trial even when capped.
    const float capped = static_cast<float>(budgetScale * (static_cast<double>(requested) / base));
    // Existing interaction code uses 0.25 as its lower DPI bound. With very low UI
    // zoom, prefer that bound over the budget so the gesture units still agree.
    const float interactionFloor =
        displayDpiScale > 0.0F && std::isfinite(displayDpiScale) ? 0.25F / displayDpiScale : 0.0F;
    return std::min(requested, std::max(capped, interactionFloor));
}

/// Asset editors display a native-size UI but only need a bounded scene texture.
/// Keep the same logical extent when the image is composited back into its panel.
[[nodiscard]] inline float PreviewPixelScale(const Math::Vector2& extent, float dpi, bool android) noexcept {
    if (!android || !(dpi > 0.0F) || !(extent.x > 0.0F) || !(extent.y > 0.0F)) return 1.0F;
    const double pixels = static_cast<double>(extent.x) * extent.y;
    const float scale = static_cast<float>(std::sqrt(kAndroidAuthoringViewportPixelBudget / pixels));
    return std::min(1.0F, std::max(0.25F / dpi, scale));
}

/// Respect the interaction code's minimum DPI even during camera motion.
[[nodiscard]] inline float ResolveMotionScale(float idleScale, float motionScale, float dpiScale) noexcept {
    if (motionScale >= 1.0F || !(dpiScale > 0.0F)) return idleScale;
    return std::min(idleScale, std::max(idleScale * motionScale, 0.25F / dpiScale));
}

/// Observe the previous rendered camera, including inertia. Require repeated missed
/// deadlines during motion and stay at one size until motion settles.
class ViewportMotionScale final {
public:
    using Clock = std::chrono::steady_clock;
    float Update(Clock::time_point now, bool moved, float refreshHz, Platform::RendererProfile profile) {
        const double interval = std::chrono::duration<double>(now - m_previous).count();
        if (profile != m_profile || std::abs(refreshHz - m_hz) > 0.5F || interval <= 0.0 || interval > 0.25) {
            *this = {};
        }
        m_previous = now;
        m_profile = profile;
        m_hz = refreshHz;
        if (now >= m_until) {
            m_reduced = false;
            m_misses = 0;
        }
        if (moved && refreshHz > 0.0F) {
            m_until = now + std::chrono::milliseconds(200);
            if (!m_reduced) {
                m_misses = interval <= 0.25 && interval * refreshHz > 1.15 ? m_misses + 1 : 0;
                m_reduced = m_misses >= 3;
            }
        }
        if (!m_reduced) return 1.0F;
        return profile == Platform::RendererProfile::Compatibility ? 0.80F : 0.85F;
    }

private:
    Clock::time_point m_previous{};
    Clock::time_point m_until{};
    Platform::RendererProfile m_profile{};
    float m_hz = 0;
    int m_misses = 0;
    bool m_reduced = false;
};

struct ViewportResizeInput final {
    /// The viewport's rect in UI units and the pixels each unit is drawn with (the render scale included).
    float rectWidth = 0.0F;
    float rectHeight = 0.0F;
    float pixelsPerUnit = 1.0F;
    /// The size the picture was last made at, in pixels (0: none yet).
    float lastWidth = 0.0F;
    float lastHeight = 0.0F;
};

struct ViewportResizePlan final {
    /// The picture to render, in pixels.
    float renderWidth = 1.0F;
    float renderHeight = 1.0F;
    /// The picture is remade at a new size (false: the last one is reused as it is).
    bool remake = true;
    /// What the picture covers of the rect, in UI units (the whole rect unless it is held at an older size).
    float shownWidth = 0.0F;
    float shownHeight = 0.0F;
};

[[nodiscard]] inline ViewportResizePlan PlanViewportResize(const ViewportResizeInput& in) {
    ViewportResizePlan plan;
    const float scale = in.pixelsPerUnit > 0.0F ? in.pixelsPerUnit : 1.0F;
    plan.renderWidth = std::max(1.0F, std::floor(in.rectWidth * scale));
    plan.renderHeight = std::max(1.0F, std::floor(in.rectHeight * scale));
    plan.remake = !(in.lastWidth == plan.renderWidth && in.lastHeight == plan.renderHeight);
    plan.shownWidth = in.rectWidth;
    plan.shownHeight = in.rectHeight;
    return plan;
}

/// Use the actual rounded target dimensions for interaction with the presented
/// image. Scalar gesture thresholds use the requested (isotropic) device scale,
/// while absolute positions and deltas map independently along each axis.
inline void MapViewportInputToRenderTarget(EditorViewportInput& input,
                                           const Math::Vector2& displayExtent,
                                           const ViewportResizePlan& plan,
                                           const float renderScale) noexcept {
    const float x = plan.renderWidth / (displayExtent.x > 0.0F ? displayExtent.x : 1.0F);
    const float y = plan.renderHeight / (displayExtent.y > 0.0F ? displayExtent.y : 1.0F);
    const auto scaled = [x, y](const Math::Vector2& value) {
        return Math::Vector2{value.x * x, value.y * y};
    };
    input.imageOrigin = scaled(input.imageOrigin);
    input.mousePos = scaled(input.mousePos);
    input.mouseDelta = scaled(input.mouseDelta);
    input.dpiScale *= renderScale;
    for (std::size_t i = 0; i < EditorViewportInput::kButtonCount; ++i) {
        input.pressPos[i] = scaled(input.pressPos[i]);
        input.dragDistance[i] *= renderScale;
    }
}

} // namespace AE::Editor
