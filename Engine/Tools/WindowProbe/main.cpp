// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <GL/glcorearb.h>

#include "event_system.h"
#include "log_level.h"
#include "log_sink.h"
#include "logger.h"
#include "shader_cross_compiler.h"
#include "window_desc.h"
#include "window_manager.h"

namespace {

constexpr int kInvalidArguments = 2;
constexpr int kWindowOrFramebufferUnavailable = 3;
constexpr int kShaderIncompatible = 4;

template <typename T>
[[nodiscard]] T Proc(const char* name) {
    return reinterpret_cast<T>(glfwGetProcAddress(name));
}

[[nodiscard]] int ReportedGlslVersion(const std::string_view version) {
    int major = 0;
    int minor = 0;
    const auto end = version.data() + version.size();
    const auto prefix = std::from_chars(version.data(), end, major);
    if (prefix.ec != std::errc{} || prefix.ptr == end || *prefix.ptr != '.' || major < 1 || major > 9) {
        return 0;
    }
    const auto minorStart = prefix.ptr + 1;
    const auto suffix = std::from_chars(minorStart, end, minor);
    const auto digits = suffix.ptr - minorStart;
    if (suffix.ec != std::errc{} || digits < 1 || digits > 2 || minor < 0) {
        return 0;
    }
    return major * 100 + (digits == 1 ? minor * 10 : minor);
}

[[nodiscard]] std::string ReadProbeShader(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::string source{std::istreambuf_iterator<char>(file), {}};
    if (source.empty()) {
        std::cerr << "Could not read the built-in shader: " << path.filename() << "\n";
    }
    return source;
}

[[nodiscard]] bool CheckStages(const std::string_view label, const std::string& vertexSource,
                               const std::string& fragmentSource, const bool requireLink) {
    const auto create = Proc<PFNGLCREATESHADERPROC>("glCreateShader");
    const auto shaderSource = Proc<PFNGLSHADERSOURCEPROC>("glShaderSource");
    const auto compile = Proc<PFNGLCOMPILESHADERPROC>("glCompileShader");
    const auto get = Proc<PFNGLGETSHADERIVPROC>("glGetShaderiv");
    const auto info = Proc<PFNGLGETSHADERINFOLOGPROC>("glGetShaderInfoLog");
    const auto dispose = Proc<PFNGLDELETESHADERPROC>("glDeleteShader");
    if (!(create && shaderSource && compile && get && info && dispose)) {
        std::cerr << "Required OpenGL shader entry points are missing.\n";
        return false;
    }
    const auto compileStage = [&](const GLenum stage, const char* stageName, const std::string& source) -> GLuint {
        const GLuint shader = create(stage);
        if (shader == 0U) {
            std::cerr << label << " (" << stageName << "): no shader object.\n";
            return 0U;
        }
        const char* text = source.c_str();
        shaderSource(shader, 1, &text, nullptr);
        compile(shader);
        GLint accepted = GL_FALSE;
        get(shader, GL_COMPILE_STATUS, &accepted);
        if (accepted == GL_TRUE) return shader;
        std::array<char, 4096> log{};
        info(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
        std::cerr << label << " (" << stageName << "): " << log.data() << "\n";
        dispose(shader);
        return 0U;
    };
    const auto vertex = compileStage(GL_VERTEX_SHADER, "vertex", vertexSource);
    const auto fragment = compileStage(GL_FRAGMENT_SHADER, "fragment", fragmentSource);
    bool ok = vertex != 0U && fragment != 0U;
    if (ok && requireLink) {
        const auto createProgram = Proc<PFNGLCREATEPROGRAMPROC>("glCreateProgram");
        const auto attach = Proc<PFNGLATTACHSHADERPROC>("glAttachShader");
        const auto link = Proc<PFNGLLINKPROGRAMPROC>("glLinkProgram");
        const auto getProgram = Proc<PFNGLGETPROGRAMIVPROC>("glGetProgramiv");
        const auto programInfo = Proc<PFNGLGETPROGRAMINFOLOGPROC>("glGetProgramInfoLog");
        const auto disposeProgram = Proc<PFNGLDELETEPROGRAMPROC>("glDeleteProgram");
        ok = false;
        if (createProgram && attach && link && getProgram && programInfo && disposeProgram) {
            const GLuint program = createProgram();
            if (program != 0U) {
                attach(program, vertex);
                attach(program, fragment);
                link(program);
                GLint linked = GL_FALSE;
                getProgram(program, GL_LINK_STATUS, &linked);
                ok = linked == GL_TRUE;
                if (!ok) {
                    std::array<char, 4096> log{};
                    programInfo(program, static_cast<GLsizei>(log.size()), nullptr, log.data());
                    std::cerr << label << " (link): " << log.data() << "\n";
                }
                disposeProgram(program);
            } else {
                std::cerr << label << " (link): no program object.\n";
            }
        } else {
            std::cerr << "Required OpenGL program entry points are missing.\n";
        }
    }
    if (vertex != 0U) dispose(vertex);
    if (fragment != 0U) dispose(fragment);
    return ok;
}

[[nodiscard]] bool CheckAuthoredBaseline(const std::filesystem::path& path, const int maximumGlsl) {
    const std::string source = ReadProbeShader(path);
    if (!source.starts_with("#version ") || source.find('\n') == std::string::npos) {
        return false;
    }
    const auto versionEnd = source.find('\n') + 1U;
    const auto versionBegin = source.data() + std::string_view("#version ").size();
    const auto directiveEnd = source.data() + versionEnd - 1U;
    int declaredGlsl = 0;
    const auto declared = std::from_chars(versionBegin, directiveEnd, declaredGlsl);
    if (declared.ec != std::errc{} || declaredGlsl > maximumGlsl || declaredGlsl <= 0) {
        std::cerr << path.filename() << " declares GLSL " << declaredGlsl
                  << " but this context only reports GLSL " << maximumGlsl << ".\n";
        return false;
    }
    const auto prefix = source.substr(0, versionEnd);
    const auto body = source.substr(versionEnd);
    return CheckStages(path.filename().string(), prefix + "#define VERTEX_SHADER 1\n" + body,
                       prefix + "#define FRAGMENT_SHADER 1\n" + body, false);
}

[[nodiscard]] bool CheckCompatibilityShaders(const std::filesystem::path& directory) {
    using AE::Render::ShaderStage;
    using AE::Render::Shader::ShaderTargetDialect;
    using AE::Render::Shader::TranspileShaderSourceForDialect;
    struct Variant { const char* file; const char* name; const char* defines; };
    constexpr std::array variants{
        Variant{"basic_3d.glsl", "basic mesh", ""},
        Variant{"basic_3d_textured.glsl", "textured mesh", ""},
        Variant{"ui_overlay.glsl", "game UI", ""},
        Variant{"prism_ui.glsl", "PRISM UI", ""},
        Variant{"lit_shadowed_3d.glsl", "Compatibility lighting", "#define AE_COMPATIBILITY 1\n"},
        Variant{"lit_shadowed_3d.glsl", "Compatibility opaque lighting",
                "#define AE_COMPATIBILITY 1\n#define AE_EARLY_Z 1\n"},
        Variant{"lit_shadowed_3d.glsl", "Compatibility UBO instancing",
                "#define AE_COMPATIBILITY 1\n#define AE_INSTANCED 1\n#define AE_INSTANCED_UBO 1\n"},
        Variant{"shadow_depth.glsl", "shadow depth", ""},
        Variant{"fullscreen_quad.glsl", "fullscreen quad", ""},
        Variant{"procedural_sky.glsl", "procedural sky", ""},
        Variant{"vfx_sprite.glsl", "CPU sprite fallback", "#define AE_VFX_VERTEX_FALLBACK 1\n"},
    };
    for (const auto& variant : variants) {
        const std::string authored = ReadProbeShader(directory / variant.file);
        if (authored.empty()) return false;
        const auto input = std::string(variant.defines) + authored;
        const auto vertex = TranspileShaderSourceForDialect(input, ShaderStage::Vertex, ShaderTargetDialect::OpenGL410);
        const auto fragment = TranspileShaderSourceForDialect(input, ShaderStage::Fragment, ShaderTargetDialect::OpenGL410);
        if (!vertex.ok || !fragment.ok || !CheckStages(variant.name, vertex.source, fragment.source, true)) {
            std::cerr << "GLSL 4.10 Compatibility program failed: " << variant.name << "\n";
            return false;
        }
        std::cout << "AE_GL410_PROGRAM_LINKED " << variant.name << "\n";
    }
    return true;
}

} // namespace

int main(const int argc, char** argv) {
    std::string_view shaderCheck;
    std::filesystem::path shaderDirectory;
    if (argc == 3 && (std::string_view(argv[1]) == "--check-original-shaders" ||
                      std::string_view(argv[1]) == "--check-runtime-shaders")) {
        shaderCheck = argv[1];
        shaderDirectory = argv[2];
    } else if (argc != 1) {
        std::cerr << "Usage: ae_window_probe [--check-original-shaders|--check-runtime-shaders "
                     "<built-in shader directory>]\n";
        return kInvalidArguments;
    }

    // No EngineCore owns a logger in this standalone probe. Keep the underlying
    // GLFW/WindowManager errors visible instead of assuming every failure is headless.
    AE::Debug::Logger logger;
    logger.Init(AE::Debug::LogLevel::Info);
    logger.AddSink(std::make_unique<AE::Debug::ConsoleSink>());
    AE::Events::EventSystem events;
    AE::Window::WindowDesc desc;
    desc.title = "Afterlight native window prerequisite";
    desc.width = 320;
    desc.height = 180;
    // Run the existing production negotiation, including Core/forward-compat hints on a Mac.
    desc.glVersionMajor = 4;
    desc.glVersionMinor = 6;
    desc.vsyncEnabled = false;
    AE::Window::WindowManager window(events, desc);
    if (!window.IsValid()) {
        const char* description = nullptr;
        const int error = glfwGetError(&description);
        std::cerr << "Afterlight failed to create its GLFW window";
        if (error != GLFW_NO_ERROR) {
            std::cerr << " (" << error << "): " << (description == nullptr ? "unknown error" : description);
        }
        std::cerr << "\n";
        return kWindowOrFramebufferUnavailable;
    }

    const auto getString = Proc<PFNGLGETSTRINGPROC>("glGetString");
    const auto getInteger = Proc<PFNGLGETINTEGERVPROC>("glGetIntegerv");
    const auto getError = Proc<PFNGLGETERRORPROC>("glGetError");
    const auto clearColor = Proc<PFNGLCLEARCOLORPROC>("glClearColor");
    const auto clear = Proc<PFNGLCLEARPROC>("glClear");
    const auto read = Proc<PFNGLREADPIXELSPROC>("glReadPixels");
    if (!(getString && getInteger && getError && clearColor && clear && read)) {
        std::cerr << "The native context is missing core OpenGL entry points.\n";
        return kWindowOrFramebufferUnavailable;
    }
    GLint major = 0;
    GLint minor = 0;
    getInteger(GL_MAJOR_VERSION, &major);
    getInteger(GL_MINOR_VERSION, &minor);
    const auto* glsl = reinterpret_cast<const char*>(getString(GL_SHADING_LANGUAGE_VERSION));
    if (glsl == nullptr || major < 4 || (major == 4 && minor < 1)) {
        std::cerr << "The native context is below the OpenGL 4.1 prerequisite.\n";
        return kWindowOrFramebufferUnavailable;
    }
    std::cout << "AE_WINDOW_CONTEXT_VERSION=" << major << "." << minor << "\n"
              << "AE_WINDOW_GLSL_VERSION=" << glsl << "\n";

    window.PollEvents();
    clearColor(0.25F, 0.50F, 0.75F, 1.0F);
    clear(GL_COLOR_BUFFER_BIT);
    std::array<std::uint8_t, 4> pixel{};
    read(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
    const std::array<int, 4> expected{64, 128, 191, 255};
    const auto closeChannels = std::equal(pixel.begin(), pixel.end(), expected.begin(),
        [](const std::uint8_t value, const int target) { return std::abs(static_cast<int>(value) - target) <= 2; });
    if (getError() != GL_NO_ERROR || !closeChannels) {
        std::cerr << "The OpenGL window did not render the expected framebuffer pixel.\n";
        return kWindowOrFramebufferUnavailable;
    }
    window.SwapBuffers();
    std::cout << "AE_WINDOW_FRAMEBUFFER_OK\n";
    if (shaderCheck == "--check-original-shaders") {
        // Some drivers accept out-of-profile syntax despite their reported GLSL version, so a
        // successful compile alone must not qualify an authored shader for this context.
        const auto maximumGlsl = ReportedGlslVersion(glsl);
        const auto basic = CheckAuthoredBaseline(shaderDirectory / "basic_3d.glsl", maximumGlsl);
        const auto ui = CheckAuthoredBaseline(shaderDirectory / "ui_overlay.glsl", maximumGlsl);
        if (!basic || !ui) return kShaderIncompatible;
        std::cout << "AE_ORIGINAL_GAME_SHADER_STAGES_COMPILE\n";
    } else if (shaderCheck == "--check-runtime-shaders") {
        if (ReportedGlslVersion(glsl) < 410 || !CheckCompatibilityShaders(shaderDirectory)) {
            return kShaderIncompatible;
        }
        std::cout << "AE_GL410_COMPATIBILITY_SHADER_PROGRAMS_OK\n";
    }
    return 0;
}
