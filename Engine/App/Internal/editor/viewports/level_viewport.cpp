// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "level_viewport.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

#include "camera_3d.h"
#include "engine_core.h"
#include "editor_internal_entity_component.h"
#include "scene_root.h"
#include "scene_folder.h"
#include "renderer_3d.h"
#include "engine_services.h"
#include "i_entity_manager.h"
#include "player_3d.h"
#include "profiler_diagnostics.h"
#include "vector3.h"
#include "world_transform_component.h"

namespace AE::App::Viewports {
namespace {

using VpInput = Editor::EditorViewportInput;
using VpKey = VpInput::Key;

} // namespace

LevelViewport::LevelViewport(Editor::Editor& editor,
                                   Core::EngineCore& engine,
                                   Core::EngineServices& services)
    : m_editor(editor),
      m_engine(engine),
      m_surface(services),
      m_interaction(editor, services.GetEntityManager()) {}

LevelViewport::~LevelViewport() {
    if (m_pieCallbacksRegistered) {
        m_engine.SetUIPointerOrigin(std::nullopt);
        m_engine.SetUIViewportSize(std::nullopt);
        m_engine.SetMouseCursorHandler({});
        m_engine.SetFocusProvider({});
        m_engine.SetQuitGameHandler({});
        m_engine.SetOpenLevelHandler({});
        m_pieCallbacksRegistered = false;
    }
}

std::uint64_t LevelViewport::Render(const Math::Vector2& availableSize,
                                          Math::Vector2& outUsedSize,
                                          const Editor::Editor::ViewportOverlayState& overlayState) {
    const int width = std::max(1, static_cast<int>(availableSize.x));
    const int height = std::max(1, static_cast<int>(availableSize.y));
#if defined(__ANDROID__)
    const bool preview = overlayState.levelAuthoring && !overlayState.gameWorkspaceActive &&
                         m_editor.GetPlayModeState() == Editor::EditorPlayModeState::Edit;
#else
    constexpr bool preview = false;
#endif
    m_surface.UseMotionTargets(preview && overlayState.reducedPreview);
    m_surface.ApplyQualityPreset();
    if (!m_surface.PrepareFrame(width, height)) {
        m_emptyFrame.reset();
        return 0U;
    }

    const Math::Vector2 uiExtent = overlayState.levelHostPixelExtent.value_or(availableSize);
    SyncPlayInEditorHooks(uiExtent, overlayState.levelHostPixelOrigin.value_or(overlayState.input.imageOrigin));
    SyncPlayCameraPose();

    const bool gameWorkspaceActive = overlayState.gameWorkspaceActive;
    m_interaction.ApplyOverlayState(m_surface, overlayState, gameWorkspaceActive);

    std::optional<Scene::Entity> lookThroughCamera;
    if (gameWorkspaceActive) {
        lookThroughCamera = Scene::FindCurrentCameraEntity(m_surface.EntityManager());
        static_cast<void>(m_interaction.UpdateCameraPreviewFlight(false, overlayState.input));
    } else {
        lookThroughCamera = m_interaction.UpdateCameraPreviewFlight(true, overlayState.input);
    }

    const bool isGamePlaying =
        gameWorkspaceActive && (m_editor.GetPlayModeState() == Editor::EditorPlayModeState::Playing);
    const bool isGameMouseCaptured = isGamePlaying && m_editor.IsGameMouseCaptured();

    if (isGameMouseCaptured) {
        if (!m_interaction.IsPreviewingCamera()) {
            UpdatePlayCapturedCamera(overlayState.input);
        }
    } else {
        m_interaction.UpdateInteraction(overlayState, width, height, false);
    }
    m_interaction.AdvanceCameraAndPublishFocus(overlayState.input);

    const bool authoring = preview && !lookThroughCamera && !m_interaction.IsPreviewingCamera();
    const bool skipScene = authoring && overlayState.skipPreviewScene;
    const bool skipComposite = authoring && overlayState.skipPreviewComposite;
    Render::Renderer3D* renderer = nullptr;
    std::optional<EmptyFrame> key;
    bool emptyDocument = false;
    if (authoring) {
        const auto& camera = m_interaction.Camera();
        // Measure motion at a constant aspect so a target-size change cannot sustain it.
        std::array<float, 16> pose{};
        const auto matrix = camera.ViewProjection(1.0F);
        std::copy_n(matrix.Data(), pose.size(), pose.begin());
        overlayState.cameraMoved = m_previousCamera && *m_previousCamera != pose;
        m_previousCamera = pose;
        auto& entities = m_surface.EntityManager();
        // Blank levels still have a scene root, an Outliner viewport and hidden
        // editor proxies. Only these structural entities may survive an idle hit.
        std::size_t structural = 0;
        entities.ForEach<Scene::EditorInternalEntityComponent>(
            [&](Scene::Entity, const Scene::EditorInternalEntityComponent&) { ++structural; });
        entities.ForEach<Scene::SceneRootComponent>(
            [&](Scene::Entity entity, const Scene::SceneRootComponent&) {
                if (!entities.HasComponent<Scene::EditorInternalEntityComponent>(entity)) ++structural;
            });
        entities.ForEach<Scene::OutlinerViewport3DComponent>(
            [&](Scene::Entity entity, const Scene::OutlinerViewport3DComponent&) {
                if (!entities.HasComponent<Scene::EditorInternalEntityComponent>(entity) &&
                    !entities.HasComponent<Scene::SceneRootComponent>(entity)) ++structural;
            });
        emptyDocument = structural == entities.GetEntityCount();
        renderer = dynamic_cast<Render::Renderer3D*>(&m_surface.MutableServices().GetRenderer3D());
        if (renderer && emptyDocument && !skipScene && !skipComposite && !overlayState.disablePreviewCache &&
            overlayState.previewEnvironment && !overlayState.skipPreviewSky && overlayState.previewLines.empty() &&
            overlayState.bones.empty() && overlayState.colliderLines.empty() && m_editor.GetSelectedEntities().empty() &&
            overlayState.materialColorPreview.expired()) {
            const auto& s = overlayState;
            key = EmptyFrame{entities.GetHierarchyVersion(), entities.GetArchetypeVersion(), width, height, static_cast<int>(renderer->GetRendererProfileResolution().effective),
                s.shadingMode, pose, camera.Distance(), m_surface.RenderPass().Grid().Settings(),
                s.gridVisible && !s.skipPreviewGrid, s.previewSun, s.skipPreviewPostAa, s.skipPreviewPost,
                s.previewSunAzimuth, s.previewSunAltitude, s.previewSunEnergy, s.previewAmbientEnergy,
                s.previewSunColor, s.previewSkyColor, s.previewHorizonColor, s.previewGroundColor};
        }
    } else {
        m_previousCamera.reset();
    }
    const bool reuse = key && key == m_emptyFrame && m_emptyTexture != 0;
    if (!reuse) m_emptyFrame.reset();
    if (!reuse && !skipScene) m_surface.ApplyPreviewLighting(overlayState, !gameWorkspaceActive);

    auto* const capture = m_engine.GetProfilerCapture();
    const auto frame = m_engine.GetFrameStats().frameNumber;
    const ae::integration::EditorMeshLayerResult meshResult = [&] {
        const Core::ScopedDiagnosticSpan scene(capture, Core::DiagnosticCategory::Render,
                                              "Level viewport: scene submission", 0U, frame);
        if (reuse || skipScene) return ae::integration::EditorMeshLayerResult{};
        struct PreviewScope {
            Render::Renderer3D* renderer;
            ~PreviewScope() { if (renderer) renderer->SetLevelPreviewOptions({}); }
        } scope{renderer};
        if (renderer) renderer->SetLevelPreviewOptions(
            {true, emptyDocument, overlayState.skipPreviewSky, overlayState.skipPreviewPost});
        const auto preview = !gameWorkspaceActive ? overlayState.materialColorPreview.lock() : nullptr;
        return m_surface.RenderSceneMeshLayer(m_interaction.Camera(), width, height, lookThroughCamera,
                                              gameWorkspaceActive ? std::make_optional(uiExtent) : std::nullopt,
                                              preview.get());
    }();

    const bool wantOverlay = !gameWorkspaceActive && !m_interaction.IsPreviewingCamera();
    m_interaction.UpdateObjectGizmoOverlay(m_surface, overlayState, width, height, lookThroughCamera, wantOverlay);
    m_interaction.ExportViewForHost(overlayState, width, height, wantOverlay);
    outUsedSize = Math::Vector2{static_cast<float>(width), static_cast<float>(height)};

    const auto result = renderer && meshResult.colorTextureId ? renderer->LastLevelPreview()
                                                             : Render::Renderer3D::LevelPreviewResult{};
    if (reuse) {
        overlayState.reusedPreview = true;
        overlayState.sceneDepth.reset();
        overlayState.sceneDepthWidth = overlayState.sceneDepthHeight = 0;
        m_interaction.ExportGridForHost(m_surface, overlayState, false);
        return m_emptyTexture;
    }
    const auto previousFbos = [&] {
        const Core::ScopedDiagnosticSpan overlays(capture, Core::DiagnosticCategory::Render,
                                                 "Level viewport: composite and overlays", 0U, frame);
        // Read Renderer3D depth before opening the overlay pass so a capture
        // does not force a mid-pass store and reload on tile-based GPUs.
        if (overlayState.hostDrawsGizmos && !lookThroughCamera.has_value() && !result.empty &&
            !skipScene && !skipComposite && !(authoring && overlayState.skipPreviewDepth)) {
            const Core::ScopedDiagnosticSpan hostDepth(capture, Core::DiagnosticCategory::Render,
                "Level viewport: editor depth export (CPU submission)", 0U, frame);
            m_interaction.ExportSceneDepthForHost(m_surface, overlayState, width, height);
        } else {
            overlayState.sceneDepth.reset();
            overlayState.sceneDepthWidth = overlayState.sceneDepthHeight = 0;
        }

        const auto previousFbos = m_surface.BeginPass(width, height);
        if (skipComposite || !result.skyCovers || !m_surface.FullscreenVao()) {
            m_surface.RenderPass().RenderBackground(!m_surface.HasActiveWorldEnvironment());
        }
        if (!skipComposite && meshResult.colorTextureId) {
            const Core::ScopedDiagnosticSpan meshComposite(capture, Core::DiagnosticCategory::Render,
                "Level viewport: mesh color and depth composite (CPU submission)", 0U, frame);
            m_surface.BlitMeshLayer(meshResult, m_interaction.Camera(), width, height, result.empty);
        }

        overlayState.selectionMask.clear();
        overlayState.selectionMaskWidth = overlayState.selectionMaskHeight = 0;
        overlayState.hoverMask.clear();
        overlayState.hoverMaskWidth = overlayState.hoverMaskHeight = 0;
        m_interaction.ExportGridForHost(m_surface, overlayState, false);

        if (!m_interaction.IsPreviewingCamera() && !(authoring && overlayState.skipPreviewGrid)) {
            m_surface.RenderPass().RenderGrid(m_interaction.Camera(), width, height);
        }
        if (wantOverlay && !result.empty && !skipScene && !skipComposite) {
            m_interaction.RenderSelectionOutlineOrMask(m_surface, overlayState, width, height);
        }
        m_surface.RenderPass().RenderOverlay(m_interaction.Camera(), width, height);

        return previousFbos;
    }();
    const std::uint64_t resolvedTexture = [&] {
        const Core::ScopedDiagnosticSpan resolve(capture, Core::DiagnosticCategory::Render,
                                                "Level viewport: resolve and post-AA", 0U, frame);
        return m_surface.EndPassAndResolve(width, height, previousFbos,
                                           !gameWorkspaceActive && overlayState.skipPreviewPostAa);
    }();
    // Renderer3D already includes the runtime HUD in the scene layer. Drawing it again here
    // duplicates glyphs (at a different scale on Mobile/Compatibility) and covers image widgets.
    if (key && result.cacheable && resolvedTexture && m_surface.FullscreenVao()) {
        m_emptyFrame = key;
        m_emptyTexture = resolvedTexture;
    }
    return resolvedTexture;
}

void LevelViewport::SyncPlayInEditorHooks(const Math::Vector2& uiExtent, const Math::Vector2& uiOrigin) {
    m_engine.SetUIPointerOrigin(uiOrigin);
    m_engine.SetUIViewportSize(uiExtent);
    if (!m_engine.HasMouseCursorHandler()) {
        m_engine.SetMouseCursorHandler([this](const bool show) { m_editor.SetGameMouseCaptured(!show); });
        m_engine.SetFocusProvider([this] { return m_editor.IsAnyEditorWindowFocused(); });
        m_engine.SetQuitGameHandler([this] { m_gameRequest = GameRequest{true, {}}; });
        m_engine.SetOpenLevelHandler([this](const std::string& path) {
            m_gameRequest = GameRequest{false, path};
            return true;
        });
        m_pieCallbacksRegistered = true;
    }
    if (m_gameRequest.has_value()) {
        const GameRequest request = std::move(*m_gameRequest);
        m_gameRequest.reset();
        if (m_editor.GetPlayModeState() != Editor::EditorPlayModeState::Edit) {
            static_cast<void>(m_editor.StopPlayMode());
            if (!request.quit) {
                const std::filesystem::path level =
                    m_engine.GetServices().GetFileSystem().ResolveRealPath(request.level);
                if (!level.empty() && m_editor.OpenSceneAsset(level)) {
                    static_cast<void>(m_editor.EnterPlayMode());
                }
            }
        }
    }
}

void LevelViewport::SyncPlayCameraPose() {
    const bool inPlay = m_editor.GetPlayModeState() != Editor::EditorPlayModeState::Edit;
    if (inPlay && !m_poseBeforePlay.has_value()) {
        m_poseBeforePlay = m_interaction.CapturePose();
    } else if (!inPlay && m_poseBeforePlay.has_value()) {
        m_interaction.RestorePose(*m_poseBeforePlay);
        m_poseBeforePlay.reset();
    }
}

void LevelViewport::UpdatePlayCapturedCamera(const Editor::EditorViewportInput& input) {
    auto& camera = m_interaction.Camera();
    const auto& prefs = m_editor.GetExtendedPreferences();
    const float orbitSens = static_cast<float>(std::clamp(prefs.orbitSensitivity, 0.05, 10.0));

    if (std::abs(input.mouseDelta.x) > 0.0F || std::abs(input.mouseDelta.y) > 0.0F) {
        camera.Orbit(input.mouseDelta.x * orbitSens, input.mouseDelta.y * orbitSens);
        m_editor.NotifyViewportOrbited();
    }

    // The play view follows the possessed player. It stops following - and holds where it was -
    // once the player has fallen out of the world, so a body that drops through the level never
    // drags the view down with it forever.
    constexpr float kPlayFollowLowestY = -200.0F;
    Scene::IEntityManager& entityManager = m_surface.EntityManager();
    const Scene::Entity player = Scene::ResolvePossessedPlayer(entityManager);
    if (player != Scene::kInvalidEntity &&
        entityManager.HasComponent<Scene::WorldTransformComponent>(player)) {
        const auto& wt = entityManager.GetComponent<Scene::WorldTransformComponent>(player);
        if (Math::IsFinite(wt.worldPosition) && wt.worldPosition.y > kPlayFollowLowestY) {
            camera.SetTarget(ae::math::Vec3{wt.worldPosition.x, wt.worldPosition.y + 1.2F, wt.worldPosition.z});
        }
        return;
    }

    ae::math::Vec3 forward = ae::math::Normalize(camera.Target() - camera.Eye());
    if (ae::math::Length(forward) < 0.001F) {
        forward = ae::math::Vec3{0.0F, 0.0F, -1.0F};
    }
    const ae::math::Vec3 up{0.0F, 1.0F, 0.0F};
    const ae::math::Vec3 right = ae::math::Normalize(ae::math::Cross(forward, up));

    ae::math::Vec3 moveDir{0.0F, 0.0F, 0.0F};
    if (input.IsKeyDown(VpKey::W)) {
        moveDir = moveDir + forward;
    }
    if (input.IsKeyDown(VpKey::S)) {
        moveDir = moveDir - forward;
    }
    if (input.IsKeyDown(VpKey::D)) {
        moveDir = moveDir + right;
    }
    if (input.IsKeyDown(VpKey::A)) {
        moveDir = moveDir - right;
    }
    if (input.IsKeyDown(VpKey::Space)) {
        moveDir = moveDir + up;
    }
    if (input.IsKeyDown(VpKey::LeftCtrl) || input.IsKeyDown(VpKey::C)) {
        moveDir = moveDir - up;
    }

    const float moveLen = ae::math::Length(moveDir);
    if (moveLen > 0.001F) {
        const float flySpeed =
            (input.IsKeyDown(VpKey::LeftShift) ? 22.0F : 8.0F) * std::max(0.001F, input.deltaTime);
        moveDir = moveDir * (flySpeed / moveLen);
        camera.SetTarget(camera.Target() + moveDir);
    }
}

} // namespace AE::App::Viewports
