// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "ui_virtual_contacts.h"

#include <algorithm>
#include <array>

#include <gtest/gtest.h>

namespace AE::UI {
namespace {
using Kind = Scene::VirtualControlKind;
using Shape = Scene::VirtualButtonShape;

constexpr Scene::Entity kMove{1, 1};
constexpr Scene::Entity kLook{2, 1};
constexpr Scene::Entity kJump{3, 1};
const Math::Rect kScreen{{0, 0}, {1200, 720}};
const std::array kTargets{
    VirtualContactTarget{kLook, Kind::LookRegion, Shape::Circle, {{620, 0}, {580, 720}}, kScreen},
    VirtualContactTarget{kJump, Kind::Button, Shape::CustomImage, {{970, 500}, {130, 140}}, kScreen},
    VirtualContactTarget{kMove, Kind::Joystick, Shape::Circle, {{40, 520}, {160, 160}}, kScreen},
};

Input::TouchPointState Touch(std::uint64_t id, float x, float y) {
    return {true, id, {x, y}, {}, 1.0F};
}

const VirtualContactOutput& For(std::span<const VirtualContactOutput> output, Scene::Entity entity) {
    const auto found = std::ranges::find(output, entity, &VirtualContactOutput::entity);
    if (found != output.end()) return *found;
    static const VirtualContactOutput empty{};
    return empty;
}

TEST(VirtualContacts, MoveLookAndJumpStayIndependentAcrossSlotReorderingAndRelease) {
    VirtualContacts router;
    Input::MobileInputSnapshot before{};
    Input::MobileInputSnapshot frame{};
    frame.touches[0] = Touch(71, 120, 600); // Stick centre.
    frame.touches[1] = Touch(82, 800, 350);
    frame.touches[2] = Touch(93, 971, 501); // Custom-image corner beats the look region.
    auto out = router.Update(kTargets, frame, before, true);
    ASSERT_EQ(out.size(), 3U);
    EXPECT_EQ(For(out, kJump).contact, 93U);
    EXPECT_EQ(For(out, kLook).look, Math::Vector2{});

    before = frame;
    frame.touches[0] = Touch(82, 826, 339);
    frame.touches[1] = Touch(71, 120, 500); // Drag outside keeps the original owner.
    frame.touches[2] = Touch(93, 700, 350);
    out = router.Update(kTargets, frame, before, true);
    EXPECT_EQ(For(out, kLook).look, (Math::Vector2{26.0F, -11.0F}));
    EXPECT_FLOAT_EQ(For(out, kMove).axes.y, 1.0F);
    EXPECT_TRUE(For(out, kJump).held);

    before = frame;
    frame.touches[2] = {};
    out = router.Update(kTargets, frame, before, true);
    EXPECT_EQ(out.size(), 2U);
    EXPECT_FALSE(For(out, kJump).held);
    EXPECT_EQ(For(out, kLook).look, Math::Vector2{});
    EXPECT_FLOAT_EQ(For(out, kMove).axes.y, 1.0F);
}

TEST(VirtualContacts, CancelledOrHiddenWidgetsCannotStealAnAlreadyDownContact) {
    VirtualContacts router;
    Input::MobileInputSnapshot down{};
    down.touches[2] = Touch(93, 1000, 575);
    ASSERT_EQ(router.Update(kTargets, down, {}, true).size(), 1U);
    EXPECT_TRUE(router.Update(kTargets, down, down, false).empty());
    EXPECT_TRUE(router.Update(kTargets, down, down, true).empty());
    ASSERT_EQ(router.Update(kTargets, down, {}, true).size(), 1U);
    EXPECT_TRUE(router.Update(std::span(kTargets).first(1U), down, down, true).empty());
    EXPECT_TRUE(router.Update(kTargets, down, down, true).empty());
    Input::MobileInputSnapshot replacement{};
    replacement.touches[2] = Touch(94, 1000, 575);
    EXPECT_EQ(For(router.Update(kTargets, replacement, down, true), kJump).contact, 94U);
}

TEST(VirtualContacts, CircleCornersPassThroughButOccupiedButtonsDoNotFeedLook) {
    auto targets = kTargets;
    targets[1].shape = Shape::Circle;
    Input::MobileInputSnapshot down{};
    down.touches[0] = Touch(1, 971, 501);
    VirtualContacts router;
    EXPECT_EQ(For(router.Update(targets, down, {}, true), kLook).contact, 1U);

    router.Reset();
    down.touches[0] = Touch(1, 1035, 570);
    down.touches[1] = Touch(2, 1042, 574);
    const auto out = router.Update(targets, down, {}, true);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(For(out, kJump).contact, 1U);
    EXPECT_FALSE(For(out, kLook).held);
}

TEST(VirtualContacts, CapturesAnEntireBetweenFrameTapAsAnUnheldButtonPulse) {
    VirtualContacts router;
    Input::MobileInputSnapshot frame{};
    frame.completedTaps[0] = Touch(11, 1032, 568);
    frame.completedTaps[1] = Touch(12, 800, 300);  // Look is not a button.
    const auto out = router.Update(kTargets, frame, {}, true);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_TRUE(For(out, kJump).pulse);
    EXPECT_FALSE(For(out, kJump).held);
    EXPECT_TRUE(router.Update(kTargets, {}, frame, true).empty());
}

TEST(VirtualContacts, ScrollClipRestrictsCaptureAndBlueprintLookStaysFlagged) {
    auto targets = kTargets;
    targets[0].blueprintOnly = true;
    targets[0].invertY = true;
    targets[0].lookSensitivity = 2.0F;
    targets[1].clip = {{980, 510}, {100, 110}};
    Input::MobileInputSnapshot down{};
    down.touches[0] = Touch(10, 976, 505);
    VirtualContacts router;
    const auto out = router.Update(targets, down, {}, true);
    EXPECT_FALSE(For(out, kJump).held);
    EXPECT_TRUE(For(out, kLook).blueprintOnly);
    auto move = down;
    move.touches[0] = Touch(10, 980, 507);
    EXPECT_EQ(For(router.Update(targets, move, down, true), kLook).look, (Math::Vector2{8, -4}));
}

} // namespace
} // namespace AE::UI
