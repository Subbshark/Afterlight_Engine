// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae/render/gl_api.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "ae/gizmo/gizmo_geometry.h"
#include "editor.h"
#include "vector2.h"
#include "trajectory_ribbon.h"
#include "viewport_scene_interaction.h"
#include "viewport_surface.h"

namespace AE::Core {
class EngineCore;
class EngineServices;
}

namespace AE::App::Viewports {

/// Main Level Editor 3D viewport (`level_viewport`).
///
/// Composes `ViewportSurface` and `ViewportSceneInteraction` and exclusively owns all
/// Play-in-Editor engine bindings (UI pointer origin, UI viewport size, mouse cursor capture,
/// focus provider, Quit Game / Open Level handlers), Play-mode spectator / player-follow camera
/// control, and pre-Play camera pose restoration.
class LevelViewport final {
public:
    LevelViewport(Editor::Editor& editor,
                     Core::EngineCore& engine,
                     Core::EngineServices& services);
    ~LevelViewport();

    LevelViewport(const LevelViewport&) = delete;
    LevelViewport& operator=(const LevelViewport&) = delete;
    LevelViewport(LevelViewport&&) = delete;
    LevelViewport& operator=(LevelViewport&&) = delete;

    [[nodiscard]] const Core::EngineServices* Services() const noexcept { return m_surface.Services(); }

    [[nodiscard]] ViewportSceneInteraction* BookmarkInteraction() noexcept {
        return !m_poseBeforePlay && m_interaction.CanBookmark() ? &m_interaction : nullptr;
    }

    [[nodiscard]] std::uint64_t Render(const Math::Vector2& availableSize,
                                          Math::Vector2& outUsedSize,
                                          const Editor::Editor::ViewportOverlayState& overlayState);

private:
    struct GameRequest final {
        bool quit = false;
        std::string level;
    };

    void UpdatePlayTrajectoryMesh(bool active);
    void SyncPlayInEditorHooks(const Math::Vector2& uiExtent, const Math::Vector2& uiOrigin);
    void SyncPlayCameraPose();
    void UpdatePlayCapturedCamera(const Editor::EditorViewportInput& input);

    Editor::Editor& m_editor;
    Core::EngineCore& m_engine;
    ViewportSurface m_surface;
    ViewportSceneInteraction m_interaction;

    struct EmptyFrame {
        std::uint64_t hierarchy, archetypes;
        int width, height, profile, shading;
        std::array<float, 16> camera;
        float distance;
        ae::render::GridSettings grid;
        bool gridVisible, sun, skipAa, skipPost;
        float azimuth, altitude, energy, ambient;
        std::array<float, 3> sunColor, sky, horizon, ground;
        bool operator==(const EmptyFrame&) const = default;
    };
    std::optional<EmptyFrame> m_emptyFrame;
    std::uint64_t m_emptyTexture = 0;
    std::optional<std::array<float, 16>> m_previousCamera;

    ae::gizmo::GizmoMesh m_floorRibbon;
    std::vector<Editor::TrajectoryRibbonTriangle> m_floorTriangles;
    std::chrono::steady_clock::time_point m_floorRibbonRefresh{};
    bool m_pieCallbacksRegistered = false;
    bool m_playCapturedLastFrame = false;
    std::optional<GameRequest> m_gameRequest;
    std::optional<ViewportCameraPose> m_poseBeforePlay;
};

} // namespace AE::App::Viewports
