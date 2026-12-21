// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae/render/host_depth_refresh.h"
#include <gtest/gtest.h>

namespace ae::render {
namespace {

TEST(HostDepthRefresh, SplitterDragDefersReadbacksUntilTheNewExtentRepeats) {
    HostDepthExtent extent;
    EXPECT_FALSE(extent.ObserveResize(640, 360));
    for (int width = 641; width <= 700; ++width) {
        EXPECT_TRUE(extent.ObserveResize(width, 360));
    }
    EXPECT_TRUE(extent.ObserveResize(700, 359));
    EXPECT_TRUE(extent.ObserveResize(640, 360));
    EXPECT_FALSE(extent.ObserveResize(640, 360));
    EXPECT_FALSE(extent.ObserveResize(640, 360));
}

TEST(HostDepthRefresh, MissingOrResizedSnapshotCanPrimeThePbosImmediately) {
    for (std::uint64_t frame = 1; frame <= 32; ++frame) {
        EXPECT_TRUE(ShouldExportHostDepth(false, false, false, frame));
    }
}

TEST(HostDepthRefresh, PlayOverlayDoesNotUseMissingOrStaleSceneDepth) {
    EXPECT_FALSE(IsFreshPlayDepth(0, 1));
    EXPECT_FALSE(IsFreshPlayDepth(10, 9));
    EXPECT_TRUE(IsFreshPlayDepth(10, 10));
    EXPECT_TRUE(IsFreshPlayDepth(10, 12));
    EXPECT_FALSE(IsFreshPlayDepth(10, 13));
}

TEST(HostDepthRefresh, HeldPointerAloneDoesNotExportDepthOnEveryFrame) {
    int idle = 0, held = 0, moving = 0, dragging = 0;
    for (std::uint64_t frame = 1; frame <= 96; ++frame) {
        idle += ShouldExportHostDepth(true, false, false, frame);
        held += ShouldExportHostDepth(true, false, true, frame);
        moving += ShouldExportHostDepth(true, true, false, frame);
        dragging += ShouldExportHostDepth(true, true, true, frame);
    }
    EXPECT_EQ(idle, 3);
    EXPECT_EQ(held, 12);
    EXPECT_EQ(moving, 12);
    EXPECT_EQ(dragging, 12);
}
} // namespace
} // namespace ae::render
