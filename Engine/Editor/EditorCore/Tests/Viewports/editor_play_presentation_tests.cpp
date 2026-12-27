// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_play_presentation.h"
#include <gtest/gtest.h>

namespace AE::Editor {
TEST(EditorPlayPresentation, ResolvesLegacyAndSingleSurfaceModes) {
    EXPECT_EQ(ResolvePlayPresentation(0,false),PlayPresentation::Embedded);
    EXPECT_EQ(ResolvePlayPresentation(1,false),PlayPresentation::Maximized);
    EXPECT_EQ(ResolvePlayPresentation(2,false),PlayPresentation::Embedded);
    EXPECT_EQ(ResolvePlayPresentation(3,false),PlayPresentation::Fullscreen);
    EXPECT_EQ(ResolvePlayPresentation(3,true),PlayPresentation::Maximized);
}
TEST(EditorPlayPresentation, FitsActualViewportWithoutStretch) {
    auto area=FitPlayArea({0,0,1280,800},PlayAspect::Landscape);
    EXPECT_FLOAT_EQ(area.w,1280);
    EXPECT_FLOAT_EQ(area.h,720);
    EXPECT_FLOAT_EQ(area.y,40);
    area=FitPlayArea({10,20,1280,720},PlayAspect::Portrait);
    EXPECT_FLOAT_EQ(area.w,405);
    EXPECT_FLOAT_EQ(area.h,720);
    EXPECT_FLOAT_EQ(area.x,447.5F);
    EXPECT_FLOAT_EQ(FitPlayArea({0,0,0,720},PlayAspect::Landscape).w,0);
}
TEST(EditorPlayPresentation, ControlsDoNotStealCapturedGameplay) {
    EXPECT_FALSE(ShowPlayControls(true,true,false,true,true));
    EXPECT_FALSE(ShowPlayControls(false,false,true,true,true));
    EXPECT_TRUE(ShowPlayControls(true,false,true,false,false));
    EXPECT_TRUE(ShowPlayControls(true,false,false,true,false));
    EXPECT_FALSE(ShowPlayControls(true,false,false,false,false));
}
} // namespace AE::Editor
