// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_scene_interaction.h"

#include <algorithm>
#include <cmath>
#include "collider_component.h"
#include "i_entity_manager.h"
#include "world_transform_component.h"

namespace AE::Core {

std::vector<VFX::VfxColliderVolume> VfxSceneInteraction::Collect(Scene::IEntityManager& entities, float dt) {
    std::vector<VFX::VfxColliderVolume> result;
    std::unordered_map<Scene::Entity, Pose> current;
    entities.ForEach<Scene::ColliderComponent>(
        [&](Scene::Entity entity, const Scene::ColliderComponent& authored) {
            if (authored.disabled || !Scene::IsColliderComponentValid(authored) ||
                !entities.HasComponent<Scene::WorldTransformComponent>(entity)) return;
            if (authored.shapeType != Scene::ColliderShapeType::Box &&
                authored.shapeType != Scene::ColliderShapeType::Sphere &&
                authored.shapeType != Scene::ColliderShapeType::Capsule) return;
            const auto& world = entities.GetComponent<Scene::WorldTransformComponent>(entity);
            if (world.dirty || !Scene::IsWorldTransformComponentValid(world)) return;
            VFX::VfxColliderVolume volume{};
            volume.center = world.worldPosition;
            if (!Math::TryNormalize(world.worldRotation, volume.rotation)) return;
            const auto scaled = Scene::ScaleCollider(authored, world.worldScale);
            if (!Scene::IsColliderComponentValid(scaled)) return;
            switch (scaled.shapeType) {
                case Scene::ColliderShapeType::Box:
                    volume.kind = VFX::VfxColliderShapeKind::Box;
                    volume.halfExtents = scaled.halfExtents;
                    break;
                case Scene::ColliderShapeType::Sphere:
                    volume.kind = VFX::VfxColliderShapeKind::Sphere;
                    volume.radius = scaled.radius;
                    break;
                case Scene::ColliderShapeType::Capsule:
                    volume.kind = VFX::VfxColliderShapeKind::Capsule;
                    volume.radius = scaled.radius;
                    volume.height = scaled.height;
                    break;
                default: return;
            }
            if (const auto old = m_previous.find(entity); old != m_previous.end() &&
                std::isfinite(dt) && dt > 1.0e-5F && dt <= 0.25F) {
                const auto displacement = volume.center - old->second.position;
                const float lengthSq = Math::LengthSquared(displacement);
                // A discontinuity is not a velocity source. Clamp genuine fast movement.
                if (lengthSq <= 25.0F) {
                    volume.velocity = displacement * (1.0F / dt);
                    const float speedSq = Math::LengthSquared(volume.velocity);
                    if (speedSq > 900.0F) volume.velocity = volume.velocity * (30.0F / std::sqrt(speedSq));
                    Math::Quaternion delta;
                    if(Math::TryNormalize(Math::Multiply(volume.rotation,Math::Conjugate(old->second.rotation)),delta)){
                        if(delta.w<0.F)delta={-delta.x,-delta.y,-delta.z,-delta.w};
                        const Math::Vector3 axis{delta.x,delta.y,delta.z};
                        const float sinHalf=Math::Length(axis);
                        const float angle=2.F*std::atan2(sinHalf,std::clamp(delta.w,0.F,1.F));
                        // Reject large discontinuities; use the shortest signed rotation.
                        if(sinHalf>1e-6F&&angle<=1.57079633F)
                            volume.angularVelocity=axis*(std::min(angle/dt,30.F)/sinHalf);
                    }
                }
            }
            current.emplace(entity, Pose{volume.center,volume.rotation});
            result.push_back(volume);
        });
    m_previous.swap(current);
    return result;
}
} // namespace AE::Core
