// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "screen_space_canvas_fit.h"

#include <limits>

#include <gtest/gtest.h>

#include "adaptive_render_resolution.h"
#include "android_surface_size.h"

namespace AE::UI::Tests {
namespace {

TEST(ScreenSpaceCanvasFitTest, AndroidAdaptiveTargetKeepsJoystickInsideDrawable) {
    constexpr Window::AdaptiveRenderResolutionLimits limits{
        Window::kMaximumAndroidSurfaceAxis, Window::kMaximumAndroidRenderTargetPixels};
    const auto target = Window::ComputeAdaptiveRenderResolution(1600U, 720U, limits);
    ASSERT_EQ(target.width, 1431U);
    ASSERT_EQ(target.height, 643U);
    constexpr float width = 1600.0F, height = 720.0F;
    const float projectX = static_cast<float>(target.width) / width;
    const float projectY = static_cast<float>(target.height) / height;
    const auto fit = ComputeScreenSpaceCanvasFit(width, height, 1920.0F, 1080.0F, projectX, projectY);
    ASSERT_TRUE(fit);
    // Bottom-left joystick on the shipped fixture: authored bounds [72, 798]..[282, 1008].
    EXPECT_NEAR((72.0F * fit->scaleX + fit->offsetX) / projectX, 208.0F, 0.01F);
    EXPECT_NEAR((798.0F * fit->scaleY + fit->offsetY) / projectY, 532.0F, 0.01F);
    EXPECT_NEAR((282.0F * fit->scaleX + fit->offsetX) / projectX, 348.0F, 0.01F);
    EXPECT_NEAR((1008.0F * fit->scaleY + fit->offsetY) / projectY, 672.0F, 0.01F);
}

TEST(ScreenSpaceCanvasFitTest, ContentAndTouchAgreeAcrossAspectRatiosAndDpi) {
    constexpr Window::AdaptiveRenderResolutionLimits limits{
        Window::kMaximumAndroidSurfaceAxis, Window::kMaximumAndroidRenderTargetPixels};
    for (const auto width : {720U, 1280U, 1600U, 1680U, 2560U}) {
        for (const float dpi : {1.0F, 1.5F, 2.0F}) {
            for (const double renderScale : {0.5, 1.0}) {
                SCOPED_TRACE(::testing::Message() << width << " @ " << dpi << " / " << renderScale);
                constexpr std::uint32_t height = 720U;
                const float widthPoints = static_cast<float>(width) / dpi;
                const float heightPoints = static_cast<float>(height) / dpi;
                const auto target = Window::ComputeAdaptiveRenderResolution(width, height, limits, renderScale);
                const float projectX = static_cast<float>(target.width) / widthPoints;
                const float projectY = static_cast<float>(target.height) / heightPoints;
                const auto fit = ComputeScreenSpaceCanvasFit(
                    widthPoints, heightPoints, 1920.0F, 1080.0F, projectX, projectY);
                ASSERT_TRUE(fit);
                EXPECT_GE(fit->offsetX, -0.001F);
                EXPECT_GE(fit->offsetY, -0.001F);
                EXPECT_LE(fit->offsetX + 1920.0F * fit->scaleX, static_cast<float>(target.width) + 0.001F);
                EXPECT_LE(fit->offsetY + 1080.0F * fit->scaleY, static_cast<float>(target.height) + 0.001F);
                EXPECT_NEAR(fit->scaleX / projectX, fit->scaleY / projectY, 0.00001F);
                const float touchPointX = (1700.0F * fit->scaleX + fit->offsetX) / projectX;
                const float touchPointY = (300.0F * fit->scaleY + fit->offsetY) / projectY;
                EXPECT_NEAR((touchPointX * projectX - fit->offsetX) / fit->scaleX, 1700.0F, 0.001F);
                EXPECT_NEAR((touchPointY * projectY - fit->offsetY) / fit->scaleY, 300.0F, 0.001F);
            }
        }
    }
}

TEST(ScreenSpaceCanvasFitTest, FitsWithinSubViewportAndPointerAccountsForItsOrigin) {
    // 800x600 output region in a 2x framebuffer; UI is drawn in region-local pixels.
    const auto fit = ComputeScreenSpaceCanvasFit(400.0F, 300.0F, 1280.0F, 720.0F, 2.0F, 2.0F);
    ASSERT_TRUE(fit);
    EXPECT_FLOAT_EQ(fit->scaleX, 0.625F);
    EXPECT_FLOAT_EQ(fit->scaleY, 0.625F);
    EXPECT_FLOAT_EQ(fit->offsetX, 0.0F);
    EXPECT_FLOAT_EQ(fit->offsetY, 75.0F);
    constexpr float regionOriginY = 60.0F;
    const float pointerY = (360.0F * fit->scaleY + fit->offsetY + regionOriginY) / 2.0F;
    EXPECT_FLOAT_EQ((pointerY * 2.0F - regionOriginY - fit->offsetY) / fit->scaleY, 360.0F);
}

TEST(ScreenSpaceCanvasFitTest, SkipsInvalidOrUnavailableMetrics) {
    EXPECT_FALSE(ComputeScreenSpaceCanvasFit(0.0F, 720.0F, 1280.0F, 720.0F, 1.0F, 1.0F));
    EXPECT_FALSE(ComputeScreenSpaceCanvasFit(1280.0F, 720.0F, 0.0F, 720.0F, 1.0F, 1.0F));
    EXPECT_FALSE(ComputeScreenSpaceCanvasFit(1280.0F, 720.0F, 1280.0F, 720.0F, 1.0F,
                                            std::numeric_limits<float>::infinity()));
    EXPECT_FALSE(ComputeScreenSpaceCanvasFit(1280.0F, 720.0F, 1280.0F, 720.0F,
                                            std::numeric_limits<float>::quiet_NaN(), 1.0F));
}

} // namespace
} // namespace AE::UI::Tests
