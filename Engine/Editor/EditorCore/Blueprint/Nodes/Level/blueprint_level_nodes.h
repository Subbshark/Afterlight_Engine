// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace AE::Asset {
struct BlueprintNodeType;
inline constexpr std::string_view kLevelBlueprintKind = "Level";
inline constexpr std::string_view kLevelStartEvent = "level_start";
inline constexpr std::string_view kLevelReferenceNode = "level_object_reference";
inline constexpr std::string_view kLevelInteractNode = "event_level_interact";
inline constexpr std::string_view kLevelInteractPrefix = "level_interact_";
inline constexpr std::string_view kAddLevelInteractLabel = "Add On Interact for Selected Area";

[[nodiscard]] constexpr bool IsLevelBindingId(const std::string_view id) {
    if (id.empty() || id.size() > 20U) return false;
    for (const char c : id) if (c < '0' || c > '9') return false;
    return true;
}
[[nodiscard]] inline std::string LevelInteractHandler(const std::string_view id) {
    return IsLevelBindingId(id) ? std::string(kLevelInteractPrefix) + std::string(id) : std::string{};
}
[[nodiscard]] constexpr bool IsLevelInteractHandler(const std::string_view event) {
    return event.starts_with(kLevelInteractPrefix) && IsLevelBindingId(event.substr(kLevelInteractPrefix.size()));
}

[[nodiscard]] constexpr bool IsLevelBlueprintNode(std::string_view key) {
    return key == "event_level_start" || key == kLevelReferenceNode || key == "destroy_object" ||
           key == "object_is_valid" || key == "print" || key == "branch" || key == "sequence" ||
           key == kLevelInteractNode || key == "do_once" || key == "set_timer" || key == "clear_timer" ||
           key == "event_timer" || key == "get_variable" || key == "set_variable";
}
}
namespace AE::Blueprint::Nodes {
void RegisterLevelBlueprintNodes(std::vector<Asset::BlueprintNodeType>& out);
}
