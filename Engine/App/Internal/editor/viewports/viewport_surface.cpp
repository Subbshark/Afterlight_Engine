// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "viewport_surface.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "engine_services.h"
#include "i_scene_graph.h"
#include "world_transform_component.h"
#include "quaternion.h"
#include "i_project_file_index.h"
#include "particle_render_bridge.h"
#include "integration/math_conversions.h"
#include "gl_render_device.h"
#include "i_entity_manager.h"
#include "logging_macros.h"
#include "preview_lighting.h"
#include "sky_3d.h"
#include "vector3.h"
#include "world_environment_3d.h"

namespace AE::App::Viewports {
namespace {

// Coverage comes from alpha, not depth: Renderer3D's tone-mapping pass reports which pixels it
// actually drew by writing alpha 1 there and 0 elsewhere (see fullscreen_quad.glsl), because the
// depth attachment handed to RenderFrameToTarget is cleared by that pass and never written,
// and the scene's own clear colour is indistinguishable from dark geometry.
constexpr std::string_view kMeshBlitFragmentShader = R"(#version 330 core
uniform sampler2D uMeshColor;
// GLES sampler precision determines texelFetch precision independently of float defaults.
uniform highp sampler2D uSceneDepth;
uniform int uHasDepth;
uniform int uDirectSceneDepth;
uniform bool uPerspectiveOrbitDepth;
uniform mat4 uSceneInvViewProj;
uniform mat4 uViewProj;
uniform vec2 uOutSize;
out vec4 FragColor;
void main() {
    vec4 meshColor = texelFetch(uMeshColor, ivec2(gl_FragCoord.xy), 0);
    if (meshColor.a < 0.01) {
        discard;
    }
    float coverageAlpha = meshColor.a >= 0.74 ? 1.0 : smoothstep(0.01, 0.74, meshColor.a);
    FragColor = vec4(meshColor.rgb, coverageAlpha);
    if (uHasDepth <= 0) {
        // A verified empty scene contains only sky. Keep the grid visible.
        gl_FragDepth = uHasDepth < 0 ? 1.0 : 0.0;
        return;
    }
    if (uPerspectiveOrbitDepth) {
        // With matching perspective planes, Renderer3D's [0,1] NDC z is
        // exactly the orbit camera's window depth. Undo the GLES viewport
        // transform without a round trip through world space.
        float d = texelFetch(uSceneDepth, ivec2(gl_FragCoord.xy), 0).r;
        gl_FragDepth = d >= 0.999999 ? 1.0 : clamp(2.0 * d - 1.0, 0.0, 1.0);
        return;
    }
    ivec2 depthSize = textureSize(uSceneDepth, 0);
    vec2 uv = gl_FragCoord.xy / max(uOutSize, vec2(1.0));
    ivec2 depthCoord = clamp(ivec2(uv * vec2(depthSize)), ivec2(0), max(depthSize - ivec2(1), ivec2(0)));
    float d = texelFetch(uSceneDepth, depthCoord, 0).r;
    if (d >= 0.999999) {
        gl_FragDepth = 1.0;
        return;
    }
    if (uDirectSceneDepth != 0) {
        gl_FragDepth = clamp(d, 0.0, 1.0);
        return;
    }
    vec4 world = uSceneInvViewProj * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
    world /= max(abs(world.w), 1.0e-6);
    vec4 clip = uViewProj * vec4(world.xyz, 1.0);
    gl_FragDepth = clamp((clip.z / max(abs(clip.w), 1.0e-6)) * 0.5 + 0.5, 0.0, 1.0);
}
)";

// Single-pass Post-Composite FXAA 3.11 + AMD FidelityFX Contrast-Adaptive Sharpening (CAS).
// Runs ONCE after sky, PBR meshes, infinite grid, and GPU selection outline are composited so
// silhouettes, fine mesh edges, and grid lines are smoothed without double-blurring, then crisped
// with zero extra texture taps via adaptive anti-ringing CAS.
constexpr std::string_view kPostAaCasFragmentShader = R"(#version 330 core
uniform sampler2D uSceneColor;
uniform vec2 uInvSize;
uniform int uFxaaQuality;
uniform float uCasSharpen;
uniform bool uMobileLevel;
out vec4 FragColor;

float Luma(vec3 rgb) {
    return dot(rgb, vec3(0.299, 0.587, 0.114));
}

void main() {
    vec2 uv = gl_FragCoord.xy * uInvSize;
    vec4 centerSample;
    vec3 cN, cS, cE, cW;
    if (uMobileLevel) {
        // Same-sized RGBA8 input and output. Fetch pixel centers directly.
        // Fractional edge searches below still use the linear sampler.
        ivec2 p = ivec2(gl_FragCoord.xy);
        ivec2 last = textureSize(uSceneColor, 0) - 1;
        centerSample = texelFetch(uSceneColor, p, 0);
        cN = texelFetch(uSceneColor, min(p + ivec2(0, 1), last), 0).rgb;
        cS = texelFetch(uSceneColor, max(p - ivec2(0, 1), ivec2(0)), 0).rgb;
        cE = texelFetch(uSceneColor, min(p + ivec2(1, 0), last), 0).rgb;
        cW = texelFetch(uSceneColor, max(p - ivec2(1, 0), ivec2(0)), 0).rgb;
        // Zero contrast cannot trigger FXAA and CAS preserves a constant.
        if (cN == centerSample.rgb && cS == cN && cE == cN && cW == cN) {
            FragColor = centerSample;
            return;
        }
    } else {
        centerSample = texture(uSceneColor, uv);
        cN = texture(uSceneColor, uv + vec2(0.0, uInvSize.y)).rgb;
        cS = texture(uSceneColor, uv - vec2(0.0, uInvSize.y)).rgb;
        cE = texture(uSceneColor, uv + vec2(uInvSize.x, 0.0)).rgb;
        cW = texture(uSceneColor, uv - vec2(uInvSize.x, 0.0)).rgb;
    }
    vec3 color = centerSample.rgb;

    if (uFxaaQuality > 0) {
        float lumaM = Luma(color);
        float lumaN = Luma(cN);
        float lumaS = Luma(cS);
        float lumaE = Luma(cE);
        float lumaW = Luma(cW);

        float lumaMin = min(lumaM, min(min(lumaN, lumaS), min(lumaE, lumaW)));
        float lumaMax = max(lumaM, max(max(lumaN, lumaS), max(lumaE, lumaW)));
        float lumaRange = lumaMax - lumaMin;

        if (lumaRange >= max(0.0312, lumaMax * 0.125)) {
            float lumaNW = Luma(texture(uSceneColor, uv + vec2(-uInvSize.x, uInvSize.y)).rgb);
            float lumaNE = Luma(texture(uSceneColor, uv + vec2(uInvSize.x, uInvSize.y)).rgb);
            float lumaSW = Luma(texture(uSceneColor, uv + vec2(-uInvSize.x, -uInvSize.y)).rgb);
            float lumaSE = Luma(texture(uSceneColor, uv + vec2(uInvSize.x, -uInvSize.y)).rgb);

            float lumaNS = lumaN + lumaS;
            float lumaWE = lumaW + lumaE;
            float lumaNWSW = lumaNW + lumaSW;
            float lumaNENE = lumaNE + lumaSE;
            float lumaNWNE = lumaNW + lumaNE;
            float lumaSWSE = lumaSW + lumaSE;

            float edgeHorz = abs(-2.0 * lumaW + lumaNWSW) + abs(-2.0 * lumaM + lumaNS) * 2.0 +
                             abs(-2.0 * lumaE + lumaNENE);
            float edgeVert = abs(-2.0 * lumaN + lumaNWNE) + abs(-2.0 * lumaM + lumaWE) * 2.0 +
                             abs(-2.0 * lumaS + lumaSWSE);
            bool isHorz = (edgeHorz >= edgeVert);

            float luma1 = isHorz ? lumaS : lumaW;
            float luma2 = isHorz ? lumaN : lumaE;
            float grad1 = luma1 - lumaM;
            float grad2 = luma2 - lumaM;
            bool is1Steepest = abs(grad1) >= abs(grad2);
            float gradScaled = 0.25 * max(abs(grad1), abs(grad2));

            float stepLength = isHorz ? uInvSize.y : uInvSize.x;
            float lumaLocalAvg = 0.0;
            if (is1Steepest) {
                stepLength = -stepLength;
                lumaLocalAvg = 0.5 * (luma1 + lumaM);
            } else {
                lumaLocalAvg = 0.5 * (luma2 + lumaM);
            }

            vec2 currentUv = uv;
            if (isHorz) {
                currentUv.y += stepLength * 0.5;
            } else {
                currentUv.x += stepLength * 0.5;
            }

            vec2 offset = isHorz ? vec2(uInvSize.x, 0.0) : vec2(0.0, uInvSize.y);
            vec2 uv1 = currentUv - offset;
            vec2 uv2 = currentUv + offset;

            float lumaEnd1 = Luma(texture(uSceneColor, uv1).rgb) - lumaLocalAvg;
            float lumaEnd2 = Luma(texture(uSceneColor, uv2).rgb) - lumaLocalAvg;
            bool reached1 = abs(lumaEnd1) >= gradScaled;
            bool reached2 = abs(lumaEnd2) >= gradScaled;
            bool reachedBoth = reached1 && reached2;

            if (!reached1) {
                uv1 -= offset;
            }
            if (!reached2) {
                uv2 += offset;
            }

            int maxSteps = (uFxaaQuality >= 2) ? 6 : 3;
            for (int i = 0; i < 6; ++i) {
                if (i >= maxSteps || reachedBoth) {
                    break;
                }
                float stepMul = (i >= 3) ? 2.0 : 1.5;
                if (!reached1) {
                    lumaEnd1 = Luma(texture(uSceneColor, uv1).rgb) - lumaLocalAvg;
                    reached1 = abs(lumaEnd1) >= gradScaled;
                }
                if (!reached2) {
                    lumaEnd2 = Luma(texture(uSceneColor, uv2).rgb) - lumaLocalAvg;
                    reached2 = abs(lumaEnd2) >= gradScaled;
                }
                reachedBoth = reached1 && reached2;
                if (!reached1) {
                    uv1 -= offset * stepMul;
                }
                if (!reached2) {
                    uv2 += offset * stepMul;
                }
            }

            float dist1 = isHorz ? (uv.x - uv1.x) : (uv.y - uv1.y);
            float dist2 = isHorz ? (uv2.x - uv.x) : (uv2.y - uv.y);
            bool isDir1 = dist1 < dist2;
            float distFinal = min(dist1, dist2);
            float edgeThickness = max(dist1 + dist2, 1.0e-5);
            float pixelOffset = -distFinal / edgeThickness + 0.5;

            bool isLumaCenterSmaller = lumaM < lumaLocalAvg;
            bool correctVariation = ((isDir1 ? lumaEnd1 : lumaEnd2) < 0.0) != isLumaCenterSmaller;
            float finalOffset = correctVariation ? pixelOffset : 0.0;

            float lumaAvg = (1.0 / 12.0) * (2.0 * (lumaNS + lumaWE) + lumaNWSW + lumaNENE);
            float subpix1 = clamp(abs(lumaAvg - lumaM) / max(lumaRange, 1.0e-5), 0.0, 1.0);
            float subpix2 = (-2.0 * subpix1 + 3.0) * subpix1 * subpix1;
            float subpixOffset = subpix2 * subpix2 * 0.65;

            finalOffset = max(finalOffset, subpixOffset);
            vec2 finalUv = uv;
            if (isHorz) {
                finalUv.y += finalOffset * stepLength;
            } else {
                finalUv.x += finalOffset * stepLength;
            }
            color = texture(uSceneColor, finalUv).rgb;
        }
    }

    if (uCasSharpen > 0.001) {
        vec3 mn = min(color, min(min(cN, cS), min(cE, cW)));
        vec3 mx = max(color, max(max(cN, cS), max(cE, cW)));
        vec3 amp = clamp(min(mn, 1.0 - mx) / max(mx, vec3(1.0e-4)), 0.0, 1.0);
        amp = sqrt(amp);
        float peak = -1.0 / mix(8.0, 5.0, clamp(uCasSharpen, 0.0, 1.0));
        vec3 w = amp * peak;
        color = clamp((color + (cN + cS + cE + cW) * w) / (1.0 + 4.0 * w), 0.0, 1.0);
    }

    FragColor = vec4(color, centerSample.a);
}
)";

} // namespace

ViewportSurface::ViewportSurface(Core::EngineServices& services)
    : m_services(services), m_entityManager(services.GetEntityManager()), m_meshLayer(services) {}

void ViewportSurface::SwapTargets() {
    auto& t = m_inactiveTargets;
    std::swap(m_msaaFbo, t.msaaFbo);
    std::swap(m_msaaColorRb, t.msaaColor);
    std::swap(m_msaaDepthRb, t.msaaDepth);
    std::swap(m_sceneFbo, t.sceneFbo);
    std::swap(m_sceneColorTexture, t.sceneColor);
    std::swap(m_sceneDepthRb, t.sceneDepth);
    std::swap(m_resolveFbo, t.resolveFbo);
    std::swap(m_resolveColorTexture, t.resolveColor);
    std::swap(m_framebufferWidth, t.width);
    std::swap(m_framebufferHeight, t.height);
    std::swap(m_allocatedMsaaSamples, t.samples);
}

void ViewportSurface::UseMotionTargets(bool reduced) {
    if (reduced != m_motionTargets) {
        SwapTargets();
        m_meshLayer.SwapMotionTarget();
        m_motionTargets = reduced;
    }
}

ViewportSurface::~ViewportSurface() {
    DestroyFramebuffers();
    SwapTargets();
    DestroyFramebuffers();
    if (m_meshBlitVao != 0U) {
        glDeleteVertexArrays(1, &m_meshBlitVao);
        m_meshBlitVao = 0U;
    }
}

ViewportSurface::QualityConfig ViewportSurface::ResolveQualityConfig(const Platform::RendererProfile effective) {
    switch (effective) {
        case Platform::RendererProfile::Compatibility:
            // Zero MSAA, zero post-AA resolve pass, 512px shadows, 4 lights, RGBA8 color target.
            return QualityConfig{0, 0, 0.0F, false, 0U, 512U, 2.0F, 0, true, false};
        case Platform::RendererProfile::Mobile:
            // Balanced mobile PBR: 0x MSAA, lightweight FXAA + subtle CAS, 1024px shadows, 8 lights.
            return QualityConfig{0, 1, 0.22F, false, 0U, 1024U, 4.0F, 1, true, false};
        case Platform::RendererProfile::ForwardPlus:
        default:
            // Full desktop PBR: native 1.0x, 2x MSAA, FXAA high + CAS, SSAO + Bloom, 2048px shadows.
            return QualityConfig{2, 2, 0.20F, true, 1U, 2048U, 8.0F, 2, true, true};
    }
}

void ViewportSurface::ApplyQualityPreset() {
    Render::IRenderer3D& renderer = m_services.GetRenderer3D();
    const Platform::RendererProfile effective = renderer.GetRendererProfileResolution().effective;
    const int effectiveIndex = static_cast<int>(effective);
    if (m_appliedEffectiveProfile == effectiveIndex) {
        return;
    }
    const QualityConfig cfg = ResolveQualityConfig(effective);
    m_appliedEffectiveProfile = effectiveIndex;
    m_desiredMsaaSamples = cfg.msaaSamples;
    m_fxaaQuality = cfg.fxaaQuality;
    m_casSharpen = cfg.casSharpen;
    m_gpuOutlineOnly = cfg.gpuOutlineOnly;

    Render::PostProcessSettings post = renderer.GetPostProcessSettings();
    post.bloomEnabled = cfg.bloomEnabled;
    post.ssaoEnabled = cfg.ssaoEnabled;
    post.ssaoQuality = cfg.ssaoQuality;
    post.ssaoBlurEnabled = cfg.ssaoEnabled;
    post.clusteredLightingEnabled =
        effective == Platform::RendererProfile::ForwardPlus &&
        m_services.GetRenderDevice().GetCapabilities().storageBuffers != Render::RenderFeatureSupport::Unsupported;
    // Post-composite FXAA + CAS runs once in EndPassAndResolve (or is skipped in Compatibility).
    post.fastApproximateAAEnabled = false;
    post.sharpeningAmount = 0.0F;
    // Keep the project tone mapper when changing viewport quality or renderer profile.
    post.ditheringEnabled = effective != Platform::RendererProfile::Compatibility;
    renderer.SetPostProcessSettings(post);
    renderer.SetShadowAtlasTileResolution(cfg.shadowAtlasResolution);
    renderer.SetMaterialSamplerSettings(true, cfg.maxAnisotropy);
}

bool ViewportSurface::PrepareFrame(const int width, const int height) {
    return EnsureGlewInitialized() && EnsureRenderPass() && EnsureFramebuffers(width, height);
}

const ae::render::StudioBackdropRenderer* ViewportSurface::StudioBackdrop() {
    if (!m_studioTried) {
        m_studioTried = true;
        std::string error;
        m_studio = ae::render::StudioBackdropRenderer::Create(error);
        if (!m_studio.has_value()) {
            AE_ERROR("ae_editor_app: studio backdrop unavailable: {}", error);
        }
    }
    return m_studio.has_value() ? &*m_studio : nullptr;
}

GLuint ViewportSurface::FullscreenVao() {
    if (!EnsureMeshBlitResources()) {
        return 0U;
    }
    return m_meshBlitVao;
}

bool ViewportSurface::HasActiveWorldEnvironment() const {
    bool hasEnvironment = false;
    m_entityManager.ForEach<Scene::WorldEnvironment3DComponent>(
        [&hasEnvironment](Scene::Entity, const Scene::WorldEnvironment3DComponent& value) {
            hasEnvironment |= Scene::IsWorldEnvironment3DObjectComponentValid(value);
        });
    m_entityManager.ForEach<Scene::Sky3DComponent>(
        [&hasEnvironment](Scene::Entity, const Scene::Sky3DComponent& sky) {
            if (!sky.enabled || !Scene::IsSky3DObjectComponentValid(sky)) {
                return;
            }
            if (sky.source == Scene::SkySource::Panorama && sky.panoramaPath.empty()) {
                return;
            }
            hasEnvironment = true;
        });
    return hasEnvironment;
}

bool ViewportSurface::HasAuthoredDirectionalLight() const {
    return ae::integration::HasAuthoredDirectionalLightNode(m_entityManager);
}

void ViewportSurface::SetShadingMode(const std::int32_t mode) {
    m_services.GetRenderer3D().SetShadingMode(mode);
}

void ViewportSurface::ApplyPreviewLighting(const Editor::Editor::ViewportOverlayState& overlayState,
                                                 const bool previewAllowed, const bool preferSceneSun) {
    // Basic3D stores its Sun as a generic LightComponent. Let that light own
    // the preview too, without changing the authored asset or its shadow flag.
    const bool hasAuthoredSun = HasAuthoredDirectionalLight() ||
        (preferSceneSun && previewAllowed && overlayState.previewSun &&
         ae::integration::HasContributingSceneLight(m_entityManager, true));
    const bool hasAuthoredEnv = HasActiveWorldEnvironment();

    Scene::PreviewLightingSettings previewSettings{};
    previewSettings.sunEnabled = overlayState.previewSun && previewAllowed;
    previewSettings.environmentEnabled = overlayState.previewEnvironment && previewAllowed;
    previewSettings.sunAzimuthDegrees = overlayState.previewSunAzimuth;
    previewSettings.sunAltitudeDegrees = overlayState.previewSunAltitude;
    previewSettings.sunEnergy = overlayState.previewSunEnergy;
    previewSettings.sunColor = Math::Vector3{overlayState.previewSunColor[0],
                                                overlayState.previewSunColor[1],
                                                overlayState.previewSunColor[2]};
    previewSettings.skyColor = Math::Vector3{overlayState.previewSkyColor[0],
                                                overlayState.previewSkyColor[1],
                                                overlayState.previewSkyColor[2]};
    previewSettings.horizonColor = Math::Vector3{overlayState.previewHorizonColor[0],
                                                    overlayState.previewHorizonColor[1],
                                                    overlayState.previewHorizonColor[2]};
    previewSettings.groundColor = Math::Vector3{overlayState.previewGroundColor[0],
                                                   overlayState.previewGroundColor[1],
                                                   overlayState.previewGroundColor[2]};
    previewSettings.ambientEnergy = overlayState.previewAmbientEnergy;

    const Scene::PreviewLightingFrame previewFrame =
        Scene::ResolvePreviewLighting(hasAuthoredSun, hasAuthoredEnv, previewSettings);
    m_meshLayer.SetPreviewLighting(previewFrame);
    m_services.GetRenderer3D().SetPreviewEnvironment(
        previewFrame.environmentActive
            ? std::optional<Scene::WorldEnvironmentFrame>(previewFrame.environment)
            : std::nullopt);
}

void ViewportSurface::ApplyAxisPalette(Editor::Editor& editor,
                                             const Editor::Editor::ViewportOverlayState& overlayState) {
    if (!m_renderPass.has_value()) {
        return;
    }
    if (overlayState.axisColorsValid) {
        static_cast<void>(m_renderPass->SetAxisPalette(ae::viewport::AxisPalette{
            ae::viewport::AxisRgb{overlayState.axisColorX.r, overlayState.axisColorX.g,
                                         overlayState.axisColorX.b},
            ae::viewport::AxisRgb{overlayState.axisColorY.r, overlayState.axisColorY.g,
                                         overlayState.axisColorY.b},
            ae::viewport::AxisRgb{overlayState.axisColorZ.r, overlayState.axisColorZ.g,
                                         overlayState.axisColorZ.b}}));
    } else {
        SeedEditorAxisColorsFromDefaults(editor);
    }
}

bool ViewportSurface::UseMobilePreviewPath() const {
#if defined(__ANDROID__)
    return m_appliedEffectiveProfile == static_cast<int>(Platform::RendererProfile::Compatibility) ||
           m_appliedEffectiveProfile == static_cast<int>(Platform::RendererProfile::Mobile);
#else
    return false;
#endif
}

void ViewportSurface::ApplyGridAppearance(const Editor::Editor& editor,
                                                const Editor::Editor::ViewportOverlayState& overlayState,
                                                const bool visible,
                                                const ae::render::GridPlane plane) {
    if (!m_renderPass.has_value()) {
        return;
    }
    m_renderPass->Settings().viewGrid = visible;
    m_renderPass->Grid().Settings().mobileLines = overlayState.mobileLineGrid && UseMobilePreviewPath();
    m_renderPass->SetGridOpacity(overlayState.gridOpacity);
    m_renderPass->SetGridCellSize(overlayState.gridCellSize);
    const auto& prefs = editor.GetExtendedPreferences();
    if (prefs.gridFadeDistance > 0.0) {
        auto& gridSettings = m_renderPass->Grid().Settings();
        const float minEnd = gridSettings.fadeStartDistanceScale + 1.0F;
        gridSettings.fadeEndDistanceScale =
            std::max(minEnd, static_cast<float>(std::clamp(prefs.gridFadeDistance * 0.25, 10.0, 500.0)));
    }
    m_renderPass->SetGridPlane(plane);
}

ae::integration::EditorMeshLayerResult ViewportSurface::RenderSceneMeshLayer(
    const ae::camera::OrbitCamera& camera,
    const int width,
    const int height,
    const std::optional<Scene::Entity> lookThroughCamera,
    const std::optional<Math::Vector2> screenUiExtent,
    const Render::MaterialColorPreview* materialColorPreview,
    const bool authoringVfx,
    const VFX::VfxWorld* runtimeVfx) {
    struct PreviewScope final {
        Render::IRenderer3D& renderer;
        bool active;
        ~PreviewScope() { if (active) renderer.SetMaterialColorPreview(nullptr); }
    };
    Render::IRenderer3D& renderer = m_services.GetRenderer3D();
    const PreviewScope previewScope{renderer, materialColorPreview != nullptr};
    struct VfxScope final {
        Render::IRenderer3D& renderer;
        bool active;
        ~VfxScope() { if (active) renderer.SetVfxDrawList(nullptr); }
    } vfxScope{renderer, authoringVfx || runtimeVfx != nullptr};
    if (authoringVfx) {
        const auto now = std::chrono::steady_clock::now();
        const float dt = m_previousVfxPreviewTick
            ? std::chrono::duration<float>(now - *m_previousVfxPreviewTick).count()
            : 1.0F / 60.0F;
        m_previousVfxPreviewTick = now;
        m_services.GetSceneGraph().Update(m_entityManager);
        m_vfxScenePreview.Update(m_entityManager,
            m_services.GetProjectFileIndex().GetContentRoot(), dt,
            static_cast<std::uint8_t>(renderer.GetRendererProfileResolution().effective),&m_services.GetRenderDevice());
        const auto eye = ae::integration::ToAeVector3(camera.Eye());
        const auto forward = ae::integration::ToAeVector3(ae::math::Normalize(camera.Target() - camera.Eye()));
        Render::ParticleRenderBridge::ExtractVfx(m_vfxScenePreview.World(), m_authoringVfxDrawList, eye, forward);
        m_vfxScenePreview.AppendGpuDrawBatches(m_authoringVfxDrawList);
        renderer.SetVfxDrawList(&m_authoringVfxDrawList);
    } else if (m_previousVfxPreviewTick) {
        m_previousVfxPreviewTick.reset();
        m_vfxScenePreview.Reset();
        m_authoringVfxDrawList.Clear();
    }
    if (runtimeVfx != nullptr) {
        auto eye = ae::integration::ToAeVector3(camera.Eye());
        auto forward = ae::integration::ToAeVector3(ae::math::Normalize(camera.Target() - camera.Eye()));
        if (lookThroughCamera && m_entityManager.IsAlive(*lookThroughCamera) &&
            m_entityManager.HasComponent<Scene::WorldTransformComponent>(*lookThroughCamera)) {
            const auto& pose = m_entityManager.GetComponent<Scene::WorldTransformComponent>(*lookThroughCamera);
            if (!pose.dirty && Math::IsFinite(pose.worldPosition)) {
                eye = pose.worldPosition;
                Math::Quaternion rotation{};
                if (Math::TryNormalize(pose.worldRotation, rotation)) {
                    forward = Math::RotateVector(rotation, {0.0F,0.0F,-1.0F});
                }
            }
        }
        Render::ParticleRenderBridge::ExtractVfx(*runtimeVfx, m_authoringVfxDrawList, eye, forward);
        if (runtimeVfx==m_services.TryGetVfxWorld()) {
            if (auto* store=m_services.TryGetVfxGpuResources()) store->AppendWorldDrawBatches(*runtimeVfx,m_authoringVfxDrawList);
        }
        renderer.SetVfxDrawList(&m_authoringVfxDrawList);
    }
    if (previewScope.active) renderer.SetMaterialColorPreview(materialColorPreview);
    m_lastRenderUsedLookThroughCamera =
        lookThroughCamera.has_value() && *lookThroughCamera != Scene::kInvalidEntity;
    return m_meshLayer.Render(camera, static_cast<std::uint32_t>(width),
                                 static_cast<std::uint32_t>(height), lookThroughCamera, screenUiExtent);
}

ViewportSurface::FramebufferBindings ViewportSurface::BeginPass(const int width, const int height) {
    FramebufferBindings previousFbos;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousFbos.draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousFbos.read);
    glBindFramebuffer(GL_FRAMEBUFFER, ActiveDrawFbo());
    // Renderer3D may leave GL_SCISSOR_TEST or GL_CULL_FACE enabled at pass end; clear them so
    // the full viewport clears and fullscreen backdrop/mesh-blit/grid triangles are never clipped.
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
#if !defined(AE_GL_ES)
    // OpenGL ES always rasterises multisampled targets with all their samples; desktop GL asks.
    if (m_msaaFbo != 0U) {
        glEnable(GL_MULTISAMPLE);
    } else {
        glDisable(GL_MULTISAMPLE);
    }
#endif
    m_renderPass->Clear(width, height);
    return previousFbos;
}

bool ViewportSurface::BlitMeshLayer(const ae::integration::EditorMeshLayerResult& meshResult,
                                          const ae::camera::OrbitCamera& camera,
                                          const int width,
                                          const int height,
                                          const bool mobileLevel,
                                          const bool emptyScene) {
    if (meshResult.colorTextureId == 0U || !EnsureMeshBlitResources()) {
        return false;
    }
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    // BeginPass already cleared depth to the far plane. A verified empty
    // preview needs only its colour, including when the camera is moving.
    if (emptyScene) {
        glDisable(GL_DEPTH_TEST);
    } else {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_ALWAYS);
    }
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    m_meshBlitProgram->Use();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, meshResult.colorTextureId);
    if (m_meshBlitUniforms.meshColor >= 0) {
        glUniform1i(m_meshBlitUniforms.meshColor, 0);
    }

    const auto depth = emptyScene ? Render::SceneDepthExport{} : m_services.GetRenderer3D().GetLastSceneDepth();
    auto* const glDevice = dynamic_cast<Render::GlRenderDevice*>(&m_services.GetRenderDevice());
    const GLuint depthTexture =
        depth.valid && glDevice != nullptr ? static_cast<GLuint>(glDevice->GetNativeTextureId(depth.depthTexture))
                                           : 0U;
    if (m_meshBlitUniforms.hasDepth >= 0) {
        glUniform1i(m_meshBlitUniforms.hasDepth, emptyScene ? -1 : (depthTexture != 0U ? 1 : 0));
    }
    if (m_meshBlitUniforms.sceneDepth >= 0) {
        glUniform1i(m_meshBlitUniforms.sceneDepth, depthTexture != 0U ? 1 : 0);
    }
    if (m_meshBlitUniforms.directSceneDepth >= 0) {
        glUniform1i(m_meshBlitUniforms.directSceneDepth, m_lastRenderUsedLookThroughCamera ? 1 : 0);
    }
    // SyncCameraFromOrbit shares the perspective eye and near/far planes.
    // Orthographic views use a pulled-back proxy and need full reprojection.
    const bool perspectiveOrbit = mobileLevel && !m_lastRenderUsedLookThroughCamera && !camera.IsOrthographic() &&
                                  depthTexture != 0U && !glDevice->UsesZeroToOneDepthBuffer() &&
                                  depth.width == static_cast<std::uint32_t>(width) &&
                                  depth.height == static_cast<std::uint32_t>(height);
    if (m_meshBlitUniforms.perspectiveOrbitDepth >= 0) {
        glUniform1i(m_meshBlitUniforms.perspectiveOrbitDepth, perspectiveOrbit ? 1 : 0);
    }
    if (depthTexture != 0U) {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, depthTexture);
        if (!perspectiveOrbit && m_meshBlitUniforms.sceneInvViewProj >= 0) {
            std::array<float, 16> invColMajor{};
            for (std::size_t r = 0U; r < 4U; ++r) {
                for (std::size_t c = 0U; c < 4U; ++c) {
                    invColMajor[c * 4U + r] = depth.inverseViewProjection.m[r][c];
                }
            }
            glUniformMatrix4fv(m_meshBlitUniforms.sceneInvViewProj, 1, GL_FALSE, invColMajor.data());
        }
        const float aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1));
        if (!perspectiveOrbit && m_meshBlitUniforms.viewProj >= 0) {
            glUniformMatrix4fv(m_meshBlitUniforms.viewProj, 1, GL_FALSE, camera.ViewProjection(aspect).Data());
        }
        if (!perspectiveOrbit && m_meshBlitUniforms.outSize >= 0) {
            glUniform2f(m_meshBlitUniforms.outSize, static_cast<float>(width), static_cast<float>(height));
        }
        glActiveTexture(GL_TEXTURE0);
    }

    glBindVertexArray(m_meshBlitVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_BLEND);
    if (emptyScene) glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    return depthTexture != 0U;
}

std::uint64_t ViewportSurface::EndPassAndResolve(const int width, const int height,
                                                const FramebufferBindings previousFbos, const bool skipPostAa, const bool authoringPreview) {
    const bool postAa = !skipPostAa && WantsPostAa();
    const auto restoreFramebuffers = [&] {
        if (previousFbos.draw == previousFbos.read) {
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbos.draw));
        } else {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousFbos.draw));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousFbos.read));
        }
    };
#if defined(AE_GL_ES)
    // Only colour leaves this pass. The next pass clears the private depth
    // renderbuffer, so mobile GPUs can discard these tiles without storing them.
    constexpr GLenum transientAttachments[] = {GL_DEPTH_ATTACHMENT, GL_STENCIL_ATTACHMENT};
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ActiveDrawFbo());
    glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 2, transientAttachments);
#endif
    if (m_msaaFbo != 0U) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, m_msaaFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_sceneFbo);
        glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
#if defined(AE_GL_ES)
        // Only the single-sample texture is used after resolve. The read
        // framebuffer still names the private multisample renderbuffer.
        constexpr GLenum color = GL_COLOR_ATTACHMENT0;
        glInvalidateFramebuffer(GL_READ_FRAMEBUFFER, 1, &color);
#endif
    }

    if (!postAa) {
        // MSAA has already resolved into the scene texture. Do not copy it to
        // another texture when no filter will consume it.
        restoreFramebuffers();
        return static_cast<std::uint64_t>(m_sceneColorTexture);
    }

    if (EnsurePostAaResources()) {
        std::array<GLint, 4> previousViewport{};
        glGetIntegerv(GL_VIEWPORT, previousViewport.data());
        const GLboolean depthTest = glIsEnabled(GL_DEPTH_TEST);
        const GLboolean blend = glIsEnabled(GL_BLEND);
        const GLboolean cullFace = glIsEnabled(GL_CULL_FACE);
        const GLboolean scissorTest = glIsEnabled(GL_SCISSOR_TEST);

        glBindFramebuffer(GL_FRAMEBUFFER, m_resolveFbo);
        glViewport(0, 0, width, height);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDisable(GL_SCISSOR_TEST);

        m_postAaProgram->Use();
        // Keep the original path on small targets where extra branching costs more.
        const bool largePreview = static_cast<std::int64_t>(width) * height > 640 * 360;
        glUniform1i(m_postAaUniforms.mobileLevel, authoringPreview && largePreview && UseMobilePreviewPath() ? 1 : 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_sceneColorTexture);
        if (m_postAaUniforms.sceneColor >= 0) {
            glUniform1i(m_postAaUniforms.sceneColor, 0);
        }
        if (m_postAaUniforms.invSize >= 0) {
            glUniform2f(m_postAaUniforms.invSize,
                        1.0F / static_cast<float>(std::max(width, 1)),
                        1.0F / static_cast<float>(std::max(height, 1)));
        }
        if (m_postAaUniforms.fxaaQuality >= 0) {
            glUniform1i(m_postAaUniforms.fxaaQuality, m_fxaaQuality);
        }
        if (m_postAaUniforms.casSharpen >= 0) {
            glUniform1f(m_postAaUniforms.casSharpen, m_casSharpen);
        }

        glBindVertexArray(m_meshBlitVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D, 0);

        glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
        if (depthTest == GL_TRUE) {
            glEnable(GL_DEPTH_TEST);
        }
        if (blend == GL_TRUE) {
            glEnable(GL_BLEND);
        }
        if (cullFace == GL_TRUE) {
            glEnable(GL_CULL_FACE);
        }
        if (scissorTest == GL_TRUE) {
            glEnable(GL_SCISSOR_TEST);
        }
        restoreFramebuffers();
        return static_cast<std::uint64_t>(m_resolveColorTexture);
    }

    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_sceneFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_resolveFbo);
    glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    restoreFramebuffers();
    return static_cast<std::uint64_t>(m_resolveColorTexture);
}

bool ViewportSurface::EnsureGlewInitialized() {
    if (m_glewInitialized) {
        return true;
    }
#if defined(AE_GL_ES)
    // OpenGL ES functions come straight from the platform library: there is nothing to load.
    m_glewInitialized = true;
#else
    glewExperimental = GL_TRUE;
    if (const GLenum status = glewInit(); status != GLEW_OK) {
        AE_ERROR("ae_editor_app: glewInit failed for editor viewport: {}",
                  reinterpret_cast<const char*>(glewGetErrorString(status)));
        return false;
    }
    glGetError(); // discard GLEW's benign core-profile extension-probe error
    m_glewInitialized = true;
#endif
    return true;
}

bool ViewportSurface::EnsureRenderPass() {
    if (m_renderPass.has_value()) {
        return true;
    }
    std::string error;
    m_renderPass = ae::app::ViewportRenderPass::Create(error);
    if (!m_renderPass.has_value()) {
        AE_ERROR("ae_editor_app: viewport render pass init failed: {}", error);
        return false;
    }
    return true;
}

bool ViewportSurface::EnsureFramebuffers(const int width, const int height) {
    if (width <= 0 || height <= 0) {
        return false;
    }
    if (m_maxSamplesCache < 0) {
        GLint maxSamples = 0;
        glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
        m_maxSamplesCache = static_cast<int>(maxSamples);
        GLint maxTexture = 0;
        GLint maxRenderbuffer = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTexture);
        glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &maxRenderbuffer);
        m_maxFramebufferDimension = std::min(maxTexture, maxRenderbuffer);
    }
    // A failed storage call can leave the old attachment complete at its old size.
    // Reject unsupported sizes before modifying either the live attachments or cached dimensions.
    if (width > m_maxFramebufferDimension || height > m_maxFramebufferDimension) {
        return false;
    }
    const int targetSamples =
        m_desiredMsaaSamples > 1 ? std::min(m_maxSamplesCache, m_desiredMsaaSamples) : 0;

    // The unfiltered viewport and its HUD use the scene texture directly. There is no consumer
    // for a second RGBA8 texture unless the profile enables post-AA or sharpening.
    const bool wantResolve = WantsPostAa();
    const bool haveResolve = m_resolveFbo != 0U && m_resolveColorTexture != 0U;
    const bool sameResolveLayout = wantResolve == haveResolve;
    if (width == m_framebufferWidth && height == m_framebufferHeight && m_sceneFbo != 0U &&
        sameResolveLayout && targetSamples == m_allocatedMsaaSamples) {
        return true;
    }

    // Check errors only on the allocation path, never in the steady viewport loop. GLES
    // can leave an FBO complete with its previous image after a storage call fails.
    const auto storageSucceeded = [](const char* const label) {
        bool ok = true;
        for (int index = 0; index < 8; ++index) {
            const GLenum error = glGetError();
            if (error == GL_NO_ERROR) {
                break;
            }
            ok = false;
            AE_ERROR("ae_editor_app: {} (GL error 0x{:04X})", label, static_cast<unsigned>(error));
        }
        return ok;
    };
    static_cast<void>(storageSucceeded("pending GL error before viewport allocation"));

    // A splitter drag can change the viewport dimensions every frame. Keep the framebuffer,
    // texture and renderbuffer objects alive when the attachment layout is unchanged; resize
    // their storage in place instead of deleting and recreating every GL object on each pixel
    // change. This avoids repeated driver object allocation/destruction on tile-based mobile GPUs.
    const bool reusableSingleSample =
        targetSamples <= 1 && m_sceneFbo != 0U && sameResolveLayout &&
        m_sceneColorTexture != 0U && m_sceneDepthRb != 0U && m_msaaFbo == 0U;
    const bool reusableMsaa =
        targetSamples > 1 && m_sceneFbo != 0U && sameResolveLayout &&
        m_sceneColorTexture != 0U && m_msaaFbo != 0U &&
        m_msaaColorRb != 0U && m_msaaDepthRb != 0U && m_sceneDepthRb == 0U;
    const bool reuse = targetSamples == m_allocatedMsaaSamples && (reusableSingleSample || reusableMsaa);
    if (!reuse) {
        // Release the old layout before snapshotting bindings, so a removed attachment is
        // never inadvertently rebound by name.
        DestroyFramebuffers();
    }
    GLint previousDrawFramebuffer = 0;
    GLint previousReadFramebuffer = 0;
    GLint previousTexture2D = 0;
    GLint previousRenderbuffer = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDrawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture2D);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &previousRenderbuffer);
    const auto restoreBindings = [&] {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousDrawFramebuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture2D));
        glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(previousRenderbuffer));
    };

    if (reuse) {
        glBindFramebuffer(GL_FRAMEBUFFER, m_sceneFbo);
        glBindTexture(GL_TEXTURE_2D, m_sceneColorTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        if (reusableSingleSample) {
            glBindRenderbuffer(GL_RENDERBUFFER, m_sceneDepthRb);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_sceneDepthRb);
        }
        const bool sceneComplete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

        bool resolveComplete = true;
        if (wantResolve) {
            glBindFramebuffer(GL_FRAMEBUFFER, m_resolveFbo);
            glBindTexture(GL_TEXTURE_2D, m_resolveColorTexture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            resolveComplete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        }

        bool msaaComplete = true;
        if (reusableMsaa) {
            glBindFramebuffer(GL_FRAMEBUFFER, m_msaaFbo);
            glBindRenderbuffer(GL_RENDERBUFFER, m_msaaColorRb);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, static_cast<GLsizei>(targetSamples),
                                             GL_RGBA8, width, height);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_msaaColorRb);
            glBindRenderbuffer(GL_RENDERBUFFER, m_msaaDepthRb);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, static_cast<GLsizei>(targetSamples),
                                             GL_DEPTH24_STENCIL8, width, height);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_msaaDepthRb);
            msaaComplete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        }

        const bool storageOk = storageSucceeded("viewport storage reallocation failed");
        restoreBindings();
        if (!storageOk || !sceneComplete || !resolveComplete || !msaaComplete) {
            AE_ERROR("ae_editor_app: viewport resize rejected (storage={}, scene={}, resolve={}, msaa={})",
                     storageOk, sceneComplete, resolveComplete, msaaComplete);
            DestroyFramebuffers();
            return false;
        }
        m_framebufferWidth = width;
        m_framebufferHeight = height;
        return true;
    }

    const auto publishDimensions = [&] {
        m_framebufferWidth = width;
        m_framebufferHeight = height;
        m_allocatedMsaaSamples = targetSamples;
    };

    if (targetSamples > 1) {
        glGenFramebuffers(1, &m_msaaFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, m_msaaFbo);
        glGenRenderbuffers(1, &m_msaaColorRb);
        glBindRenderbuffer(GL_RENDERBUFFER, m_msaaColorRb);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, static_cast<GLsizei>(targetSamples), GL_RGBA8, width, height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_msaaColorRb);
        glGenRenderbuffers(1, &m_msaaDepthRb);
        glBindRenderbuffer(GL_RENDERBUFFER, m_msaaDepthRb);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, static_cast<GLsizei>(targetSamples), GL_DEPTH24_STENCIL8,
                                         width, height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_msaaDepthRb);
        const bool msaaComplete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        if (!storageSucceeded("viewport MSAA storage allocation failed") || !msaaComplete) {
            AE_ERROR("ae_editor_app: viewport MSAA allocation rejected");
            restoreBindings();
            DestroyFramebuffers();
            return false;
        }
    }

    glGenFramebuffers(1, &m_sceneFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_sceneFbo);
    glGenTextures(1, &m_sceneColorTexture);
    glBindTexture(GL_TEXTURE_2D, m_sceneColorTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_sceneColorTexture, 0);
    if (targetSamples <= 1) {
        glGenRenderbuffers(1, &m_sceneDepthRb);
        glBindRenderbuffer(GL_RENDERBUFFER, m_sceneDepthRb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_sceneDepthRb);
    }
    const bool sceneComplete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!storageSucceeded("viewport scene storage allocation failed") || !sceneComplete) {
        AE_ERROR("ae_editor_app: viewport scene target allocation rejected");
        restoreBindings();
        DestroyFramebuffers();
        return false;
    }

    if (!wantResolve) {
        restoreBindings();
        publishDimensions();
        return true;
    }

    glGenFramebuffers(1, &m_resolveFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_resolveFbo);
    glGenTextures(1, &m_resolveColorTexture);
    glBindTexture(GL_TEXTURE_2D, m_resolveColorTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_resolveColorTexture, 0);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    const bool resolveStorageOk = storageSucceeded("viewport post-AA storage allocation failed");
    restoreBindings();
    if (!resolveStorageOk || !complete) {
        AE_ERROR("ae_editor_app: viewport resolve allocation rejected");
        DestroyFramebuffers();
        return false;
    }
    publishDimensions();
    return true;
}

void ViewportSurface::DestroyFramebuffers() {
    if (m_resolveColorTexture != 0U) {
        glDeleteTextures(1, &m_resolveColorTexture);
    }
    if (m_resolveFbo != 0U) {
        glDeleteFramebuffers(1, &m_resolveFbo);
    }
    if (m_sceneColorTexture != 0U) {
        glDeleteTextures(1, &m_sceneColorTexture);
    }
    if (m_sceneDepthRb != 0U) {
        glDeleteRenderbuffers(1, &m_sceneDepthRb);
    }
    if (m_sceneFbo != 0U) {
        glDeleteFramebuffers(1, &m_sceneFbo);
    }
    if (m_msaaColorRb != 0U) {
        glDeleteRenderbuffers(1, &m_msaaColorRb);
    }
    if (m_msaaDepthRb != 0U) {
        glDeleteRenderbuffers(1, &m_msaaDepthRb);
    }
    if (m_msaaFbo != 0U) {
        glDeleteFramebuffers(1, &m_msaaFbo);
    }
    m_resolveColorTexture = m_resolveFbo = m_sceneColorTexture = m_sceneDepthRb = m_sceneFbo = 0U;
    m_msaaColorRb = m_msaaDepthRb = m_msaaFbo = 0U;
    m_framebufferWidth = m_framebufferHeight = 0;
    m_allocatedMsaaSamples = -1;
}

bool ViewportSurface::EnsureMeshBlitResources() {
    if (m_meshBlitFailed) {
        return false;
    }
    if (m_meshBlitProgram.has_value()) {
        return true;
    }
    std::string error;
    m_meshBlitProgram = ae::render::ShaderProgram::Build(kFullscreenTriangleVertexShader,
                                                             kMeshBlitFragmentShader, error);
    if (!m_meshBlitProgram.has_value()) {
        m_meshBlitFailed = true;
        AE_ERROR("ae_editor_app: viewport mesh blit shader build failed: {}", error);
        return false;
    }
    m_meshBlitUniforms.meshColor = m_meshBlitProgram->UniformLocation("uMeshColor");
    m_meshBlitUniforms.hasDepth = m_meshBlitProgram->UniformLocation("uHasDepth");
    m_meshBlitUniforms.directSceneDepth = m_meshBlitProgram->UniformLocation("uDirectSceneDepth");
    m_meshBlitUniforms.perspectiveOrbitDepth = m_meshBlitProgram->UniformLocation("uPerspectiveOrbitDepth");
    m_meshBlitUniforms.sceneDepth = m_meshBlitProgram->UniformLocation("uSceneDepth");
    m_meshBlitUniforms.sceneInvViewProj = m_meshBlitProgram->UniformLocation("uSceneInvViewProj");
    m_meshBlitUniforms.viewProj = m_meshBlitProgram->UniformLocation("uViewProj");
    m_meshBlitUniforms.outSize = m_meshBlitProgram->UniformLocation("uOutSize");
    if (m_meshBlitVao == 0U) {
        glGenVertexArrays(1, &m_meshBlitVao);
    }
    return true;
}

bool ViewportSurface::EnsurePostAaResources() {
    if (m_postAaFailed) {
        return false;
    }
    if (!m_postAaProgram.has_value()) {
        std::string error;
        m_postAaProgram = ae::render::ShaderProgram::Build(kFullscreenTriangleVertexShader,
                                                               kPostAaCasFragmentShader, error);
        if (!m_postAaProgram.has_value()) {
            AE_ERROR("ae_editor_app: viewport FXAA+CAS shader build failed: {}", error);
            m_postAaFailed = true;
            return false;
        }
        m_postAaUniforms.mobileLevel = m_postAaProgram->UniformLocation("uMobileLevel");
        m_postAaUniforms.sceneColor = m_postAaProgram->UniformLocation("uSceneColor");
        m_postAaUniforms.invSize = m_postAaProgram->UniformLocation("uInvSize");
        m_postAaUniforms.fxaaQuality = m_postAaProgram->UniformLocation("uFxaaQuality");
        m_postAaUniforms.casSharpen = m_postAaProgram->UniformLocation("uCasSharpen");
    }
    if (m_meshBlitVao == 0U) {
        glGenVertexArrays(1, &m_meshBlitVao);
    }
    return true;
}

void ViewportSurface::SeedEditorAxisColorsFromDefaults(Editor::Editor& editor) {
    const ae::viewport::AxisPalette defaults;
    using EditorAxisColor = Editor::Editor::ViewportAxisColor;
    const auto toEditor = [](const ae::viewport::AxisRgb& color) {
        return EditorAxisColor{color.r, color.g, color.b};
    };
    static_cast<void>(
        editor.SetViewportAxisColors(toEditor(defaults.x), toEditor(defaults.y), toEditor(defaults.z)));
}

} // namespace AE::App::Viewports
