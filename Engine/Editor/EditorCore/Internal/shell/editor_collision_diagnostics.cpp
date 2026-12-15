// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_collision_diagnostics.h"

#include "abstract_physics_objects_3d.h"
#include "area_component.h"
#include "character_3d.h"
#include "character_controller_component.h"
#include "collider_3d.h"
#include "i_entity_manager.h"
#include "world_transform_component.h"

namespace AE::Editor {

CollisionBodySnapshot ReadCollisionBody(Scene::IEntityManager& em, Scene::ISceneGraph& graph,
                                        const Scene::Entity entity, const Scene::Entity editorPlayCapsule) {
    CollisionBodySnapshot out{};
    if (entity == Scene::kInvalidEntity || !em.IsAlive(entity)) return out;
    if (em.HasComponent<Scene::AreaComponent>(entity)) {
        const auto& area = em.GetComponent<Scene::AreaComponent>(entity);
        out.area = true;
        out.areaMonitoring = area.monitoring;
        out.areaMonitorable = area.monitorable;
    }

    const auto owner = em.HasComponent<Scene::CharacterControllerComponent>(entity)
        ? Scene::ResolveCharacterShapeEntity(em, graph, entity) : entity;
    if (owner == Scene::kInvalidEntity || !em.HasComponent<Scene::ColliderComponent>(owner)) return out;
    const auto& collider = em.GetComponent<Scene::ColliderComponent>(owner);
    out.owner = owner;
    out.layer = collider.collisionLayer;
    out.mask = collider.collisionMask;
    out.shape = collider.shapeType;
    // Record that the host inserted one, not that a capsule of this size must be temporary.
    out.editorPlayCapsuleAdded = owner == editorPlayCapsule;
    if (collider.disabled) out.state = CollisionShapeState::Disabled;
    else if (!Scene::Collider3D::IsParticipating(collider)) out.state = CollisionShapeState::Invalid;
    else if (!Scene::IsPhysicsObjectInWorld(em, entity) || !Scene::IsPhysicsObjectInWorld(em, owner)) {
        out.state = CollisionShapeState::Removed;
    } else if (!em.HasComponent<Scene::WorldTransformComponent>(entity) ||
               !em.HasComponent<Scene::WorldTransformComponent>(owner)) {
        out.state = CollisionShapeState::NoWorldPose;
    } else {
        out.state = CollisionShapeState::Enabled;
    }
    return out;
}

} // namespace AE::Editor
