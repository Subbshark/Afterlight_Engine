// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_level_panel.h"
#include "ae_play_input.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace InputLab {

using Row = std::array<std::string, 3>;
inline constexpr std::size_t kHistoryLimit = 64;

inline std::string Number(float value) {
    char text[32]{};
    std::snprintf(text, sizeof(text), "%.3f", static_cast<double>(value));
    return text;
}

inline std::string Position(const AePlayContact& point) {
    return std::to_string(static_cast<int>(point.x)) + ", " + std::to_string(static_cast<int>(point.y)) +
           " px" + (point.claimed ? "  (claimed)" : "");
}

struct Monitor {
    using Key = std::pair<std::string, std::string>;
    std::map<Key, std::string> last;
    std::deque<Row> recent;
    std::uint64_t sequence = 0;
    std::uint64_t dropped = 0;

    void Record(std::string name, std::string value) {
        if (recent.size() == kHistoryLimit) recent.pop_back();
        recent.push_front({"#" + std::to_string(++sequence), std::move(name), std::move(value)});
    }

    std::vector<Row> Live(const AePlayInputSnapshot& sample, bool markers, AeLevelPanelFrame& frame) {
        std::vector<Row> rows;
        std::map<Key, std::string> now;
        dropped += sample.dropped;
        auto show = [&](const std::string& source, const std::string& code, const std::string& value) {
            const Key key{source, code};
            const auto before = last.find(key);
            if (before == last.end() || before->second != value) Record(source + "  " + code, value);
            now.emplace(key, value);
            rows.push_back({source, code, value});
        };
        if (sample.touchAvailable) {
            for (std::uint32_t i = 0; i < sample.touchEventCount; ++i) {
                const auto& event = sample.touchEvents[i];
                const char* phase = event.phase == AE_TOUCH_DOWN ? "down" : event.phase == AE_TOUCH_MOVE ? "move" :
                                    event.phase == AE_TOUCH_UP ? "up" : "cancel";
                Record("Touch " + std::to_string(event.contact.id) + "  " + phase, Position(event.contact));
            }
            for (std::uint32_t i = 0; i < sample.contactCount; ++i) {
                const auto& point = sample.contacts[i];
                rows.push_back({"Touch", "ID " + std::to_string(point.id), Position(point)});
                if (markers && frame.markerCount < AE_LEVEL_MARKER_LIMIT &&
                    sample.viewportWidth > 0 && sample.viewportHeight > 0) {
                    frame.markers[frame.markerCount++] = {point.x / sample.viewportWidth, point.y / sample.viewportHeight};
                }
            }
            if (!sample.contactCount) rows.push_back({"Touch", "No contacts", "Touch the Play viewport"});
        }
        bool keyDown = false;
        for (std::uint32_t i = 0; i < sample.controlCount; ++i) {
            const auto& c = sample.controls[i];
            const auto source = c.pad ? "Pad " + std::to_string(c.pad) : "Key";
            if (c.axis) {
                if (c.value == 0 && c.rawAvailable && c.raw == 0) continue;
                show(source, c.code, (c.rawAvailable ? Number(c.raw) : "Unavailable") + "  ->  " + Number(c.value));
            } else {
                keyDown |= !c.pad;
                show(source, c.code, "Down");
            }
        }
        if (sample.keyboardAvailable && !keyDown) rows.push_back({"Key", "None held", "Gameplay bindings only"});
        for (std::uint32_t i = 0; i < sample.actionCount; ++i) {
            const auto& a = sample.actions[i];
            show("Mapped", a.name, a.axis ? Number(a.value) : "Held");
        }
        if (sample.actionsAvailable && !sample.actionCount) {
            rows.push_back({"Mapped", sample.mappedCount ? "None active" : "No actions",
                            std::to_string(sample.mappedCount) + " registered"});
        }
        for (const auto& [key, value] : last) {
            if (!now.contains(key)) {
                const bool button = value == "Down" || value == "Held";
                Record(key.first + "  " + key.second, button ? "Released" : "Inactive");
            }
        }
        last = std::move(now);
        if (sample.gamepadAvailable) {
            std::string devices;
            for (int i = 0; i < 4; ++i) {
                if (sample.connectedPads & (1U << i)) devices += " " + std::to_string(i + 1);
            }
            rows.push_back({"Gamepad", devices.empty() ? "Disconnected" : "Connected" + devices,
                            sample.deadzoneAvailable ? "Axis deadzone  " + Number(sample.deadzone) : "Deadzone unavailable"});
        }
        if (!sample.touchAvailable) rows.push_back({"Touch", "Unavailable", "No editor contact feed"});
        if (!sample.keyboardAvailable) rows.push_back({"Key", "Unavailable", "No Play keyboard feed"});
        if (!sample.gamepadAvailable) rows.push_back({"Gamepad", "Unavailable", "No Play gamepad feed"});
        if (!sample.actionsAvailable) rows.push_back({"Mapped", "Unavailable", "No action feed"});
        return rows;
    }

    void AppendRecent(std::vector<Row>& rows) const {
        rows.push_back({"Recent", std::to_string(recent.size()) + " / " + std::to_string(kHistoryLimit),
                        dropped ? std::to_string(dropped) + " samples omitted" : "Newest first"});
        rows.insert(rows.end(), recent.begin(), recent.end());
    }
};

} // namespace InputLab
