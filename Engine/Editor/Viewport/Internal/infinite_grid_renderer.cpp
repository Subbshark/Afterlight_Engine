#include "ae/render/infinite_grid_renderer.h"
#include "ae/render/overlay_raster_state_gl.h"

#include "ae/camera/viewport_metrics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "ae/render/grid_shader_sources.h"
#include "mobile_grid_shaders.h"

namespace ae::render {

namespace {

// A single triangle that covers the whole clip-space square. Bigger than
// the viewport on purpose: one triangle rasterises with no diagonal seam
// and no redundant fragments along a quad's shared edge.
constexpr std::array<float, 6> kFullscreenTriangle = {
    -1.f, -1.f,
     3.f, -1.f,
    -1.f,  3.f,
};

} // namespace

InfiniteGridRenderer::~InfiniteGridRenderer() { Destroy(); }

InfiniteGridRenderer::InfiniteGridRenderer(InfiniteGridRenderer&& other) noexcept
    : program_(std::move(other.program_)),
      uniforms_(other.uniforms_),
      lineProgram_(std::move(other.lineProgram_)),
      lineUniforms_(other.lineUniforms_),
      vao_(std::exchange(other.vao_, 0)),
      vbo_(std::exchange(other.vbo_, 0)),
      settings_(other.settings_) {}

InfiniteGridRenderer& InfiniteGridRenderer::operator=(InfiniteGridRenderer&& other) noexcept {
    if (this != &other) {
        Destroy();
        program_ = std::move(other.program_);
        uniforms_ = other.uniforms_;
        lineProgram_ = std::move(other.lineProgram_);
        lineUniforms_ = other.lineUniforms_;
        vao_ = std::exchange(other.vao_, 0);
        vbo_ = std::exchange(other.vbo_, 0);
        settings_ = other.settings_;
    }
    return *this;
}

void InfiniteGridRenderer::Destroy() noexcept {
    if (vbo_ != 0) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
    if (vao_ != 0) { glDeleteVertexArrays(1, &vao_); vao_ = 0; }
}

InfiniteGridRenderer::CachedUniforms InfiniteGridRenderer::FindUniforms(const ShaderProgram& program) {
    CachedUniforms locations;
    locations.viewProj = program.UniformLocation("uViewProj");
    locations.invViewProj = program.UniformLocation("uInvViewProj");
    locations.cameraPos = program.UniformLocation("uCameraPos");
    locations.baseSpacing = program.UniformLocation("uBaseSpacing");
    locations.targetCellPixels = program.UniformLocation("uTargetCellPixels");
    locations.lineWidthPixels = program.UniformLocation("uLineWidthPixels");
    locations.axisWidthPixels = program.UniformLocation("uAxisWidthPixels");
    locations.thinColor = program.UniformLocation("uThinColor");
    locations.midColor = program.UniformLocation("uMidColor");
    locations.thickColor = program.UniformLocation("uThickColor");
    locations.thinIntensity = program.UniformLocation("uThinIntensity");
    locations.midIntensity = program.UniformLocation("uMidIntensity");
    locations.thickIntensity = program.UniformLocation("uThickIntensity");
    locations.axisColorX = program.UniformLocation("uAxisColorX");
    locations.axisColorY = program.UniformLocation("uAxisColorY");
    locations.axisColorZ = program.UniformLocation("uAxisColorZ");
    locations.fadeStart = program.UniformLocation("uFadeStart");
    locations.fadeEnd = program.UniformLocation("uFadeEnd");
    locations.opacity = program.UniformLocation("uOpacity");
    locations.gridPlane = program.UniformLocation("uGridPlane");
    locations.gridLod = program.UniformLocation("uGridLod");
    return locations;
}

std::optional<InfiniteGridRenderer> InfiniteGridRenderer::Create(std::string_view vertexSource,
                                                                 std::string_view fragmentSource,
                                                                 std::string& outError) {
    auto program = ShaderProgram::Build(vertexSource, fragmentSource, outError);
    if (!program.has_value()) return std::nullopt;

    InfiniteGridRenderer renderer;
    renderer.program_ = std::move(*program);
    renderer.uniforms_ = FindUniforms(renderer.program_);

    glGenVertexArrays(1, &renderer.vao_);
    glBindVertexArray(renderer.vao_);

    glGenBuffers(1, &renderer.vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, renderer.vbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(kFullscreenTriangle.size() * sizeof(float)),
                 kFullscreenTriangle.data(),
                 GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    return renderer;
}

std::optional<InfiniteGridRenderer> InfiniteGridRenderer::CreateWithBuiltinShaders(std::string& outError) {
    auto grid = Create(shaders::kInfiniteGridVertexSource, shaders::kInfiniteGridFragmentSource, outError);
#if defined(__ANDROID__)
    if (grid) {
        std::string diagnostic;
        if (auto lines = ShaderProgram::Build(shaders::kMobileGridVertex, shaders::kMobileGridFragment, diagnostic)) {
            grid->lineUniforms_ = FindUniforms(*lines);
            grid->lineProgram_ = std::move(*lines);
        }
    }
#endif
    return grid;
}

void InfiniteGridRenderer::Draw(const GridFrameParams& frame) const {
    if (!Valid()) return;

    // ---- remember the state we are about to change ------------------------
    const SavedOverlayRasterState savedState = SaveOverlayRasterState();
    const GLboolean scissorWasEnabled = glIsEnabled(GL_SCISSOR_TEST);
    if (scissorWasEnabled == GL_TRUE) {
        glDisable(GL_SCISSOR_TEST);
    }
    // Foundation WP6: test against the scene, never occlude it - as data, applied table-driven.
    ApplyOverlayRasterState(kInfiniteGridState);

    const bool lines = settings_.mobileLines && lineProgram_.Valid() && frame.worldPerPixel > 0.f;
    const auto& loc = lines ? lineUniforms_ : uniforms_;
    (lines ? lineProgram_ : program_).Use();
    if (loc.viewProj >= 0) glUniformMatrix4fv(loc.viewProj, 1, GL_FALSE, frame.viewProjection.Data());
    if (loc.invViewProj >= 0) glUniformMatrix4fv(loc.invViewProj, 1, GL_FALSE, frame.inverseViewProjection.Data());
    if (loc.cameraPos >= 0) glUniform3f(loc.cameraPos, frame.cameraPosition.x, frame.cameraPosition.y, frame.cameraPosition.z);

    if (loc.baseSpacing >= 0) glUniform1f(loc.baseSpacing, settings_.baseSpacing);
    if (loc.targetCellPixels >= 0) glUniform1f(loc.targetCellPixels, settings_.targetCellPixels);
    if (loc.lineWidthPixels >= 0) glUniform1f(loc.lineWidthPixels, settings_.lineWidthPixels);
    if (loc.axisWidthPixels >= 0) glUniform1f(loc.axisWidthPixels, settings_.axisWidthPixels);

    if (loc.thinColor >= 0) glUniform3f(loc.thinColor, settings_.thinColor.r, settings_.thinColor.g, settings_.thinColor.b);
    if (loc.midColor >= 0) glUniform3f(loc.midColor, settings_.midColor.r, settings_.midColor.g, settings_.midColor.b);
    if (loc.thickColor >= 0) glUniform3f(loc.thickColor, settings_.thickColor.r, settings_.thickColor.g, settings_.thickColor.b);
    if (loc.thinIntensity >= 0) glUniform1f(loc.thinIntensity, settings_.thinIntensity);
    if (loc.midIntensity >= 0) glUniform1f(loc.midIntensity, settings_.midIntensity);
    if (loc.thickIntensity >= 0) glUniform1f(loc.thickIntensity, settings_.thickIntensity);

    if (loc.axisColorX >= 0) glUniform3f(loc.axisColorX, settings_.axisColorX.r, settings_.axisColorX.g, settings_.axisColorX.b);
    if (loc.axisColorY >= 0) glUniform3f(loc.axisColorY, settings_.axisColorY.r, settings_.axisColorY.g, settings_.axisColorY.b);
    if (loc.axisColorZ >= 0) glUniform3f(loc.axisColorZ, settings_.axisColorZ.r, settings_.axisColorZ.g, settings_.axisColorZ.b);

    const float reference = frame.referenceDistance > 1e-4f ? frame.referenceDistance : 1e-4f;
    const float fadeStart = reference * settings_.fadeStartDistanceScale;
    const float fadeEnd = std::max(fadeStart + 0.5f, reference * settings_.fadeEndDistanceScale);
    if (loc.fadeStart >= 0) glUniform1f(loc.fadeStart, fadeStart);
    if (loc.fadeEnd >= 0) glUniform1f(loc.fadeEnd, fadeEnd);
    if (loc.opacity >= 0) glUniform1f(loc.opacity, settings_.opacity);
    if (loc.gridPlane >= 0) glUniform1f(loc.gridPlane, static_cast<float>(settings_.plane));

    glBindVertexArray(vao_);
    if (lines) {
        const auto lod = ComputeGridLod(frame.worldPerPixel, settings_);
        glUniform2f(loc.gridLod, lod.finestSpacing, lod.fade);
        glDrawArraysInstanced(GL_LINES, 0, 2, shaders::kMobileGridInstances);
    } else {
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glBindVertexArray(0);

    // ---- put it back ------------------------------------------------------
    if (scissorWasEnabled == GL_TRUE) {
        glEnable(GL_SCISSOR_TEST);
    }
    RestoreOverlayRasterState(savedState);
}

void InfiniteGridRenderer::Draw(const ae::camera::OrbitCamera& camera,
                                int framebufferWidth,
                                int framebufferHeight) const {
    if (framebufferWidth <= 0 || framebufferHeight <= 0) return;
    const float aspect = static_cast<float>(framebufferWidth) / static_cast<float>(framebufferHeight);

    GridFrameParams frame;
    frame.viewProjection = camera.ViewProjection(aspect);
    if (settings_.mobileLines && lineProgram_.Valid()) {
        frame.worldPerPixel = WorldPerPixelAtPivot(camera, framebufferHeight);
    }
    if (!(frame.worldPerPixel > 0.f)) frame.inverseViewProjection = camera.InverseViewProjection(aspect);
    frame.cameraPosition = camera.Eye();
    frame.referenceDistance = camera.Distance();
    Draw(frame);
}

float WorldPerPixelAtPivot(const ae::camera::OrbitCamera& camera, int framebufferHeight) {
    return ae::camera::WorldPerPixelAtOrbitTarget(camera, framebufferHeight);
}

} // namespace ae::render
