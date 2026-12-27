// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_window_resize.h"
#include <gtest/gtest.h>
#include <limits>

namespace AE::Editor {
TEST(EditorWindowResize, EdgesCornersAndVisibleGrip) {
    EXPECT_EQ(EditorResizeHit(6,300,900,600),ResizeLeft);
    EXPECT_EQ(EditorResizeHit(894,300,900,600),ResizeRight);
    EXPECT_EQ(EditorResizeHit(450,6,900,600),ResizeTop);
    EXPECT_EQ(EditorResizeHit(450,594,900,600),ResizeBottom);
    EXPECT_EQ(EditorResizeHit(5,5,900,600),ResizeLeft|ResizeTop);
    EXPECT_EQ(EditorResizeHit(895,5,900,600),ResizeRight|ResizeTop);
    EXPECT_EQ(EditorResizeHit(5,595,900,600),ResizeLeft|ResizeBottom);
    EXPECT_EQ(EditorResizeHit(888,588,900,600),ResizeRight|ResizeBottom);
    EXPECT_EQ(EditorResizeHit(888,20,900,600),0);
    EXPECT_EQ(EditorResizeHit(-1,1,900,600),0);
    EXPECT_EQ(EditorResizeHit(900,600,900,600),0);
    EXPECT_EQ(EditorResizeHit(std::numeric_limits<float>::quiet_NaN(),5,900,600),0);
}
TEST(EditorWindowResize, RestoredDesktopOnly) {
    EXPECT_TRUE(CanResizeEditorWindow(false,true,false,false,false,false));
    EXPECT_FALSE(CanResizeEditorWindow(true,true,false,false,false,false));
    EXPECT_FALSE(CanResizeEditorWindow(false,false,false,false,false,false));
    EXPECT_FALSE(CanResizeEditorWindow(false,true,true,false,false,false));
    EXPECT_FALSE(CanResizeEditorWindow(false,true,false,true,false,false));
    EXPECT_FALSE(CanResizeEditorWindow(false,true,false,false,true,false));
    EXPECT_FALSE(CanResizeEditorWindow(false,true,false,false,false,true));
}
TEST(EditorWindowResize, RestoredWindowStartsWithinMonitorWorkArea) {
    const auto fit=FitEditorWindow({60,100,1180,760},{0,0,1280,800});
    EXPECT_EQ(fit.x,60); EXPECT_EQ(fit.y,40);
    EXPECT_EQ(fit.width,1180); EXPECT_EQ(fit.height,760);
    const auto large=FitEditorWindow({-2000,-100,2400,1000},{-1280,0,1280,800});
    EXPECT_EQ(large.x,-1280); EXPECT_EQ(large.y,0);
    EXPECT_EQ(large.width,1280); EXPECT_EQ(large.height,800);
    const auto inside=FitEditorWindow({120,100,900,600},{0,0,1280,800});
    EXPECT_EQ(inside.x,120); EXPECT_EQ(inside.y,100);
    EXPECT_EQ(inside.width,900); EXPECT_EQ(inside.height,600);
}
TEST(EditorWindowResize, OppositeEdgesRemainAnchoredAtMinimum) {
    const EditorWindowBounds start{120,100,900,600};
    const auto left=ResizeEditorWindow(start,ResizeLeft,800,0);
    EXPECT_EQ(left.width,420); EXPECT_EQ(left.x+left.width,1020);
    const auto top=ResizeEditorWindow(start,ResizeTop,0,500);
    EXPECT_EQ(top.height,300); EXPECT_EQ(top.y+top.height,700);
    const auto bottomRight=ResizeEditorWindow(start,ResizeRight|ResizeBottom,110,60);
    EXPECT_EQ(bottomRight.x,120); EXPECT_EQ(bottomRight.y,100);
    EXPECT_EQ(bottomRight.width,1010); EXPECT_EQ(bottomRight.height,660);
    const auto topLeft=ResizeEditorWindow(start,ResizeLeft|ResizeTop,-50,-70);
    EXPECT_EQ(topLeft.x,70); EXPECT_EQ(topLeft.y,30);
    EXPECT_EQ(topLeft.width,950); EXPECT_EQ(topLeft.height,670);
}
}
