// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "level_blueprint_component.h"

#include "hierarchy_component.h"
#include "i_entity_manager.h"
#include "scene_root.h"
#include "scene_folder.h"
#include "editor_internal_entity_component.h"

#include <algorithm>
#include <unordered_set>

namespace AE::Scene {

bool IsLevelBlueprintComponentValid(const LevelBlueprintComponent& value) {
    if (value.graph.empty() || value.graph.size() > kMaximumLevelBlueprintGraphBytes ||
        value.references.size() > kMaximumLevelBlueprintReferences) return false;
    if (value.extraGraphs.size() >= kMaximumLevelBlueprints || value.activeGraph >= value.GraphCount()) return false;
    std::unordered_set<std::string_view> paths;
    for (std::size_t slot = 0; slot < value.GraphCount(); ++slot) {
        const auto& graph = value.Graph(slot);
        const auto& path = value.ContentPath(slot);
        if (graph.empty() || graph.size() > kMaximumLevelBlueprintGraphBytes || value.Name(slot).size() > 96 ||
            path.size() > 1024 || (slot != 0 && (path.empty() || value.Name(slot).empty())) ||
            (!path.empty() && !paths.insert(path).second)) return false;
    }
    std::unordered_set<std::string_view> ids;
    for (const auto& ref : value.references) {
        if (ref.id.empty() || ref.id.size() > 20U ||
            !std::ranges::all_of(ref.id, [](char c) { return c >= '0' && c <= '9'; }) ||
            !ids.insert(ref.id).second) return false;
    }
    return true;
}

bool CanReferenceLevelBlueprintObject(const IEntityManager& entities, const Entity root, const Entity target) {
    if (root == target || !entities.IsAlive(root) || !entities.HasComponent<SceneRootComponent>(root) ||
        !entities.IsAlive(target) || entities.HasComponent<SceneRootComponent>(target) ||
        entities.HasComponent<LevelBlueprintComponent>(target) ||
        entities.HasComponent<OutlinerViewport3DComponent>(target) ||
        entities.HasComponent<EditorInternalEntityComponent>(target)) return false;
    Entity node = target;
    for (std::size_t depth = 0; depth < 4096U; ++depth) {
        if (!entities.IsAlive(node) || !entities.HasComponent<HierarchyComponent>(node)) return false;
        node = entities.GetComponent<HierarchyComponent>(node).parent;
        if (node == root) return true;
        if (node == kInvalidEntity || entities.HasComponent<SceneRootComponent>(node)) return false;
    }
    return false;
}

Entity ResolveLevelBlueprintReference(const IEntityManager& entities, const Entity root, const std::string_view id) {
    if (!entities.IsAlive(root) || !entities.HasComponent<LevelBlueprintComponent>(root) || id.empty()) return kInvalidEntity;
    Entity target = kInvalidEntity;
    bool found = false;
    for (const auto& ref : entities.GetComponent<LevelBlueprintComponent>(root).references) {
        if (ref.id != id) continue;
        if (found) return kInvalidEntity;
        found = true;
        target = ref.target;
    }
    return CanReferenceLevelBlueprintObject(entities, root, target) ? target : kInvalidEntity;
}

} // namespace AE::Scene
