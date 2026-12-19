// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "ae_plugin.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

namespace AE::PoseWarping::LegNode {
constexpr std::array kKeys{"thigh_left","shin_left","foot_left","thigh_right","shin_right","foot_right"};
constexpr std::array kHumanoid{"AE_Thigh_LE","AE_Shin_LE","AE_Foot_LE","AE_Thigh_RE","AE_Shin_RE","AE_Foot_RE"};
inline std::uint32_t Copy(const char* text, char* out, const std::uint32_t capacity) noexcept {
    const auto size = static_cast<std::uint32_t>(std::strlen(text));
    if (out && capacity > 0) {
        const auto copied = std::min(size, capacity - 1U);
        std::memcpy(out, text, copied);
        out[copied] = '\0';
    }
    return size + 1U;
}
inline float Number(const AeGraphNodeView* node, const char* key, const float fallback) noexcept {
    double value = 0;
    return ae::Plugin::Graph()->settingNumber(node, key, &value) == AE_OK ? static_cast<float>(value) : fallback;
}
inline std::string Text(const AeGraphNodeView* node, const char* key, const char* fallback = "") {
    char value[192]{};
    const auto size = ae::Plugin::Graph()->settingText(node, key, value, sizeof(value));
    if (size > sizeof(value)) throw std::length_error("Leg setting is too long");
    return size > 0 ? value : fallback;
}

inline int Match(const AeGraphSetupRig& rig, const char* name) {
    const int mapped = rig.findHumanoidRole ? rig.findHumanoidRole(rig.context, name) : -1;
    if (mapped >= 0 && static_cast<std::uint32_t>(mapped) < rig.count) return mapped;
    int match = -1;
    for (std::uint32_t i = 0; i < rig.count; ++i) {
        if (!rig.bones[i].name || std::string_view{rig.bones[i].name} != name) continue;
        if (match >= 0) return -1;
        match = static_cast<int>(i);
    }
    return match;
}
inline void Setup(void*, const AeGraphSetupRig* rig, const std::uint32_t action, AeGraphSetupOutput* out) {
    if (!out) return;
    *out = {};
    if (!rig || !rig->bones || action != AE_GRAPH_SETUP_STANCE) return;
    std::array<int, 6> bones{};
    for (std::size_t i = 0; i < bones.size(); ++i) {
        bones[i] = Match(*rig, kHumanoid[i]);
        if (bones[i] < 0 || std::find(bones.begin(), bones.begin()+i, bones[i]) != bones.begin()+i ||
            (i%3 != 0 && rig->bones[bones[i]].parent != bones[i-1])) {
            Copy("Could not map both direct humanoid leg chains. Select the six bones manually.",
                 out->message, sizeof(out->message));
            return;
        }
    }
    out->count = static_cast<std::uint32_t>(bones.size());
    for (std::size_t i = 0; i < bones.size(); ++i) {
        Copy(kKeys[i], out->fields[i].key, sizeof(out->fields[i].key));
        out->fields[i].isBone = 1;
        out->fields[i].bone = static_cast<std::uint32_t>(bones[i]);
    }
    Copy("Mapped both leg chains. Review the mapped feet in Preview.", out->message, sizeof(out->message));
}

} // namespace AE::PoseWarping::LegNode
