// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "animation_graph.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "collider_component.h"
#include "entity_manager.h"
#include "world_transform_component.h"

namespace AE::Scene {
std::optional<AnimationSceneGripTarget> ResolveAnimationScenePrimitive(const IEntityManager& entities,
                                                               const Entity skeleton, const Entity prop) {
    if (prop == kInvalidEntity || skeleton == kInvalidEntity || prop == skeleton ||
        !entities.IsAlive(prop) || !entities.IsAlive(skeleton) ||
        !entities.HasComponent<ColliderComponent>(prop) ||
        !entities.HasComponent<WorldTransformComponent>(prop) ||
        !entities.HasComponent<WorldTransformComponent>(skeleton)) {
        return std::nullopt;
    }
    const auto& collider = entities.GetComponent<ColliderComponent>(prop);
    const auto& propFrame = entities.GetComponent<WorldTransformComponent>(prop);
    const auto& rigFrame = entities.GetComponent<WorldTransformComponent>(skeleton);
    if (collider.disabled || collider.shapeType > ColliderShapeType::Cylinder ||
        !IsColliderComponentValid(collider) ||
        !Math::IsFinite(propFrame.worldScale) || !Math::IsFinite(rigFrame.worldScale)) {
        return std::nullopt;
    }
    const auto& scale = rigFrame.worldScale;
    const auto [minScale, maxScale] = std::minmax({scale.x, scale.y, scale.z});
    // The inverse of a nonuniformly scaled rig turns a world sphere into an ellipsoid.
    constexpr float relativeTolerance = 1.0e-5F;
    if (minScale <= kMinimumColliderWorldScale || maxScale - minScale > relativeTolerance * maxScale) {
        return std::nullopt;
    }
    AnimationSceneGripTarget result;
    if (!TryInverseTransformWorldPoint(rigFrame, propFrame.worldPosition, result.center) ||
        !Math::IsFinite(result.center)) {
        return std::nullopt;
    }
    // Match the physics shape's dimensions, including the radial scale policy.
    const auto scaled = ScaleCollider(collider, propFrame.worldScale);
    Math::Quaternion inverse;
    if (!Math::TryInverse(rigFrame.worldRotation, inverse))
        return std::nullopt;
    if (!Math::TryNormalize(Math::Multiply(inverse, propFrame.worldRotation), result.rotation))
        return std::nullopt;
    result.sourceEntity = prop;
    result.shape = static_cast<std::uint32_t>(collider.shapeType);
    result.radius = scaled.radius / maxScale;
    result.height = scaled.height / maxScale;
    result.halfExtents = scaled.halfExtents * (1.0F / maxScale);
    return Math::IsFinite(result.halfExtents) && std::isfinite(result.radius) &&
        std::isfinite(result.height) ? std::optional{result} : std::nullopt;
}
} // namespace AE::Scene
