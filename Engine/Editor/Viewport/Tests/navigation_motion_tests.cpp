// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae/camera/navigation_motion.h"
#include "ae/camera/orbit_camera.h"

#include <limits>

#include <gtest/gtest.h>

namespace {

using ae::camera::AdvanceNavigation;
using ae::camera::PrecisionStick;
using ae::math::Vec3;

TEST(ViewportNavigation, RepeatedProjectionTracksPoseSettingsAndViewport) {
    using ae::math::Mat4;
    ae::camera::OrbitCamera camera;
    const auto verify = [&](float aspect) {
        const auto vp = Mat4::Multiply(camera.ProjectionMatrix(aspect), camera.ViewMatrix());
        const auto inverse = Mat4::Inverse(vp).value_or(Mat4::Identity());
        EXPECT_EQ(camera.InverseViewProjection(aspect).m, inverse.m);
        EXPECT_EQ(camera.ViewProjection(aspect).m, vp.m);
        EXPECT_EQ(camera.InverseViewProjection(aspect).m, inverse.m);
    };
    verify(1.5F);
    camera.Orbit(0.01F, 0.02F);
    verify(1.5F);
    camera.Translate({1.F, 0.F, -0.5F});
    verify(1.5F);
    camera.Settings().allowFullOrbit = true;
    camera.Settings().fovYRadians *= 0.8F;
    verify(1.5F);
    camera.Dolly(1.F);
    verify(1.5F);
    camera.SetOrthographic(true);
    verify(1.5F);
    verify(0.6F);
}

TEST(ViewportNavigation, FineTapEasesInAndReleaseEasesOut) {
    Vec3 velocity{};
    constexpr float dt = 1.0F / 60.0F;
    const auto step = AdvanceNavigation(velocity, {3.0F, 0.0F, 0.0F}, dt, 0.15F);
    EXPECT_GT(step.x, 0.0F);
    EXPECT_LT(step.x, 0.01F);
    const auto released = AdvanceNavigation(velocity, {}, dt, 0.15F);
    EXPECT_GT(released.x, 0.0F);
    for (int i = 0; i < 60; ++i) {
        static_cast<void>(AdvanceNavigation(velocity, {}, dt, 0.15F));
    }
    EXPECT_LT(ae::math::Length(velocity), 0.001F);
}

TEST(ViewportNavigation, TravelDoesNotDependOnNormalFrameRate) {
    const auto distanceOverSecond = [](int hz) {
        Vec3 velocity{}, position{};
        for (int i = 0; i < hz; ++i) {
            position = position + AdvanceNavigation(velocity, {3.0F, 0.0F, 0.0F}, 1.0F / hz, 0.15F);
        }
        return position.x;
    };
    EXPECT_NEAR(distanceOverSecond(30), distanceOverSecond(60), 1e-5F);
    EXPECT_NEAR(distanceOverSecond(60), distanceOverSecond(120), 1e-5F);
}

TEST(ViewportNavigation, HitchNeverUsesMoreThanOneThirtyHzStep) {
    Vec3 velocity{3.0F, 0.0F, 0.0F};
    const auto step = AdvanceNavigation(velocity, velocity, 0.5F, 0.15F);
    EXPECT_NEAR(step.x, 0.1F, 1e-6F);
    EXPECT_EQ(AdvanceNavigation(velocity, {}, std::numeric_limits<float>::quiet_NaN(), 0.15F).x, 0.0F);
    EXPECT_EQ(AdvanceNavigation(velocity, {}, -0.01F, 0.15F).x, 0.0F);
    EXPECT_EQ(velocity.x, 3.0F);
}

TEST(ViewportNavigation, SmoothingCanBeDisabledWithoutIgnoringTheHitchCap) {
    Vec3 velocity{};
    EXPECT_NEAR(AdvanceNavigation(velocity, {3.0F, 0.0F, 0.0F}, 0.5F, 0.0F).x, 0.1F, 1e-6F);
    EXPECT_EQ(velocity.x, 3.0F);
    EXPECT_EQ(AdvanceNavigation(velocity, {}, 0.01F, 0.0F).x, 0.0F);
    EXPECT_EQ(velocity.x, 0.0F);
}

TEST(ViewportNavigation, TouchStickRetainsFullSpeedWithoutDiagonalBoost) {
    EXPECT_FLOAT_EQ(PrecisionStick({0.5F, 0.0F, 0.0F}).x, 0.25F);
    EXPECT_FLOAT_EQ(PrecisionStick({-0.5F, 0.0F, 0.0F}).x, -0.25F);
    EXPECT_FLOAT_EQ(ae::math::Length(PrecisionStick({1.0F, 0.0F, 0.0F})), 1.0F);
    EXPECT_FLOAT_EQ(ae::math::Length(PrecisionStick({1.0F, 1.0F, 1.0F})), 1.0F);
}

} // namespace
