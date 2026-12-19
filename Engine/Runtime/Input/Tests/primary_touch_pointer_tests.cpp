// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "primary_touch_pointer.h"

#include <gtest/gtest.h>

namespace AE::Input::Tests {
namespace {

TEST(PrimaryTouchPointerTest, RetainsFastTapAtItsOriginalPosition) {
    PrimaryTouchPointer pointer;
    pointer.Down(7, {12.0F, 24.0F});
    pointer.Move(7, {18.0F, 28.0F});
    pointer.Up(7, {19.0F, 30.0F});

    const auto press = pointer.NextFrame();
    ASSERT_TRUE(press.has_value());
    EXPECT_TRUE(press->down);
    EXPECT_TRUE(press->pressed);
    EXPECT_EQ(press->position, (Math::Vector2{12.0F, 24.0F}));

    const auto release = pointer.NextFrame();
    ASSERT_TRUE(release.has_value());
    EXPECT_FALSE(release->down);
    EXPECT_FALSE(release->pressed);
    EXPECT_EQ(release->position, (Math::Vector2{19.0F, 30.0F}));
    EXPECT_FALSE(pointer.NextFrame().has_value());
}

TEST(PrimaryTouchPointerTest, IgnoresSecondaryMovementAndDoesNotPromoteAfterPrimaryLift) {
    PrimaryTouchPointer pointer;
    pointer.Down(7, {12.0F, 24.0F});
    pointer.Move(8, {9.0F, 10.0F});
    pointer.Up(8, {1.0F, 1.0F});
    const auto press = pointer.NextFrame();
    ASSERT_TRUE(press.has_value());
    EXPECT_TRUE(press->pressed);

    pointer.Move(7, {18.0F, 28.0F});
    const auto drag = pointer.NextFrame();
    ASSERT_TRUE(drag.has_value());
    EXPECT_TRUE(drag->down);
    EXPECT_FALSE(drag->pressed);
    EXPECT_EQ(drag->position, (Math::Vector2{18.0F, 28.0F}));

    pointer.Up(7, {19.0F, 30.0F});
    pointer.Move(8, {21.0F, 30.0F});
    const auto release = pointer.NextFrame();
    ASSERT_TRUE(release.has_value());
    EXPECT_FALSE(release->down);
    EXPECT_FALSE(pointer.NextFrame().has_value());
}

TEST(PrimaryTouchPointerTest, CancellationDropsPendingClicksAndReleasesAnActiveDrag) {
    PrimaryTouchPointer pointer;
    pointer.Down(7, {12.0F, 24.0F});
    pointer.Cancel();
    EXPECT_FALSE(pointer.NextFrame().has_value());

    pointer.Down(8, {21.0F, 30.0F});
    const auto press = pointer.NextFrame();
    ASSERT_TRUE(press.has_value());
    EXPECT_TRUE(press->pressed);

    pointer.Cancel();
    const auto release = pointer.NextFrame();
    ASSERT_TRUE(release.has_value());
    EXPECT_FALSE(release->down);
    EXPECT_FALSE(release->pressed);
    EXPECT_FALSE(pointer.NextFrame().has_value());
}

} // namespace
} // namespace AE::Input::Tests
