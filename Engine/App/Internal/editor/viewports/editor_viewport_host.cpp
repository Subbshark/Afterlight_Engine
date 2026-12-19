// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_viewport_host.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "camera_preview_viewport.h"
#include "engine_core.h"
#include "entity_viewport.h"
#include "level_viewport.h"
#include "montage_viewport.h"
#include "plugin_services_editor.h"
#include "retarget_viewport.h"
#include "vector2.h"
#include "vfx_viewport.h"
#include "widget_preview_viewport.h"

namespace AE::App::Viewports {

namespace {

template <std::size_t N>
void CopyText(char (&destination)[N], const std::string_view source) noexcept {
    const std::size_t count = std::min(source.size(), N - 1U);
    if (count != 0U) {
        std::copy_n(source.data(), count, destination);
    }
    destination[count] = '\0';
}

std::string_view BackendPreferenceName(const Core::RenderBackendPreference preference) noexcept {
    switch (preference) {
    case Core::RenderBackendPreference::Auto: return "Auto";
    case Core::RenderBackendPreference::OpenGL: return "OpenGL";
    case Core::RenderBackendPreference::Vulkan: return "Vulkan";
    case Core::RenderBackendPreference::Null: return "Null";
    }
    return {};
}

} // namespace

struct EditorViewportHost::Impl final {
    Impl(Editor::Editor& editorRef, Core::EngineCore& engineRef)
        : editor(editorRef), engine(engineRef) {}

    Editor::Editor& editor;
    Core::EngineCore& engine;
    std::unique_ptr<LevelViewport> level;
    std::optional<std::uint64_t> levelFrame;
    std::uint32_t levelWidth = 0U;
    std::uint32_t levelHeight = 0U;
    std::uint64_t levelCpuRenderNs = 0U;

    // Document previews own their renderer and can outlive a settings save. Mirror only
    // the active tone mapper; their own quality preset and studio lighting stay independent.
    Core::EngineServices& ViewportServices() {
        auto& services = editor.GetActiveServices();
        auto& projectRenderer = engine.GetServices().GetRenderer3D();
        auto& renderer = services.GetRenderer3D();
        if (&renderer != &projectRenderer) {
            const auto project = projectRenderer.GetPostProcessSettings();
            auto preview = renderer.GetPostProcessSettings();
            if (preview.toneMappingMethod != project.toneMappingMethod ||
                preview.acesToneMappingEnabled != project.acesToneMappingEnabled) {
                preview.toneMappingMethod = project.toneMappingMethod;
                preview.acesToneMappingEnabled = project.acesToneMappingEnabled;
                renderer.SetPostProcessSettings(preview);
            }
        }
        return services;
    }

    static void ReadLevelDiagnostics(const void* user, AeLevelRenderSnapshot& snapshot) noexcept {
        const auto& self = *static_cast<const Impl*>(user);
        const Core::EngineServices& services = self.editor.GetActiveServices();
        CopyText(snapshot.requestedBackend, BackendPreferenceName(self.engine.GetConfig().renderBackendPreference));
        CopyText(snapshot.activeBackend, services.GetRenderDevice().GetBackendName());
        const auto profile = services.GetRenderer3D().GetRendererProfileResolution();
        CopyText(snapshot.requestedProfile, Platform::GetRendererProfileDisplayName(profile.requested));
        CopyText(snapshot.effectiveProfile, Platform::GetRendererProfileDisplayName(profile.effective));
        if (profile.fallbackApplied) {
            CopyText(snapshot.profileFallbackReason, profile.fallbackReason);
        }
        const auto current = self.engine.GetFrameStats().frameNumber;
        // A plugin window may refresh before the Level Viewport draws in the same UI tick.
        if (self.level != nullptr && self.level->Services() == &services && self.levelFrame.has_value() &&
            current >= *self.levelFrame && current - *self.levelFrame <= 1U) {
            snapshot.hasFrame = 1U;
            snapshot.width = self.levelWidth;
            snapshot.height = self.levelHeight;
            snapshot.cpuRenderNs = self.levelCpuRenderNs;
        }
    }
    std::unique_ptr<CameraPreviewViewport> cameraPreview;
    std::unique_ptr<EntityViewport> entity;
    std::unique_ptr<WidgetPreviewViewport> widgetPreview;
    std::unique_ptr<RetargetViewport> retarget;
    std::unique_ptr<MontageViewport> montage;
    // Each plugin preview owns a scene. Switching between them must not reset its orbit.
    std::unordered_map<const Core::EngineServices*, std::unique_ptr<MontageViewport>> studios;
    std::unique_ptr<VfxViewport> vfx;
};

EditorViewportHost::EditorViewportHost(Editor::Editor& editor, Core::EngineCore& engine)
    : m_impl(std::make_unique<Impl>(editor, engine)) {}

EditorViewportHost::~EditorViewportHost() {
    if (m_impl != nullptr) {
        UnbindFromEditor(m_impl->editor);
    }
}

void EditorViewportHost::BindToEditor(Editor::Editor& editor) {
    Impl* const impl = m_impl.get();
    Editor::Editor::EditorViewports viewports{};

    viewports.level = [impl](const Math::Vector2& availableSize, Math::Vector2& outUsedSize,
                             const Editor::Editor::ViewportOverlayState& overlayState) -> std::uint64_t {
        Core::EngineServices& services = impl->ViewportServices();
        if (impl->level == nullptr || impl->level->Services() != &services) {
            impl->level.reset();
            impl->level = std::make_unique<LevelViewport>(impl->editor, impl->engine, services);
        }
        impl->levelFrame.reset();
        const auto started = std::chrono::steady_clock::now();
        const std::uint64_t texture = impl->level->Render(availableSize, outUsedSize, overlayState);
        if (texture != 0U) {
            const auto elapsed = std::chrono::steady_clock::now() - started;
            impl->levelFrame = impl->engine.GetFrameStats().frameNumber;
            impl->levelWidth = static_cast<std::uint32_t>(outUsedSize.x);
            impl->levelHeight = static_cast<std::uint32_t>(outUsedSize.y);
            impl->levelCpuRenderNs = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
        }
        return texture;
    };

    viewports.cameraPreview = [impl](const Math::Vector2& availableSize, Math::Vector2& outUsedSize,
                                     const Editor::Editor::ViewportOverlayState& overlayState) -> std::uint64_t {
        Core::EngineServices& services = impl->ViewportServices();
        if (impl->cameraPreview == nullptr || impl->cameraPreview->Services() != &services) {
            impl->cameraPreview.reset();
            impl->cameraPreview = std::make_unique<CameraPreviewViewport>(impl->editor, services);
        }
        return impl->cameraPreview->Render(availableSize, outUsedSize, overlayState);
    };

    viewports.entity = [impl](const Math::Vector2& availableSize, Math::Vector2& outUsedSize,
                              const Editor::Editor::ViewportOverlayState& overlayState) -> std::uint64_t {
        Core::EngineServices& services = impl->ViewportServices();
        if (impl->entity == nullptr || impl->entity->Services() != &services) {
            impl->entity.reset();
            impl->entity = std::make_unique<EntityViewport>(impl->editor, services);
        }
        return impl->entity->Render(availableSize, outUsedSize, overlayState);
    };

    viewports.widgetPreview = [impl](const Math::Vector2& availableSize, Math::Vector2& outUsedSize,
                                     const Editor::Editor::ViewportOverlayState& overlayState) -> std::uint64_t {
        Core::EngineServices& services = impl->ViewportServices();
        if (impl->widgetPreview == nullptr || impl->widgetPreview->Services() != &services) {
            impl->widgetPreview.reset();
            impl->widgetPreview = std::make_unique<WidgetPreviewViewport>(impl->editor, services);
        }
        return impl->widgetPreview->Render(availableSize, outUsedSize, overlayState);
    };

    viewports.retarget = [impl](const Math::Vector2& availableSize, Math::Vector2& outUsedSize,
                                const Editor::Editor::ViewportOverlayState& overlayState) -> std::uint64_t {
        Core::EngineServices& services = impl->ViewportServices();
        if (impl->retarget == nullptr || impl->retarget->Services() != &services) {
            impl->retarget.reset();
            impl->retarget = std::make_unique<RetargetViewport>(impl->editor, services);
        }
        return impl->retarget->Render(availableSize, outUsedSize, overlayState);
    };

    viewports.montage = [impl](const Math::Vector2& availableSize, Math::Vector2& outUsedSize,
                               const Editor::Editor::ViewportOverlayState& overlayState) -> std::uint64_t {
        Core::EngineServices& services = impl->ViewportServices();
        if (impl->montage == nullptr || impl->montage->Services() != &services) {
            impl->montage.reset();
            impl->montage = std::make_unique<MontageViewport>(impl->editor, services);
        }
        return impl->montage->Render(availableSize, outUsedSize, overlayState);
    };

    viewports.vfx = [impl](const Math::Vector2& availableSize, Math::Vector2& outUsedSize,
                           const Editor::Editor::ViewportOverlayState& overlayState) -> std::uint64_t {
        Core::EngineServices& services = impl->ViewportServices();
        if (impl->vfx == nullptr || impl->vfx->Services() != &services) {
            impl->vfx.reset();
            impl->vfx = std::make_unique<VfxViewport>(impl->editor, services);
        }
        return impl->vfx->Render(availableSize, outUsedSize, overlayState);
    };

    viewports.studio = [impl](const Math::Vector2& availableSize, Math::Vector2& outUsedSize,
                              const Editor::Editor::ViewportOverlayState& overlayState) -> std::uint64_t {
        Core::EngineServices& services = impl->ViewportServices();
        auto& studio = impl->studios[&services];
        if (studio == nullptr) {
            studio = std::make_unique<MontageViewport>(impl->editor, services, /*directOrbit=*/true);
        }
        return studio->Render(availableSize, outUsedSize, overlayState);
    };

    editor.SetEditorViewports(std::move(viewports));
    PluginServices::BindLevelRenderDiagnostics(impl, &Impl::ReadLevelDiagnostics);
    PluginServices::BindLevelCamera(impl, [](void* user, AeLevelPose& pose, bool restore) {
        auto& self = *static_cast<Impl*>(user);
        if (!self.level || self.level->Services() != &self.editor.GetActiveServices() || !self.levelFrame) return false;
        const auto frame = self.engine.GetFrameStats().frameNumber;
        if (frame < *self.levelFrame || frame - *self.levelFrame > 1U) return false;
        auto* interaction = self.level->BookmarkInteraction();
        if (!interaction) return false;
        using View = Editor::Editor::ViewportView;
        static_assert(static_cast<unsigned>(View::Left) == 6U);
        if (restore) {
            interaction->RestoreBookmark({{pose.x, pose.y, pose.z}, pose.yaw, pose.pitch, pose.distance,
                                          pose.orthographic != 0}, pose.fovY, static_cast<View>(pose.facing),
                                         pose.automaticOrtho != 0);
        } else {
            const auto p = interaction->CapturePose();
            pose = {sizeof(pose), p.target.x, p.target.y, p.target.z, p.yaw, p.pitch, p.distance,
                    interaction->Camera().Settings().fovYRadians, p.orthographic,
                    static_cast<std::uint32_t>(self.editor.GetViewportView()),
                    self.editor.IsViewportOrthographicAutomatic()};
        }
        return true;
    });
}

void EditorViewportHost::UnbindFromEditor(Editor::Editor& editor) {
    PluginServices::BindLevelCamera(nullptr, nullptr);
    PluginServices::BindLevelRenderDiagnostics(nullptr, nullptr);
    editor.ClearEditorViewports();
}

void EditorViewportHost::ForgetServices(const Core::EngineServices& services) {
    const auto forget = [&services](auto& viewport) {
        if (viewport != nullptr && viewport->Services() == &services) {
            viewport.reset();
        }
    };
    forget(m_impl->level);
    if (m_impl->level == nullptr) {
        m_impl->levelFrame.reset();
    }
    forget(m_impl->cameraPreview);
    forget(m_impl->entity);
    forget(m_impl->widgetPreview);
    forget(m_impl->retarget);
    forget(m_impl->montage);
    forget(m_impl->vfx);
    m_impl->studios.erase(&services);
}

} // namespace AE::App::Viewports
