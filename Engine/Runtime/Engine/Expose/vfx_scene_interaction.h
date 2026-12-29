// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <unordered_map>
#include <vector>
#include "entity.h"
#include "vfx_instance.h"

namespace AE::Scene { class IEntityManager; }
namespace AE::Core {

/// Samples exact supported primitive world colliders, preserving entity generation and bounded
/// translation and rotation history. Used by gameplay and authoring without making particles physics bodies.
class VfxSceneInteraction final {
public:
    [[nodiscard]] std::vector<VFX::VfxColliderVolume> Collect(Scene::IEntityManager& entities, float dt);
    void Reset() noexcept { m_previous.clear(); }
private:
    struct Pose {Math::Vector3 position{};Math::Quaternion rotation{};};
    std::unordered_map<Scene::Entity, Pose> m_previous;
};
} // namespace AE::Core
