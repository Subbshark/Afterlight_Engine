// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_play_input.h"
#include "gamepad_input_system.h"
#include "input_names.h"
#include "input_system.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string_view>

namespace AE::PluginServices {

// Only queried for a live owner. Never drains an event queue, dispatches a key,
// remaps an action, or runs the stock gameplay collector a second time.
inline void ReadPlayControls(const Input::IInputSystem& input, const Input::IGamepadInputSystem& pads,
                             AePlayInputSnapshot& out) {
    using namespace Input;
    const auto control = [&](std::string_view code, std::uint32_t pad, bool axis, float value,
                             float raw, bool available = true) {
        if (out.controlCount == AE_PLAY_CONTROL_LIMIT) {
            ++out.dropped;
            return;
        }
        auto& c = out.controls[out.controlCount++];
        std::memcpy(c.code, code.data(), std::min(sizeof(c.code) - 1, code.size()));
        c.pad = pad;
        c.axis = axis;
        c.value = value;
        c.raw = raw;
        c.rawAvailable = available;
    };
    out.keyboardAvailable = out.gamepadAvailable = 1;
    // Only stock gameplay keys and registered keyboard bindings. No text,
    // GLFW callbacks, character events or editor shortcut inventory.
    std::array<bool, static_cast<std::size_t>(KeyCode::Count)> keys{};
    for (auto key : {KeyCode::W, KeyCode::A, KeyCode::S, KeyCode::D, KeyCode::E, KeyCode::Space, KeyCode::LeftCtrl}) {
        keys[static_cast<std::size_t>(key)] = true;
    }
    if (const auto* system = dynamic_cast<const InputSystem*>(&input)) {
        out.actionsAvailable = 1;
        for (const auto& [name, action] : system->RegisteredActions()) {
            ++out.mappedCount;
            for (const auto* bindings : {&action.positiveBindings, &action.negativeBindings}) {
                for (const auto& binding : *bindings) {
                    if (binding.source == InputBindingSource::Keyboard &&
                        static_cast<std::size_t>(binding.key) < keys.size()) {
                        keys[static_cast<std::size_t>(binding.key)] = true;
                    }
                }
            }
            const bool axis = action.type == InputActionType::Axis1D;
            const float value = axis ? input.GetAxisValue(name) : static_cast<float>(input.IsActionHeld(name));
            if (value == 0.0F) continue;
            if (out.actionCount == AE_PLAY_ACTION_LIMIT) {
                ++out.dropped;
                continue;
            }
            auto& item = out.actions[out.actionCount++];
            std::memcpy(item.name, name.data(), std::min(sizeof(item.name) - 1, name.size()));
            item.axis = axis;
            item.value = value;
        }
    }
    for (std::size_t i = 1; i < keys.size(); ++i) {
        const auto key = static_cast<KeyCode>(i);
        if (keys[i] && input.IsKeyDown(key)) control(GetKeyName(key), 0U, false, 1, 1);
    }
    const auto* device = dynamic_cast<const GamepadInputSystem*>(&pads);
    if (device) {
        out.deadzoneAvailable = 1;
        out.deadzone = device->GetDeadZone();
    }
    for (std::size_t i = 0; i < kMaximumGamepadCount; ++i) {
        const auto committed = pads.GetSnapshot(i);
        if (!committed.connected) continue;
        out.connectedPads |= 1U << i;
        const auto raw = device ? device->GetRawSnapshot(i) : GamepadStateSnapshot{};
        for (std::size_t j = 0; j < committed.buttons.size(); ++j) {
            if (committed.buttons[j]) control(GetGamepadButtonName(static_cast<GamepadButton>(j)), i + 1, false, 1, 1);
        }
        for (std::size_t j = 0; j < committed.axes.size(); ++j) {
            const bool available = raw.connected && std::isfinite(raw.axes[j]);
            control(GetGamepadAxisName(static_cast<GamepadAxis>(j)), i + 1, true, committed.axes[j],
                    available ? raw.axes[j] : 0.0F, available);
        }
    }
}

// The Android editor publishes the whole contact set on each motion event.
// Compare native IDs, not pointer indices. Keep short taps between UI frames.
class PlayContacts {
public:
    float left = 0, top = 0, width = 0, height = 0;

    template<class Contacts>
    void Observe(const Contacts& before, const Contacts& after, bool cancelled) noexcept {
        for (std::size_t i = 0; i < count;) {
            const auto id = live[i].id;
            if (cancelled || std::ranges::none_of(after, [id](const auto& p) { return p.id == id; })) {
                Push(cancelled ? AE_TOUCH_CANCEL : AE_TOUCH_UP, live[i]);
                live[i] = live[--count];
            } else {
                ++i;
            }
        }
        if (cancelled) return;
        for (const auto& point : after) {
            const float x = point.x - left, y = point.y - top;
            const auto same = [&](const auto& p) { return point.id == p.id; };
            const auto end = live.begin() + count;
            const auto existing = std::find_if(live.begin(), end, same);
            if (!(x >= 0 && y >= 0 && x < width && y < height)) {
                if (existing != end) {
                    Push(AE_TOUCH_CANCEL, *existing);
                    *existing = live[--count];
                }
                continue;
            }
            const AePlayContact contact{point.id, point.claimed, x, y};
            if (existing != end) {
                if (existing->x != x || existing->y != y || existing->claimed != point.claimed) {
                    *existing = contact;
                    Push(AE_TOUCH_MOVE, contact);
                }
            } else if (std::ranges::none_of(before, same)) {
                if (count == live.size()) {
                    ++dropped;
                    continue;
                }
                live[count++] = contact;
                Push(AE_TOUCH_DOWN, contact);
            }
        }
    }

    void Read(AePlayInputSnapshot& out) noexcept {
        out.touchAvailable = 1;
        out.contactCount = count;
        std::copy_n(live.begin(), count, out.contacts);
        out.touchEventCount = pending;
        for (std::size_t i = 0; i < pending; ++i) {
            out.touchEvents[i] = events[(next + events.size() - pending + i) % events.size()];
        }
        out.dropped += dropped;
        pending = dropped = 0;
    }

private:
    void Push(int phase, AePlayContact point) noexcept {
        events[next] = {phase, point};
        next = (next + 1) % events.size();
        if (pending < events.size()) ++pending;
        else ++dropped;
    }
    std::array<AePlayContact, AE_PLAY_CONTACT_LIMIT> live{};
    std::array<AePlayTouchEvent, AE_PLAY_TOUCH_EVENT_LIMIT> events{};
    std::uint32_t count = 0, next = 0, pending = 0, dropped = 0;
};

} // namespace AE::PluginServices
