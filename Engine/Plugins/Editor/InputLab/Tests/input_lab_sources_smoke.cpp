// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "event_system.h"
#include "gameplay_input.h"
#include "input_action_triggered_event.h"
#include "input_lab_monitor.h"
#include "play_input_snapshot.h"

#include <cassert>
#include <string_view>
#include <vector>

using namespace AE;
using namespace AE::Input;
using namespace AE::PluginServices;

namespace {
void Controls() {
    Events::EventSystem events;
    GamepadInputSystem pads(0.25F);
    InputSystem input(events, &pads);
    Gameplay::RegisterDefaultGameplayActions(input);
    int jumps = 0;
    events.Subscribe<InputActionTriggeredEvent>([&](const auto& event) {
        if (event.actionName == "Jump") ++jumps;
    });
    input.SetKeyState(KeyCode::W, true);
    input.SetKeyState(KeyCode::Q, true); // Unbound, omitted.
    input.SetKeyState(KeyCode::Space, true);
    pads.SetConnected(0, true);
    pads.SetButtonState(0, GamepadButton::West, true);
    pads.SetAxisState(0, GamepadAxis::LeftX, 0.625F);
    pads.SetAxisState(0, GamepadAxis::RightX, -0.25F);
    pads.Update();
    input.Update();
    const auto before = Gameplay::CollectGameplayInput(input);
    const auto pad = pads.GetSnapshot(0);
    AePlayInputSnapshot s{};
    ReadPlayControls(input, pads, s);
    assert(s.deadzoneAvailable && s.deadzone == 0.25F && s.connectedPads == 1);
    assert(s.keyboardAvailable && s.gamepadAvailable && s.actionsAvailable && !s.touchAvailable);
    assert(s.controlCount == 9 && s.actionCount == 4 && s.mappedCount == 6);
    const auto control = [&](const char* name) {
        return std::find_if(s.controls, s.controls + s.controlCount, [&](auto c) {
            return std::string_view(c.code) == name;
        });
    };
    assert(control("Q") == s.controls + s.controlCount);
    assert(control("W")->value == 1 && control("West")->pad == 1);
    assert(control("LeftX")->raw == 0.625F && control("LeftX")->value == 0.5F);
    assert(control("RightX")->raw == -0.25F && control("RightX")->value == 0);
    assert(std::any_of(s.actions, s.actions + s.actionCount, [](const auto& action) {
        return std::string_view(action.name) == "MoveHorizontal" && action.axis && action.value == 0.5F;
    }));
    assert(before == Gameplay::CollectGameplayInput(input) && pad == pads.GetSnapshot(0));
    assert(jumps == 0 && input.WasKeyPressedThisFrame(KeyCode::Space));
    events.DispatchQueued();
    assert(jumps == 1); // No reader consumed or duplicated the event.
    InputLab::Monitor history;
    AeLevelPanelFrame frame{};
    history.Live(s, false, frame);
    const auto n = history.recent.size();
    history.Live(s, false, frame);
    assert(n && history.recent.size() == n);
    input.SetContextEnabled("Default", false);
    pads.SetDeadZone(0.4F);
    pads.SetConnected(0, false);
    pads.Update();
    input.Update();
    s = {};
    ReadPlayControls(input, pads, s);
    assert(!s.connectedPads && s.deadzone == 0.4F && s.controlCount == 2 && !s.actionCount);
    assert(Gameplay::CollectGameplayInput(input).move.z == -1.0F); // Fallback is not a mapped action.
    history.Live(s, false, frame);
    assert(history.recent.size() > n);
    input.SetContextEnabled("Default", true);
    input.RegisterAction({"Override", InputActionType::Button, {KeyBinding(KeyCode::W)}, {}, "Menu", 10, true});
    input.Update();
    s = {};
    ReadPlayControls(input, pads, s);
    assert(input.IsActionHeld("Override") && input.GetAxisValue("MoveForward") == 0);
    assert(std::none_of(s.actions, s.actions + s.actionCount, [](const auto& action) {
        return std::string_view(action.name) == "MoveForward";
    }));
    for (int i = 0; i < 48; ++i) {
        input.RegisterAction({"Action" + std::to_string(i), InputActionType::Button, {KeyBinding(KeyCode::Space)}, {}});
    }
    s = {};
    ReadPlayControls(input, pads, s);
    assert(s.actionCount == AE_PLAY_ACTION_LIMIT && s.dropped > 0);
}

void Contacts() {
    struct Point { int id; float x, y; bool claimed; };
    using Points = std::vector<Point>;
    PlayContacts feed;
    feed.left = 120; feed.top = 50; feed.width = 400; feed.height = 240;
    const Points none, first{{0, 220, 110, true}, {7, 90, 200, false}};
    const Points second{{12, 340, 200, false}, {0, 224, 110, true}, {7, 240, 170, false}};
    feed.Observe(none, first, false);
    feed.Observe(first, second, false);
    AePlayInputSnapshot s{};
    s.viewportWidth = 400; s.viewportHeight = 240;
    feed.Read(s);
    assert(s.contactCount == 2 && s.touchEventCount == 3);
    assert(s.contacts[0].claimed && s.contacts[0].id == 0 && s.contacts[0].x == 104);
    assert(s.contacts[1].id == 12 && !s.contacts[1].claimed);
    assert(s.touchEvents[0].phase == AE_TOUCH_DOWN && s.touchEvents[2].phase == AE_TOUCH_MOVE);
    InputLab::Monitor monitor;
    AeLevelPanelFrame frame{};
    monitor.Live(s, false, frame);
    assert(frame.markerCount == 0);
    monitor.Live(s, true, frame);
    assert(frame.markerCount == 2 && frame.markers[0].y == 0.25F);
    const Points remaining{{12, 340, 200, false}};
    feed.Observe(second, remaining, false);
    feed.Observe(remaining, none, true);
    feed.Read(s);
    assert(!s.contactCount && s.touchEventCount == 2);
    assert(s.touchEvents[0].phase == AE_TOUCH_UP && s.touchEvents[0].contact.id == 0);
    assert(s.touchEvents[1].phase == AE_TOUCH_CANCEL && s.touchEvents[1].contact.id == 12);
    feed.Read(s);
    assert(!s.touchEventCount);
    for (int i = 0; i < 50; ++i) {
        feed.Observe(none, remaining, false);
        feed.Observe(remaining, none, false);
    }
    feed.Read(s);
    assert(!s.contactCount && s.touchEventCount == AE_PLAY_TOUCH_EVENT_LIMIT && s.dropped == 68);
    for (int i = 0; i < 100; ++i) monitor.Record("Touch", std::to_string(i));
    assert(monitor.recent.size() == InputLab::kHistoryLimit && monitor.recent.front()[2] == "99");
    assert(monitor.recent.back()[2] == "36");
}
} // namespace

int main() {
    Controls();
    Contacts();
}
