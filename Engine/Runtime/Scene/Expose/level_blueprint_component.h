// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "entity.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace AE::Scene {

class IEntityManager;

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
};

[[nodiscard]] bool IsLevelBlueprintComponentValid(const LevelBlueprintComponent& value);
[[nodiscard]] bool CanReferenceLevelBlueprintObject(const IEntityManager& entities, Entity root, Entity target);
[[nodiscard]] Entity ResolveLevelBlueprintReference(const IEntityManager& entities, Entity root, std::string_view id);

} // namespace AE::Scene
