// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "entity.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace AE::Scene {

class IEntityManager;

inline constexpr std::size_t kMaximumLevelBlueprints = 4;
inline constexpr std::size_t kMaximumLevelBlueprintReferences = 4096;
inline constexpr std::size_t kMaximumLevelBlueprintGraphBytes = 8U * 1024U * 1024U;

/// Authored only on a scene root. The graph and its references are saved atomically in the Level.
struct LevelBlueprintComponent final {
    struct Reference final {
        std::string id;
        Entity target = kInvalidEntity;
    };
    std::string graph;
    std::vector<Reference> references;

    LevelBlueprintComponent() = default;
    LevelBlueprintComponent(std::string payload, std::vector<Reference> refs)
        : graph(std::move(payload)), references(std::move(refs)) {}

    // The original graph stays in slot zero for compatibility with saved levels.
    struct ExtraGraph final {
        std::string graph;
        std::string name;
        std::string contentPath;
    };
    std::string name;
    std::string contentPath;
    std::vector<ExtraGraph> extraGraphs;
    std::size_t activeGraph = 0;

    [[nodiscard]] std::size_t GraphCount() const { return graph.empty() ? 0 : 1 + extraGraphs.size(); }
    [[nodiscard]] const std::string& Graph(std::size_t slot) const { return slot == 0 ? graph : extraGraphs.at(slot - 1).graph; }
    [[nodiscard]] std::string& Graph(std::size_t slot) { return slot == 0 ? graph : extraGraphs.at(slot - 1).graph; }
    [[nodiscard]] const std::string& Name(std::size_t slot) const { return slot == 0 ? name : extraGraphs.at(slot - 1).name; }
    [[nodiscard]] std::string& Name(std::size_t slot) { return slot == 0 ? name : extraGraphs.at(slot - 1).name; }
    [[nodiscard]] const std::string& ContentPath(std::size_t slot) const { return slot == 0 ? contentPath : extraGraphs.at(slot - 1).contentPath; }
};

[[nodiscard]] bool IsLevelBlueprintComponentValid(const LevelBlueprintComponent& value);
[[nodiscard]] bool CanReferenceLevelBlueprintObject(const IEntityManager& entities, Entity root, Entity target);
[[nodiscard]] Entity ResolveLevelBlueprintReference(const IEntityManager& entities, Entity root, std::string_view id);

} // namespace AE::Scene
