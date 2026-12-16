// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace AE::Asset {

struct BlueprintInputEventSpec final {
    std::string_view node;
    std::string_view event;
    bool keyboard;
    bool released;
};

inline constexpr std::array kBlueprintInputEvents{
    BlueprintInputEventSpec{"input_on_action_pressed", "action_pressed", false, false},
    BlueprintInputEventSpec{"input_on_action_released", "action_released", false, true},
    BlueprintInputEventSpec{"input_on_key_pressed", "key_pressed", true, false},
    BlueprintInputEventSpec{"input_on_key_released", "key_released", true, true},
};

[[nodiscard]] constexpr const BlueprintInputEventSpec* FindBlueprintInputNode(std::string_view node) {
    for (const auto& spec : kBlueprintInputEvents) if (spec.node == node) return &spec;
    return nullptr;
}

[[nodiscard]] constexpr bool IsBlueprintInputEvent(std::string_view event) {
    for (const auto& spec : kBlueprintInputEvents) if (spec.event == event) return true;
    return false;
}

struct BlueprintInputSubscription final {
    BlueprintInputEventSpec spec;
    std::string selector;
};

struct BlueprintNodeType;
}

namespace AE::Blueprint::Nodes {
void RegisterInputEventBlueprintNodes(std::vector<Asset::BlueprintNodeType>& out);
}
