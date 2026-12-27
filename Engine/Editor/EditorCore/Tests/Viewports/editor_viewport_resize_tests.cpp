// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <gtest/gtest.h>

#include "editor_frame_pacing.h"
#include "editor_viewport_resize.h"

namespace AE::Editor {
namespace {

TEST(ViewportResizeTest, SupplementaryPreviewsKeepAspectAndRespectInteractionDpi) {
    EXPECT_FLOAT_EQ(PreviewPixelScale({1920, 1080}, 2.0F, true), 2.0F / 3.0F);
    EXPECT_FLOAT_EQ(PreviewPixelScale({1080, 1920}, 2.0F, true), 2.0F / 3.0F);
    EXPECT_FLOAT_EQ(PreviewPixelScale({640, 480}, 1.0F, true), 1.0F);
    EXPECT_FLOAT_EQ(PreviewPixelScale({3840, 2160}, 2.0F, false), 1.0F);
    EXPECT_FLOAT_EQ(PreviewPixelScale({3840, 2160}, 0.5F, true), 0.5F);
}

TEST(EditorFramePacingTest, OnlyPacesEditingAndNeverCatchesUpAfterPause) {
    using namespace std::chrono_literals;
    EditorThermalPacing pacing;
    auto now = EditorThermalPacing::Clock::time_point{} + 1s;
    for (const int status : {-1, 0, 1}) {
        EXPECT_EQ(pacing.NextFrame(now, true, status), now);
        EXPECT_EQ(pacing.NextFrame(now, true, status), now);
    }
    for (const int status : {2, 3, 4, 5, 6}) {
        const auto interval = status == 2 ? 16666666ns : status == 3 ? 33333333ns : 66666666ns;
        now += 1s;
        EXPECT_EQ(pacing.NextFrame(now, true, status), now);
        EXPECT_EQ(pacing.NextFrame(now + 1ms, true, status), now + interval);
        now += 5s;
        EXPECT_EQ(pacing.NextFrame(now, true, status), now);
        EXPECT_EQ(pacing.NextFrame(now + 2ms, true, status), now + interval);
        EXPECT_EQ(pacing.NextFrame(now + 3ms, false, status), now + 3ms);
    }
}

TEST(ViewportResizeTest, MotionScaleRespectsMinimumInteractionDpi) {
    EXPECT_FLOAT_EQ(ResolveMotionScale(0.85F, 0.8F, 2.0F), 0.68F);
    EXPECT_FLOAT_EQ(ResolveMotionScale(0.55F, 0.8F, 0.5F), 0.50F);
    EXPECT_FLOAT_EQ(ResolveMotionScale(0.85F, 0.8F, 0.25F), 0.85F);
    EXPECT_FLOAT_EQ(ResolveMotionScale(0.85F, 0.8F, 0.0F), 0.85F);
}

TEST(ViewportResizeTest, ReducesOnlyAfterRepeatedMissesAndRestoresAfterMotion) {
    using namespace std::chrono_literals;
    using Profile = Platform::RendererProfile;
    for (auto profile : {Profile::Compatibility, Profile::Mobile, Profile::ForwardPlus}) {
        ViewportMotionScale scale;
        auto t = ViewportMotionScale::Clock::time_point{} + 10s;
        EXPECT_FLOAT_EQ(scale.Update(t, false, 120, profile), 1.0F);
        for (int i = 0; i < 10; ++i) {
            EXPECT_FLOAT_EQ(scale.Update(t += 8333us, true, 120, profile), 1.0F);
        }
        EXPECT_FLOAT_EQ(scale.Update(t += 17ms, true, 120, profile), 1.0F);
        EXPECT_FLOAT_EQ(scale.Update(t += 17ms, true, 120, profile), 1.0F);
        const float reduced = profile == Profile::Compatibility ? 0.80F : 0.85F;
        EXPECT_FLOAT_EQ(scale.Update(t += 17ms, true, 120, profile), reduced);
        EXPECT_FLOAT_EQ(scale.Update(t += 8ms, true, 120, profile), reduced);
        EXPECT_FLOAT_EQ(scale.Update(t + 199ms, false, 120, profile), reduced);
        EXPECT_FLOAT_EQ(scale.Update(t + 200ms, false, 120, profile), 1.0F);
    }
}

TEST(ViewportResizeTest, RefreshChangeAndIdleSpikesDoNotForceLowerResolution) {
    using namespace std::chrono_literals;
    ViewportMotionScale scale;
    auto t = ViewportMotionScale::Clock::time_point{} + 1s;
    const auto profile = Platform::RendererProfile::Mobile;
    for (int i = 0; i < 8; ++i) {
        EXPECT_FLOAT_EQ(scale.Update(t += 40ms, false, 90, profile), 1.0F);
    }
    for (int i = 0; i < 4; ++i) scale.Update(t += 17ms, true, 90, profile);
    EXPECT_FLOAT_EQ(scale.Update(t += 17ms, true, 60, profile), 1.0F);
    EXPECT_FLOAT_EQ(scale.Update(t += 500ms, true, 60, profile), 1.0F);
}

TEST(ViewportResizeTest, ThePictureIsAlwaysTheRectsExactSizeInPixels) {
    ViewportResizeInput in;
    in.rectWidth = 800.0F;
    in.rectHeight = 450.0F;
    in.pixelsPerUnit = 1.5F;
    in.lastWidth = 640.0F;
    in.lastHeight = 360.0F;
    const ViewportResizePlan plan = PlanViewportResize(in);
    EXPECT_EQ(plan.renderWidth, 1200.0F);
    EXPECT_EQ(plan.renderHeight, 675.0F);
    EXPECT_TRUE(plan.remake);
    EXPECT_EQ(plan.shownWidth, 800.0F);
    EXPECT_EQ(plan.shownHeight, 450.0F);
}

TEST(ViewportResizeTest, EveryChangeOfTheRectFollowsAtOnceWithTheAspectOfTheRect) {
    ViewportResizeInput in;
    in.pixelsPerUnit = 2.0F;
    in.lastWidth = 2400.0F;
    in.lastHeight = 1000.0F;
    // A divider dragged a little at a time: each step is the picture's size, never an older one.
    for (float width = 1000.0F; width > 700.0F; width -= 37.0F) {
        in.rectWidth = width;
        in.rectHeight = 500.0F;
        const ViewportResizePlan plan = PlanViewportResize(in);
        EXPECT_EQ(plan.renderWidth, std::floor(width * 2.0F));
        EXPECT_EQ(plan.renderHeight, 1000.0F);
        EXPECT_EQ(plan.shownWidth, width);
        EXPECT_EQ(plan.shownHeight, 500.0F);
        EXPECT_TRUE(plan.remake);
        in.lastWidth = plan.renderWidth;
        in.lastHeight = plan.renderHeight;
    }
}

TEST(ViewportResizeTest, ASizeThatDidNotChangeIsNotRemade) {
    ViewportResizeInput in;
    in.rectWidth = 640.0F;
    in.rectHeight = 360.0F;
    in.lastWidth = 640.0F;
    in.lastHeight = 360.0F;
    const ViewportResizePlan plan = PlanViewportResize(in);
    EXPECT_FALSE(plan.remake);
    EXPECT_EQ(plan.shownWidth, 640.0F);
}

TEST(ViewportResizeTest, ATinyRectIsNeverZero) {
    ViewportResizeInput in;
    in.rectWidth = 0.2F;
    in.rectHeight = 0.2F;
    const ViewportResizePlan plan = PlanViewportResize(in);
    EXPECT_GE(plan.renderWidth, 1.0F);
    EXPECT_GE(plan.renderHeight, 1.0F);
}

TEST(ViewportResizeTest, LowerResolutionTrialDoesNotReplaceProfileDefaults) {
    using Profile = Platform::RendererProfile;
    EXPECT_FLOAT_EQ(ViewportProfileScale(Profile::Compatibility, false), 0.85F);
    EXPECT_FLOAT_EQ(ViewportProfileScale(Profile::Compatibility, true), 0.82F);
    EXPECT_FLOAT_EQ(ViewportProfileScale(Profile::Mobile, false), 0.95F);
    EXPECT_FLOAT_EQ(ViewportProfileScale(Profile::Mobile, true), 0.92F);
    EXPECT_FLOAT_EQ(ViewportProfileScale(Profile::ForwardPlus, false), 1.0F);
    EXPECT_FLOAT_EQ(ViewportProfileScale(Profile::ForwardPlus, true), 1.0F);
}

TEST(ViewportResizeTest, FirstFrameAfterProfileSwitchMapsFarEdgeUsingRoundedTargetSize) {
    using Profile = Platform::RendererProfile;
    constexpr float dpi = 1.25F;
    constexpr Math::Vector2 origin{133.75F, 92.5F};
    ViewportResizeInput in{981.0F, 497.0F, 1.0F};
    for (const auto profile : {Profile::Compatibility, Profile::Mobile, Profile::ForwardPlus}) {
        for (const bool trial : {false, true}) {
            const Math::Vector2 extent{in.rectWidth * dpi, in.rectHeight * dpi};
            const float scale = ViewportProfileScale(profile, trial);
            in.pixelsPerUnit = dpi * scale;
            const auto plan = PlanViewportResize(in);
            EditorViewportInput input;
            input.dpiScale = dpi;
            input.imageOrigin = origin;
            input.mousePos = origin + extent * 0.999F;
            input.mouseDelta = {4.0F, 3.0F};
            input.pressPos[0] = input.mousePos - input.mouseDelta;
            input.dragDistance[0] = 5.0F;
            input.down[0] = true;
            MapViewportInputToRenderTarget(input, extent, plan, scale);
            EXPECT_NEAR(input.LocalMouse().x, plan.renderWidth * 0.999F, 0.001F);
            EXPECT_NEAR(input.LocalMouse().y, plan.renderHeight * 0.999F, 0.001F);
            const auto drag = input.DragDelta(EditorViewportInput::Button::Left);
            EXPECT_NEAR(drag.x, input.mouseDelta.x, 0.001F);
            EXPECT_NEAR(drag.y, input.mouseDelta.y, 0.001F);
            EXPECT_FLOAT_EQ(input.dragDistance[0], 5.0F * scale);
            EXPECT_FLOAT_EQ(input.dpiScale, dpi * scale);
            in.rectWidth -= 17.0F; // resize while switching profiles and trial settings
            in.lastWidth = plan.renderWidth;
            in.lastHeight = plan.renderHeight;
        }
    }
}

TEST(ViewportResizeTest, AndroidCapPreservesSmallViewsDesktopAndNonAuthoringProfiles) {
    using Profile = Platform::RendererProfile;
    for (const auto profile : {Profile::Mobile, Profile::Compatibility, Profile::ForwardPlus}) {
        for (const bool trial : {false, true}) {
            EXPECT_FLOAT_EQ(ResolveViewportRenderScale(profile, trial, {650.0F, 310.0F}, 1.0F, true),
                            ViewportProfileScale(profile, trial));
            EXPECT_FLOAT_EQ(ResolveViewportRenderScale(profile, trial, {2200.0F, 1300.0F}, 1.0F, false),
                            ViewportProfileScale(profile, trial));
        }
    }
    EXPECT_FLOAT_EQ(ResolveViewportRenderScale(Profile::ForwardPlus, true, {2200.0F, 1300.0F}, 1.0F, true),
                    1.0F);
}

TEST(ViewportResizeTest, AndroidCapKeepsAspectAndTheLevelTrialWhenBothAreLimited) {
    using Profile = Platform::RendererProfile;
    for (const auto profile : {Profile::Mobile, Profile::Compatibility}) {
        for (const Math::Vector2 extent : {Math::Vector2{2160.0F, 1080.0F}, {1080.0F, 2160.0F}}) {
            const float scale = ResolveViewportRenderScale(profile, false, extent, 1.0F, true);
            const auto plan = PlanViewportResize({extent.x, extent.y, scale});
            EXPECT_LE(plan.renderWidth * plan.renderHeight, kAndroidAuthoringViewportPixelBudget);
            EXPECT_NEAR(plan.renderWidth / plan.renderHeight, extent.x / extent.y, 0.003F);
            EXPECT_EQ(plan.shownWidth, extent.x);
            EXPECT_EQ(plan.shownHeight, extent.y);
            EXPECT_FALSE(PlanViewportResize(
                {extent.x, extent.y, scale, plan.renderWidth, plan.renderHeight}).remake);
            const float trial = ResolveViewportRenderScale(profile, true, extent, 1.0F, true);
            EXPECT_LT(trial, scale);
            EXPECT_NEAR(trial / scale,
                        ViewportProfileScale(profile, true) / ViewportProfileScale(profile, false), 1e-6F);
        }
    }
}

TEST(ViewportResizeTest, AndroidCapPreservesFarEdgePickingAndDragThresholdAtFractionalDpi) {
    using Profile = Platform::RendererProfile;
    constexpr float dpi = 1.25F;
    constexpr Math::Vector2 origin{133.75F, 92.5F};
    constexpr Math::Vector2 extent{1497.0F * dpi, 817.0F * dpi};
    const float scale = ResolveViewportRenderScale(Profile::Mobile, false, extent, dpi, true);
    ASSERT_LT(scale, ViewportProfileScale(Profile::Mobile, false));
    const auto plan = PlanViewportResize({1497.0F, 817.0F, dpi * scale});
    EditorViewportInput input;
    input.dpiScale = dpi;
    input.imageOrigin = origin;
    input.mousePos = origin + extent * 0.999F;
    input.mouseDelta = {4.0F, 3.0F};
    input.pressPos[0] = input.mousePos - input.mouseDelta;
    input.dragDistance[0] = 5.0F;
    input.down[0] = true;
    MapViewportInputToRenderTarget(input, extent, plan, scale);
    EXPECT_NEAR(input.LocalMouse().x, plan.renderWidth * 0.999F, 0.001F);
    EXPECT_NEAR(input.LocalMouse().y, plan.renderHeight * 0.999F, 0.001F);
    const auto drag = input.DragDelta(EditorViewportInput::Button::Left);
    EXPECT_NEAR(drag.x, input.mouseDelta.x, 0.001F);
    EXPECT_NEAR(drag.y, input.mouseDelta.y, 0.001F);
    EXPECT_NEAR(input.dragDistance[0] / input.dpiScale, 5.0F / dpi, 1e-5F);
}

TEST(ViewportResizeTest, AndroidCapPreservesInteractionDpiAtMinimumUiZoom) {
    using Profile = Platform::RendererProfile;
    constexpr float zoom = 0.4F;
    const float normal = ResolveViewportRenderScale(Profile::Mobile, false, {2600.0F, 1260.0F}, zoom, true);
    const float trial = ResolveViewportRenderScale(Profile::Mobile, true, {2600.0F, 1260.0F}, zoom, true);
    EXPECT_GE(normal * zoom, 0.25F);
    EXPECT_GE(trial * zoom, 0.25F);
    EXPECT_LE(trial, normal);
}

} // namespace
} // namespace AE::Editor
