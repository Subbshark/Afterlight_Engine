// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_vfx_scene_preview.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include "i_entity_manager.h"
#include "particle_emitter_component.h"
#include "world_transform_component.h"
#include "quaternion.h"
#include "vector3.h"

namespace AE::Editor {

void EditorVfxScenePreview::Reset() {
    m_gpuStore.reset();
    m_world = VFX::VfxWorld{};
    m_entries.clear();
    m_sceneInteraction.Reset();
    m_reloadSeconds = 0.0F;
    m_contentRoot.clear();
}

void EditorVfxScenePreview::Update(Scene::IEntityManager& entities,
                                  const std::filesystem::path& contentRoot,float dt,const std::uint8_t qualityLevel,
                                  Render::IRenderDevice* device) {
    if (m_contentRoot != contentRoot) {
        Reset();
        m_contentRoot = contentRoot;
        m_world.SetProjectRoot(contentRoot.parent_path());
        m_world.SetContentRoot(contentRoot);
    }
    m_world.SetQualityLevel(qualityLevel);
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0F, 0.1F) : 0.0F;
    std::unordered_set<Scene::Entity> active;
    entities.ForEach<Scene::ParticleEmitterComponent>(
        [&](Scene::Entity entity, const Scene::ParticleEmitterComponent& emitter) {
            if (emitter.systemAssetPath.empty() || !emitter.emitting || !emitter.autoPlay ||
                !Scene::IsParticleEmitterComponentValid(emitter) ||
                !entities.HasComponent<Scene::WorldTransformComponent>(entity)) {
                return;
            }
            const auto& transform = entities.GetComponent<Scene::WorldTransformComponent>(entity);
            if (transform.dirty || !Math::IsFinite(transform.worldPosition)) return;
            active.insert(entity);
            auto& entry = m_entries[entity];
            if (entry.path != emitter.systemAssetPath || entry.seed != emitter.seed) {
                if (entry.handle.IsValid()) static_cast<void>(m_world.Kill(entry.handle));
                entry = {};
                entry.path = emitter.systemAssetPath;
                entry.seed = emitter.seed;
            }
            VFX::VfxOwner owner{};
            owner.position = transform.worldPosition;
            if (entry.hasPosition && dt > 1.0e-5F) {
                const auto movement = owner.position - entry.lastPosition;
                const float lengthSq = Math::LengthSquared(movement);
                if (lengthSq <= 25.0F) {
                    owner.velocity = movement * (1.0F / dt);
                    const float speedSq = Math::LengthSquared(owner.velocity);
                    if (speedSq > 900.0F) owner.velocity = owner.velocity * (30.0F / std::sqrt(speedSq));
                }
            }
            entry.lastPosition = owner.position;
            entry.hasPosition = true;
            if (!Math::TryNormalize(transform.worldRotation, owner.rotation)) owner.rotation = {};
            owner.qualityLevel = m_world.GetQualityLevel();
            entry.retrySeconds = std::max(0.0F, entry.retrySeconds - dt);
            if (!m_world.IsAlive(entry.handle)) {
                if (entry.startedOneShot || entry.retrySeconds > 0.0F) return;
                std::filesystem::path path{entry.path};
                if (!path.is_absolute()) path = contentRoot / path;
                const auto key = (static_cast<std::uint64_t>(entity.generation) << 32U) | entity.index;
                entry.handle = m_world.Spawn(path.generic_string(), owner, key, emitter.seed,emitter.parameterOverrides);
                // Missing or broken assets can recover without flooding the editor log.
                if (const auto* instance = m_world.TryGetInstance(entry.handle)) {
                    entry.startedOneShot = !instance->IsLooping();
                } else {
                    entry.retrySeconds = 1.0F;
                }
            } else {
                static_cast<void>(m_world.SetOwner(entry.handle, owner));
                static_cast<void>(m_world.SetAuthoredParameters(entry.handle,emitter.parameterOverrides));
                if (const auto* instance = m_world.TryGetInstance(entry.handle)) {
                    entry.startedOneShot = !instance->IsLooping();
                }
            }
        });
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if (!active.contains(it->first)) {
            if (it->second.handle.IsValid()) static_cast<void>(m_world.Kill(it->second.handle));
            it = m_entries.erase(it);
        } else {
            ++it;
        }
    }
    m_reloadSeconds += dt;
    if (m_reloadSeconds >= 0.5F) {
        static_cast<void>(m_world.PollHotReload());
        m_reloadSeconds = 0.0F;
    }
    if (m_world.RequiresSceneInteraction()) m_world.SetSceneColliders(m_sceneInteraction.Collect(entities, dt));
    else { m_sceneInteraction.Reset(); m_world.ClearSceneColliders(); }
    if (device && !m_gpuStore) m_gpuStore=std::make_unique<Render::VfxGpuEmitterResourceStore>(*device);
    if (m_gpuStore) m_gpuStore->TickWorld(m_world,dt);
    else m_world.Tick(dt);
}
} // namespace AE::Editor
