// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "player_3d.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "camera_component.h"
#include "bone_attachment_3d.h"
#include "hierarchy_component.h"
#include "name_component.h"
#include "i_entity_manager.h"
#include "quaternion.h"
#include "scalar.h"
#include "camera_3d.h"
#include "interaction_area_3d.h"
#include "spring_arm_3d.h"

namespace AE::Scene {
namespace {

constexpr float kMaximumPitchLimitDegrees = 89.0F;

[[nodiscard]] bool IsEarlierEntity(const Entity lhs, const Entity rhs) noexcept {
    return lhs.index < rhs.index || (lhs.index == rhs.index && lhs.generation < rhs.generation);
}

[[nodiscard]] bool IsFinitePositiveOrZero(const float value) noexcept {
    return std::isfinite(value) && value >= 0.0F;
}

} // namespace

bool IsPlayer3DObjectComponentValid(const PlayerComponent& value) noexcept {
    if (!IsFinitePositiveOrZero(value.lookSensitivity) ||
        !IsFinitePositiveOrZero(value.lookStickSpeedDegrees) || !std::isfinite(value.minPitchDegrees) ||
        !std::isfinite(value.maxPitchDegrees) || !std::isfinite(value.pitchDegrees)) {
        return false;
    }
    if (!std::isfinite(value.cameraYawLimitDegrees) || value.cameraYawLimitDegrees < 0.0F ||
        value.cameraYawLimitDegrees > 180.0F || !std::isfinite(value.cameraYawDegrees)) {
        return false;
    }
    if (!std::isfinite(value.cameraLookDistance) || value.cameraLookDistance < 0.01F ||
        value.cameraLookDistance > 10000.0F || !std::isfinite(value.cameraGimbalHalfLife) ||
        value.cameraGimbalHalfLife < 0.0F || value.cameraGimbalHalfLife > 1.0F) {
        return false;
    }
    if (value.minPitchDegrees > value.maxPitchDegrees) {
        return false;
    }
    if (value.minPitchDegrees < -kMaximumPitchLimitDegrees ||
        value.maxPitchDegrees > kMaximumPitchLimitDegrees) {
        return false;
    }
    return true;
}

bool IsPlayer3DObjectDefinitionValid(const Player3DObjectDefinition& value) noexcept {
    ControllerComponent authoredController;
    authoredController.kind = value.controllerKind;
    return (!value.collider.has_value() || IsColliderComponentValid(*value.collider)) &&
           IsCharacterControllerComponentValid(value.controller) &&
           IsPlayer3DObjectComponentValid(value.player) && IsHealthComponentValid(value.health) &&
           IsControllerComponentValid(authoredController);
}

void ApplyPlayer3DObjectDefinition(IEntityManager& entityManager, const Entity entity,
                                      const Player3DObjectDefinition& value) {
    if (!entityManager.IsAlive(entity)) {
        return;
    }
    Character3DObjectDefinition character{};
    character.collider = value.collider;
    character.controller = value.controller;
    character.controllerKind = value.controllerKind;
    ApplyCharacter3DObjectDefinition(entityManager, entity, character);
    if (entityManager.HasComponent<NameComponent>(entity) &&
        entityManager.GetComponent<NameComponent>(entity).name ==
            Character3DObjectDefinition::defaultName) {
        entityManager.GetComponent<NameComponent>(entity).name =
            std::string{Player3DObjectDefinition::defaultName};
    }
    if (!entityManager.HasComponent<PlayerComponent>(entity)) {
        entityManager.AddComponent<PlayerComponent>(entity, value.player);
    }
    if (!entityManager.HasComponent<HealthComponent>(entity)) {
        entityManager.AddComponent<HealthComponent>(entity, value.health);
    }
    if (!entityManager.HasComponent<PawnComponent>(entity)) {
        entityManager.AddComponent<PawnComponent>(entity, PawnComponent{});
    }
    if (!entityManager.HasComponent<ControllerComponent>(entity)) {
        ControllerComponent possession;
        possession.kind = value.controllerKind;
        entityManager.AddComponent<ControllerComponent>(entity, possession);
    }
}

void MaintainPlayerPossession(IEntityManager& entityManager) {
    std::vector<Entity> flagged;
    entityManager.ForEach<PlayerComponent>(
        [&entityManager, &flagged](const Entity entity, const PlayerComponent& player) {
            if (!player.possessOnPlay || !IsPlayer3DObjectComponentValid(player) ||
                !entityManager.HasComponent<PawnComponent>(entity) ||
                !entityManager.HasComponent<ControllerComponent>(entity)) {
                return;
            }
            const ControllerComponent& controller =
                entityManager.GetComponent<ControllerComponent>(entity);
            const PawnComponent& pawn = entityManager.GetComponent<PawnComponent>(entity);
            if (controller.kind != ControllerKind::Player ||
                controller.pawn != kInvalidEntity || pawn.controller != kInvalidEntity) {
                return;
            }
            flagged.push_back(entity);
        });
    for (const Entity entity : flagged) {
        static_cast<void>(PossessController(entityManager, entity, entity));
    }
}

Entity ResolvePossessedPlayer(IEntityManager& entityManager) {
    Entity best = kInvalidEntity;
    entityManager.ForEach<PlayerComponent>(
        [&entityManager, &best](const Entity entity, PlayerComponent& player) {
            if (!player.possessOnPlay || !IsPlayer3DObjectComponentValid(player) ||
                !entityManager.HasComponent<CharacterControllerComponent>(entity) ||
                !entityManager.HasComponent<TransformComponent>(entity) ||
                !entityManager.HasComponent<HierarchyComponent>(entity)) {
                return;
            }
            const Entity driver = FindPawnController(entityManager, entity);
            if (driver == kInvalidEntity ||
                entityManager.GetComponent<ControllerComponent>(driver).kind !=
                    ControllerKind::Player) {
                return;
            }
            if (best == kInvalidEntity || IsEarlierEntity(entity, best)) {
                best = entity;
            }
        });
    return best;
}

Entity ResolvePlayCharacter(IEntityManager& entityManager) {
    const Entity possessed = ResolvePossessedPlayer(entityManager);
    if (possessed != kInvalidEntity) {
        return possessed;
    }
    // A body already meant for a player (Player-kind controller, or none at all) is preferred over
    // an AI-kind one, so a level with a hero and a crowd of NPCs plays the hero. Only when every
    // character is AI-kind does the first of them stand in, so a lone Character3D still playtests.
    Entity preferred = kInvalidEntity;
    Entity anyBody = kInvalidEntity;
    entityManager.ForEach<CharacterControllerComponent>(
        [&entityManager, &preferred, &anyBody](const Entity entity, CharacterControllerComponent&) {
            if (!entityManager.HasComponent<TransformComponent>(entity) ||
                !entityManager.HasComponent<HierarchyComponent>(entity)) {
                return;
            }
            const bool aiDriven = entityManager.HasComponent<ControllerComponent>(entity) &&
                                  entityManager.GetComponent<ControllerComponent>(entity).kind == ControllerKind::AI;
            if (!aiDriven && (preferred == kInvalidEntity || IsEarlierEntity(entity, preferred))) {
                preferred = entity;
            }
            if (anyBody == kInvalidEntity || IsEarlierEntity(entity, anyBody)) {
                anyBody = entity;
            }
        });
    return preferred != kInvalidEntity ? preferred : anyBody;
}

bool ShouldSpawnDefaultPlayer(IEntityManager& entityManager) {
    return ResolvePlayCharacter(entityManager) == kInvalidEntity;
}

Entity FindPlayerCamera(IEntityManager& entityManager, const Entity player) {
    if (!entityManager.IsAlive(player)) {
        return kInvalidEntity;
    }
    if (entityManager.HasComponent<CameraComponent>(player)) {
        return player;
    }
    const Entity look = FindPlayerLookTarget(entityManager, player);
    Entity best = kInvalidEntity;
    Entity onLookBranch = kInvalidEntity;
    entityManager.ForEach<CameraComponent>([&](const Entity entity, CameraComponent&) {
        if (entity == player) return;
        Entity cursor = entity;
        bool underPlayer = false;
        bool underLook = false;
        for (int depth = 0; depth < 1024 && entityManager.IsAlive(cursor); ++depth) {
            underLook |= cursor == look;
            if (!entityManager.HasComponent<HierarchyComponent>(cursor)) break;
            const Entity parent = entityManager.GetComponent<HierarchyComponent>(cursor).parent;
            if (parent == player) {
                underPlayer = true;
                break;
            }
            if (parent == cursor || parent == kInvalidEntity) break;
            cursor = parent;
        }
        if (!underPlayer) return;
        if (best == kInvalidEntity || IsEarlierEntity(entity, best)) best = entity;
        // The camera selected for rendering must belong to the branch receiving look input;
        // otherwise a nested bone camera may win by entity order while a spring arm turns.
        if (underLook && (onLookBranch == kInvalidEntity || IsEarlierEntity(entity, onLookBranch)))
            onLookBranch = entity;
    });
    return onLookBranch != kInvalidEntity ? onLookBranch : best;
}

void MakePlayerCameraCurrent(IEntityManager& entityManager, const Entity player) {
    const Entity camera = FindPlayerCamera(entityManager, player);
    if (camera != kInvalidEntity) {
        MakeCameraCurrent(entityManager, camera);
    }
}

Entity FindBoneGimbalOwner(IEntityManager& entities, const Entity camera, const bool requireEnabled) {
    if (!entities.IsAlive(camera) || !entities.HasComponent<CameraComponent>(camera) ||
        (requireEnabled && !entities.GetComponent<CameraComponent>(camera).boneMotionGimbal) ||
        !entities.HasComponent<TransformComponent>(camera) ||
        (!entities.GetComponent<TransformComponent>(camera).InheritsLocation() ||
         !entities.GetComponent<TransformComponent>(camera).InheritsRotation()) ||
        !entities.HasComponent<HierarchyComponent>(camera)) return kInvalidEntity;
    Entity parent = entities.GetComponent<HierarchyComponent>(camera).parent;
    if (!entities.IsAlive(parent) || !entities.HasComponent<BoneAttachment3DComponent>(parent))
        return kInvalidEntity;
    for (int depth = 0; depth < 1024 && entities.IsAlive(parent); ++depth) {
        if (entities.HasComponent<PlayerComponent>(parent) &&
            entities.HasComponent<TransformComponent>(parent)) return parent;
        if (!entities.HasComponent<HierarchyComponent>(parent)) break;
        parent = entities.GetComponent<HierarchyComponent>(parent).parent;
    }
    return kInvalidEntity;
}

Entity FindPlayerLookTarget(IEntityManager& entityManager, const Entity player) {
    if (!entityManager.IsAlive(player)) {
        return kInvalidEntity;
    }
    // The author's choice first: the camera root set on the player, when it is a live object with a transform.
    if (entityManager.HasComponent<PlayerComponent>(player)) {
        const Entity root = entityManager.GetComponent<PlayerComponent>(player).cameraRoot;
        if (root != kInvalidEntity && root != player && entityManager.IsAlive(root) &&
            entityManager.HasComponent<TransformComponent>(root)) {
            // Older setups may have assigned the attachment itself as Camera Root.
            // Drive its directly attached Camera3D instead, never overwrite its bone pose.
            if (entityManager.HasComponent<BoneAttachment3DComponent>(root)) {
                Entity attached = kInvalidEntity;
                entityManager.ForEach<CameraComponent>([&](const Entity candidate, CameraComponent&) {
                    if (FindBoneGimbalOwner(entityManager, candidate, false) == player &&
                        entityManager.GetComponent<HierarchyComponent>(candidate).parent == root &&
                        (attached == kInvalidEntity || IsEarlierEntity(candidate, attached))) attached = candidate;
                });
                if (attached != kInvalidEntity) return attached;
                return kInvalidEntity;
            }
            return root;
        }
    }
    // Nothing chosen: the player's own spring arm, or camera, as a direct child - what look always drove.
    Entity springArm = kInvalidEntity;
    Entity camera = kInvalidEntity;
    std::int64_t springOrder = std::numeric_limits<std::int64_t>::max();
    std::int64_t cameraOrder = std::numeric_limits<std::int64_t>::max();
    entityManager.ForEach<HierarchyComponent>(
        [&entityManager, player, &springArm, &camera, &springOrder, &cameraOrder](
            const Entity entity, HierarchyComponent& hierarchy) {
            if (hierarchy.parent != player) {
                return;
            }
            if (entityManager.HasComponent<SpringArm3DComponent>(entity) &&
                hierarchy.siblingOrder < springOrder) {
                springArm = entity;
                springOrder = hierarchy.siblingOrder;
            }
            if (entityManager.HasComponent<CameraComponent>(entity) &&
                hierarchy.siblingOrder < cameraOrder) {
                camera = entity;
                cameraOrder = hierarchy.siblingOrder;
            }
        });
    if (springArm != kInvalidEntity) return springArm;
    if (camera != kInvalidEntity) return camera;
    entityManager.ForEach<CameraComponent>([&](const Entity candidate, CameraComponent&) {
        if (FindBoneGimbalOwner(entityManager, candidate, false) == player &&
            (camera == kInvalidEntity || IsEarlierEntity(candidate, camera))) camera = candidate;
    });
    return camera;
}

bool IsThirdPersonLookTarget(IEntityManager& entityManager, const Entity lookTarget) {
    if (lookTarget == kInvalidEntity || !entityManager.IsAlive(lookTarget)) {
        return false;
    }
    bool found = false;
    entityManager.ForEach<SpringArm3DComponent>([&](const Entity entity, SpringArm3DComponent&) {
        Entity cursor = entity;
        for (std::uint32_t hops = 0U; hops < 32U && !found && cursor != kInvalidEntity && entityManager.IsAlive(cursor);
             ++hops) {
            if (cursor == lookTarget) {
                found = true;
                return;
            }
            if (!entityManager.HasComponent<HierarchyComponent>(cursor)) return;
            const Entity parent = entityManager.GetComponent<HierarchyComponent>(cursor).parent;
            if (parent == cursor) return;
            cursor = parent;
        }
    });
    return found;
}

Math::Vector3 FaceMoveFromLook(const Math::Quaternion& yawRotation,
                                     const Math::Vector3& move) noexcept {
    if (!Math::IsFinite(yawRotation) || !std::isfinite(move.x) || !std::isfinite(move.z)) {
        return {};
    }
    const Math::Vector3 world = Math::RotateVector(yawRotation, Math::Vector3{move.x, 0.0F, move.z});
    return Math::Vector3{world.x, 0.0F, world.z};
}

void ApplyPlayerLook(PlayerComponent& player, TransformComponent& body,
                        TransformComponent* lookTarget, const Math::Vector2 pointerDelta,
                        const Math::Vector2 stick, const float deltaTimeSeconds, const bool thirdPerson) noexcept {
    if (!player.lookEnabled || !IsPlayer3DObjectComponentValid(player)) {
        return;
    }
    const float pointerX = std::isfinite(pointerDelta.x) ? pointerDelta.x : 0.0F;
    const float pointerY = std::isfinite(pointerDelta.y) ? pointerDelta.y : 0.0F;
    const float stickX = std::isfinite(stick.x) ? std::clamp(stick.x, -1.0F, 1.0F) : 0.0F;
    const float stickY = std::isfinite(stick.y) ? std::clamp(stick.y, -1.0F, 1.0F) : 0.0F;
    const float dt = std::isfinite(deltaTimeSeconds) && deltaTimeSeconds > 0.0F ? deltaTimeSeconds : 0.0F;

    const float yawDeltaDegrees =
        -pointerX * player.lookSensitivity + stickX * player.lookStickSpeedDegrees * dt;
    player.pitchDegrees = std::clamp(
        player.pitchDegrees - pointerY * player.lookSensitivity + stickY * player.lookStickSpeedDegrees * dt,
        player.minPitchDegrees, player.maxPitchDegrees);

    // How much of the yaw turns the body: all of it in first person; in third person only what the camera root could
    // not take, because it was already as far from the body as it may be.
    const bool cameraRootTurns = thirdPerson && lookTarget != nullptr && player.cameraYawLimitDegrees > 0.0F;
    float bodyYawDegrees = yawDeltaDegrees;
    if (cameraRootTurns) {
        const float wanted = player.cameraYawDegrees + yawDeltaDegrees;
        const float kept = std::clamp(wanted, -player.cameraYawLimitDegrees, player.cameraYawLimitDegrees);
        bodyYawDegrees = wanted - kept;
        player.cameraYawDegrees = kept;
    } else {
        player.cameraYawDegrees = 0.0F;
    }

    if (std::fabs(bodyYawDegrees) > 0.0F) {
        Math::Quaternion yaw{};
        if (Math::TryMakeAxisAngle(Math::Vector3{0.0F, 1.0F, 0.0F},
                                      Math::DegToRad(bodyYawDegrees), yaw)) {
            body.localRotation = Math::Multiply(yaw, body.localRotation);
            Math::Quaternion normalized{};
            if (Math::TryNormalize(body.localRotation, normalized)) {
                body.localRotation = normalized;
            }
            body.rotationEditMode = RotationEditMode::Quaternion;
        }
    }

    if (lookTarget == nullptr) {
        return;
    }
    Math::Quaternion pitch{};
    if (!Math::TryMakeAxisAngle(Math::Vector3{1.0F, 0.0F, 0.0F}, Math::DegToRad(player.pitchDegrees), pitch)) {
        return;
    }
    Math::Quaternion look = pitch;
    if (cameraRootTurns) {
        Math::Quaternion cameraYaw{};
        if (Math::TryMakeAxisAngle(Math::Vector3{0.0F, 1.0F, 0.0F}, Math::DegToRad(player.cameraYawDegrees),
                                      cameraYaw)) {
            look = Math::Multiply(cameraYaw, pitch);
        }
    }
    lookTarget->localRotation = look;
    lookTarget->rotationEditMode = RotationEditMode::Quaternion;
}

Entity FindFocusedInteractionArea(IEntityManager& entityManager) {
    Entity focused = kInvalidEntity;
    entityManager.ForEach<InteractionArea3DComponent>(
        [&focused](const Entity entity, InteractionArea3DComponent& area) {
            if (focused == kInvalidEntity && area.focusedByPrimaryInteractor) {
                focused = entity;
            }
        });
    return focused;
}

} // namespace AE::Scene
