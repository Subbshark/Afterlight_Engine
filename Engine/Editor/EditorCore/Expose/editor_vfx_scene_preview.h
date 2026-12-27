// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <filesystem>
#include <cstdint>
#include <string>
#include <unordered_map>
#include "entity.h"
#include "vfx_world.h"
#include "particle_render_bridge.h"
#include "vfx_scene_interaction.h"

namespace AE::Scene { class IEntityManager; }
namespace AE::Editor {

/// Independent authoring-only simulation. Does not access gameplay's VfxWorld.
class EditorVfxScenePreview final {
public:
    void Update(Scene::IEntityManager& entities, const std::filesystem::path& contentRoot,float dt,
                std::uint8_t qualityLevel=2U,Render::IRenderDevice* device=nullptr);
    void AppendGpuDrawBatches(Render::VfxDrawList& drawList) {
        if (m_gpuStore) m_gpuStore->AppendWorldDrawBatches(m_world,drawList);
    }
    void Reset();
    [[nodiscard]] const VFX::VfxWorld& World() const noexcept { return m_world; }

private:
    struct Entry {
        VFX::VfxHandle handle{};
        std::string path;
        std::uint32_t seed{};
        float retrySeconds{};
        Math::Vector3 lastPosition{};
        bool hasPosition{};
        bool startedOneShot{};
    };
    float m_reloadSeconds{};
    VFX::VfxWorld m_world;
    std::unique_ptr<Render::VfxGpuEmitterResourceStore> m_gpuStore;
    Core::VfxSceneInteraction m_sceneInteraction;
    std::filesystem::path m_contentRoot;
    std::unordered_map<Scene::Entity, Entry> m_entries;
};
} // namespace AE::Editor
