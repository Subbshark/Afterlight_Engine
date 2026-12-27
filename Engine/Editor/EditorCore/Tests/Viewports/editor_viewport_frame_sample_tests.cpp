// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_viewport_frame_sample.h"

#include <chrono>
#include <gtest/gtest.h>

namespace AE::Editor::Tests {
namespace {
using namespace std::chrono_literals;

TEST(ViewportFrameSample, ExcludesWarmupAndPreservesQuarterSecondIntervals) {
    const ViewportFrameSample::Clock::time_point start{};
    ViewportFrameSample sample(start);
    EXPECT_FALSE(sample.Observe(start + 1s));
    EXPECT_FALSE(sample.Observe(start + 1999ms));
    EXPECT_FALSE(sample.Observe(start + 2s));
    EXPECT_FALSE(sample.Observe(start + 2s));
    for (int frame = 1; frame < 32; ++frame) {
        EXPECT_FALSE(sample.Observe(start + 2s + 250ms * frame));
    }
    const auto result = sample.Observe(start + 10s);
    ASSERT_TRUE(result);
    EXPECT_DOUBLE_EQ(result->fps, 4.0);
    EXPECT_DOUBLE_EQ(result->p95Milliseconds, 250.0);
    EXPECT_FALSE(sample.Observe(start + 11s));
}

TEST(ViewportFrameSample, CapsStorageOnUnpacedDisplays) {
    const ViewportFrameSample::Clock::time_point start{};
    ViewportFrameSample sample(start);
    for (int frame = 0; frame < 8192; ++frame) {
        EXPECT_FALSE(sample.Observe(start + 2s + frame * 500us));
    }
    const auto result = sample.Observe(start + 2s + 8192 * 500us);
    ASSERT_TRUE(result);
    EXPECT_DOUBLE_EQ(result->fps, 2000.0);
    EXPECT_DOUBLE_EQ(result->p95Milliseconds, 0.5);
    EXPECT_FALSE(sample.Observe(start + 7s));
}

TEST(ViewportFrameSample, UsesTotalElapsedTimeAndInterpolatesSlowFrames) {
    const ViewportFrameSample::Clock::time_point start{};
    ViewportFrameSample sample(start);
    auto now = start + 2s;
    EXPECT_FALSE(sample.Observe(now));
    // 95 intervals of 75 ms and 5 of 175 ms, with stalls interleaved.
    for (int frame = 1; frame < 100; ++frame) {
        now += frame % 20 == 0 ? 175ms : 75ms;
        EXPECT_FALSE(sample.Observe(now));
    }
    const auto result = sample.Observe(now + 175ms);
    ASSERT_TRUE(result);
    EXPECT_DOUBLE_EQ(result->fps, 100.0 / 8.0);
    EXPECT_DOUBLE_EQ(result->p50Milliseconds, 75.0);
    EXPECT_DOUBLE_EQ(result->p99Milliseconds, 175.0);
    EXPECT_NEAR(result->p95Milliseconds, 80.0, 1.0e-6);
}

} // namespace
} // namespace AE::Editor::Tests
