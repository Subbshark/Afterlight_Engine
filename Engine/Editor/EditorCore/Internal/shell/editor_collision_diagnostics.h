// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "collider_component.h"
#include "entity.h"

#include <cstdint>

namespace AE::Scene {
class IEntityManager;
class ISceneGraph;
}

namespace AE::Editor {

enum class CollisionShapeState { Missing, Enabled, Disabled, Invalid, Removed, NoWorldPose };

struct CollisionBodySnapshot final {
    Scene::Entity owner = Scene::kInvalidEntity;
    CollisionShapeState state = CollisionShapeState::Missing;
    Scene::ColliderShapeType shape = Scene::ColliderShapeType::Box;
    std::uint32_t layer = 0U;
    std::uint32_t mask = 0U;
    bool editorPlayCapsuleAdded = false;
    bool area = false;
    bool areaMonitoring = false;
    bool areaMonitorable = false;
};

struct CollisionLayerCompatibility final {
    bool firstAcceptsSecond = false;
    bool secondAcceptsFirst = false;
    [[nodiscard]] constexpr bool Compatible() const noexcept {
        return firstAcceptsSecond && secondAcceptsFirst;
    }
};

[[nodiscard]] inline constexpr CollisionLayerCompatibility CompareCollisionLayers(
    const CollisionBodySnapshot& first, const CollisionBodySnapshot& second) noexcept {
    return {(first.mask & second.layer) != 0U, (second.mask & first.layer) != 0U};
}

[[nodiscard]] CollisionBodySnapshot ReadCollisionBody(Scene::IEntityManager& em, Scene::ISceneGraph& graph,
                                                    Scene::Entity entity, Scene::Entity editorPlayCapsule);

} // namespace AE::Editor
