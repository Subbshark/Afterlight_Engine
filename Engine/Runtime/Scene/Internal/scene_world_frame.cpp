// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "scene_world_frame.h"

#include <vector>

#include "hierarchy_component.h"
#include "camera_component.h"
#include "transform_component.h"
#include "i_entity_manager.h"

namespace AE::Scene {

namespace {

/// How many parents a chain may have before it is treated as malformed. Bounded rather than trusting
/// the hierarchy to be acyclic: a corrupted parent link must end the walk, not hang the frame.
inline constexpr int kMaximumHierarchyDepth = 1024;

} // namespace

TransformComponent ResolveEvaluatedLocalTransform(
    IEntityManager& entities, const Entity entity, const TransformComponent& authored) {
    auto evaluated = authored;
    if (!authored.topLevel && entities.HasComponent<CameraComponent>(entity)) {
        const auto& camera = entities.GetComponent<CameraComponent>(entity);
        if (camera.boneMotionGimbal && camera.boneGimbalActive &&
            entities.HasComponent<HierarchyComponent>(entity) &&
            entities.GetComponent<HierarchyComponent>(entity).parent == camera.boneGimbalAnchor) {
            evaluated.localPosition = camera.boneGimbalLocalPosition;
            evaluated.localRotation = camera.boneGimbalLocalRotation;
            evaluated.rotationEditMode = RotationEditMode::Quaternion;
        }
    }
    return evaluated;
}

ObjectWorldFrame ComposeSceneObjectWorldFrame(IEntityManager& entityManager,
                                                    Entity entity) {
    std::vector<Entity> chain;
    for (int depth = 0; depth < kMaximumHierarchyDepth && entityManager.IsAlive(entity); ++depth) {
        if (!entityManager.HasComponent<TransformComponent>(entity)) {
            break;
        }
        const TransformComponent& local = entityManager.GetComponent<TransformComponent>(entity);
        chain.push_back(entity);
        if (local.topLevel) {
            break;
        }
        const Entity parent = entityManager.HasComponent<HierarchyComponent>(entity)
                                     ? entityManager.GetComponent<HierarchyComponent>(entity).parent
                                     : kInvalidEntity;
        if (parent == kInvalidEntity || !entityManager.HasComponent<TransformComponent>(parent)) {
            break;
        }
        entity = parent;
    }

    ObjectWorldFrame frame{};
    for (std::size_t index = chain.size(); index > 0U; --index) {
        const auto item = chain[index - 1U];
        const auto local = ResolveEvaluatedLocalTransform(entityManager, item,
            entityManager.GetComponent<TransformComponent>(item));
        const Math::Vector3 scaled{local.localPosition.x * frame.scale.x,
                                      local.localPosition.y * frame.scale.y,
                                      local.localPosition.z * frame.scale.z};
        frame.position = frame.position + Math::RotateVector(frame.rotation, scaled);
        frame.rotation = Math::Multiply(frame.rotation, local.localRotation);
        frame.scale = Math::Vector3{frame.scale.x * local.localScale.x, frame.scale.y * local.localScale.y,
                                       frame.scale.z * local.localScale.z};
    }
    return frame;
}

} // namespace AE::Scene
