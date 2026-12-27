// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <chrono>
#include "editor_vfx_scene_preview.h"
#include "vfx_draw_list.h"

// GL/glew.h (pulled in via gl_api.h) must be included before anything that might transitively pull
// <GLFW/glfw3.h>, or GLFW's bundled GL header conflicts with GLEW's.
#include "ae/render/gl_api.h"

#include <cstdint>
#include <optional>
#include <string_view>

#include "editor.h"
#include "integration/editor_mesh_layer.h"
#include "ae/camera/orbit_camera.h"
#include "ae/render/infinite_grid_renderer.h"
#include "ae/render/shader_program.h"
#include "ae/render/studio_backdrop_renderer.h"
#include "vector2.h"
#include "viewport_render_pass.h"

namespace AE::Core {
class EngineServices;
}

namespace AE::Scene {
class IEntityManager;
}

namespace AE::App::Viewports {

/// Owns the low-level OpenGL offscreen rendering surface bound to one `EngineServices` scene.
///
/// Manages lazy GLEW initialization, the `ViewportRenderPass`, MSAA + resolve framebuffers, the
/// fullscreen mesh-blit pass that composites `EditorMeshLayer` colour and depth into the shared
/// framebuffer, lazy `StudioBackdropRenderer`, preview lighting/environment resolution, and axis
/// palette seeding. Composed by every dedicated editor viewport without forcing any viewport to
/// inherit unrelated camera, gizmo, or Play-in-Editor state.
class ViewportSurface final {
public:
    explicit ViewportSurface(Core::EngineServices& services);
    ~ViewportSurface();

    ViewportSurface(const ViewportSurface&) = delete;
    ViewportSurface& operator=(const ViewportSurface&) = delete;
    ViewportSurface(ViewportSurface&&) = delete;
    ViewportSurface& operator=(ViewportSurface&&) = delete;

    /// Fullscreen-triangle vertex shader shared by fullscreen surface passes (mesh blit & depth).
    static constexpr std::string_view kFullscreenTriangleVertexShader = R"(#version 330 core
void main() {
    vec2 pos = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);
}
)";

    [[nodiscard]] const Core::EngineServices* Services() const noexcept { return &m_services; }
    [[nodiscard]] Core::EngineServices& MutableServices() noexcept { return m_services; }
    [[nodiscard]] Scene::IEntityManager& EntityManager() noexcept { return m_entityManager; }
    [[nodiscard]] const Scene::IEntityManager& EntityManager() const noexcept { return m_entityManager; }

    /// Resolved viewport surface settings derived from the active effective RendererProfile.
    struct QualityConfig final {
        int msaaSamples = 0;
        int fxaaQuality = 1;
        float casSharpen = 0.20F;
        bool ssaoEnabled = false;
        std::uint32_t ssaoQuality = 0U;
        std::uint32_t shadowAtlasResolution = 1024U;
        float maxAnisotropy = 4.0F;
        std::int32_t scalabilityMode = 1;
        bool gpuOutlineOnly = false;
        bool bloomEnabled = false;
    };

    /// Resolves viewport surface settings from the active effective RendererProfile.
    [[nodiscard]] QualityConfig ResolveQualityConfig(Platform::RendererProfile effective);

    /// Applies post-processing and lighting policy, independent of the host's target size.
    void ApplyQualityPreset();
    void UseMotionTargets(bool reduced);

    /// True when the active profile prefers GPU-side selection outlines (avoiding glReadPixels).
    [[nodiscard]] bool PreferGpuSelectionOutline() const noexcept { return m_gpuOutlineOnly; }

    /// True when the renderer is running the ultra-lightweight Compatibility profile.
    [[nodiscard]] bool IsCompatibilityProfile() const noexcept {
        return m_appliedEffectiveProfile == 0;
    }

    /// Ensures GLEW, `ViewportRenderPass`, and sized scene/MSAA/resolve framebuffers are ready.
    [[nodiscard]] bool PrepareFrame(int width, int height);

    [[nodiscard]] ae::app::ViewportRenderPass& RenderPass() noexcept { return *m_renderPass; }
    [[nodiscard]] const ae::app::ViewportRenderPass& RenderPass() const noexcept { return *m_renderPass; }
    [[nodiscard]] ae::integration::EditorMeshLayer& MeshLayer() noexcept { return m_meshLayer; }
    [[nodiscard]] const ae::render::StudioBackdropRenderer* StudioBackdrop();

    /// Returns the active drawing framebuffer (MSAA FBO when multisampled, otherwise single-sample scene FBO).
    [[nodiscard]] GLuint ActiveDrawFbo() const noexcept { return m_msaaFbo != 0U ? m_msaaFbo : m_sceneFbo; }
    [[nodiscard]] GLuint MsaaFbo() const noexcept { return ActiveDrawFbo(); }
    [[nodiscard]] GLuint ResolveFbo() const noexcept { return m_resolveFbo; }
    [[nodiscard]] GLuint ResolveColorTexture() const noexcept { return m_resolveColorTexture; }
    [[nodiscard]] GLuint FullscreenVao();

    [[nodiscard]] bool HasActiveWorldEnvironment() const;
    [[nodiscard]] bool HasAuthoredDirectionalLight() const;

    void SetShadingMode(std::int32_t mode);
    void ApplyPreviewLighting(const Editor::Editor::ViewportOverlayState& overlayState,
                                 bool previewAllowed, bool preferSceneSun = false);
    void ApplyAxisPalette(Editor::Editor& editor,
                             const Editor::Editor::ViewportOverlayState& overlayState);
    void ApplyGridAppearance(const Editor::Editor& editor,
                                const Editor::Editor::ViewportOverlayState& overlayState,
                                bool visible,
                                ae::render::GridPlane plane);

    [[nodiscard]] ae::integration::EditorMeshLayerResult RenderSceneMeshLayer(
        const ae::camera::OrbitCamera& camera,
        int width,
        int height,
        std::optional<Scene::Entity> lookThroughCamera = std::nullopt,
        std::optional<Math::Vector2> screenUiExtent = std::nullopt,
        const Render::MaterialColorPreview* materialColorPreview = nullptr,
        bool authoringVfx = false,
        const VFX::VfxWorld* runtimeVfx = nullptr);

    struct FramebufferBindings final {
        GLint draw = 0;
        GLint read = 0;
    };

    /// Binds and clears the active draw framebuffer; preserve split read/draw bindings for the caller.
    [[nodiscard]] FramebufferBindings BeginPass(int width, int height);

    /// Writes `EditorMeshLayer` colour and real scene depth into the currently bound framebuffer.
    bool BlitMeshLayer(const ae::integration::EditorMeshLayerResult& meshResult,
                          const ae::camera::OrbitCamera& camera,
                          int width,
                          int height,
                          bool mobileLevel = false,
                          bool emptyScene = false);

    /// Resolves MSAA if needed; returns the scene texture directly when post processing is off.
    /// Restores both caller framebuffer bindings, even when they refer to different targets.
    [[nodiscard]] std::uint64_t EndPassAndResolve(int width, int height, FramebufferBindings previousFbos,
                                                  bool skipPostAa = false, bool authoringPreview = true);

private:
    [[nodiscard]] bool UseMobilePreviewPath() const;
    [[nodiscard]] bool WantsPostAa() const noexcept { return m_fxaaQuality > 0 || m_casSharpen > 0.001F; }
    [[nodiscard]] bool EnsureGlewInitialized();
    [[nodiscard]] bool EnsureRenderPass();
    [[nodiscard]] bool EnsureFramebuffers(int width, int height);
    void DestroyFramebuffers();
    [[nodiscard]] bool EnsureMeshBlitResources();
    [[nodiscard]] bool EnsurePostAaResources();
    void SeedEditorAxisColorsFromDefaults(Editor::Editor& editor);

    Editor::EditorVfxScenePreview m_vfxScenePreview;
    Render::VfxDrawList m_authoringVfxDrawList;
    std::optional<std::chrono::steady_clock::time_point> m_previousVfxPreviewTick;
    Core::EngineServices& m_services;
    Scene::IEntityManager& m_entityManager;
    ae::integration::EditorMeshLayer m_meshLayer;
    std::optional<ae::app::ViewportRenderPass> m_renderPass;
    std::optional<ae::render::StudioBackdropRenderer> m_studio;
    bool m_studioTried = false;

    bool m_glewInitialized = false;
    struct MotionTargets {
        GLuint msaaFbo{}, msaaColor{}, msaaDepth{}, sceneFbo{}, sceneColor{}, sceneDepth{}, resolveFbo{}, resolveColor{};
        int width{}, height{}, samples = -1;
    } m_inactiveTargets;
    bool m_motionTargets = false;
    void SwapTargets();
    GLuint m_msaaFbo = 0U;
    GLuint m_msaaColorRb = 0U;
    GLuint m_msaaDepthRb = 0U;
    GLuint m_sceneFbo = 0U;
    GLuint m_sceneColorTexture = 0U;
    GLuint m_sceneDepthRb = 0U;
    GLuint m_resolveFbo = 0U;
    GLuint m_resolveColorTexture = 0U;
    int m_framebufferWidth = 0;
    int m_framebufferHeight = 0;
    int m_allocatedMsaaSamples = -1;
    int m_maxSamplesCache = -1;
    int m_maxFramebufferDimension = -1;

    int m_desiredMsaaSamples = 0;
    int m_fxaaQuality = 0;
    float m_casSharpen = 0.0F;
    bool m_gpuOutlineOnly = true;
    int m_appliedEffectiveProfile = -1;

    struct MeshBlitUniforms final {
        GLint meshColor = -1;
        GLint hasDepth = -1;
        GLint directSceneDepth = -1;
        GLint perspectiveOrbitDepth = -1;
        GLint sceneDepth = -1;
        GLint sceneInvViewProj = -1;
        GLint viewProj = -1;
        GLint outSize = -1;
    };
    struct PostAaUniforms final {
        GLint sceneColor = -1;
        GLint invSize = -1;
        GLint fxaaQuality = -1;
        GLint casSharpen = -1;
        GLint mobileLevel = -1;
    };

    std::optional<ae::render::ShaderProgram> m_meshBlitProgram;
    MeshBlitUniforms m_meshBlitUniforms{};
    bool m_meshBlitFailed = false;
    std::optional<ae::render::ShaderProgram> m_postAaProgram;
    PostAaUniforms m_postAaUniforms{};
    bool m_postAaFailed = false;
    GLuint m_meshBlitVao = 0U;
    bool m_lastRenderUsedLookThroughCamera = false;
};

} // namespace AE::App::Viewports
