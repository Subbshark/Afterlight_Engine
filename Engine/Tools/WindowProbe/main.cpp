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
#include <string>
#include <string_view>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <GL/glcorearb.h>

#include "event_system.h"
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

[[nodiscard]] bool CheckAuthoredBaseline(const std::filesystem::path& path, const int maximumGlsl) {
    std::ifstream file(path, std::ios::binary);
    std::string source{std::istreambuf_iterator<char>(file), {}};
    if (source.empty() || !source.starts_with("#version ") || source.find('\n') == std::string::npos) {
        std::cerr << "Could not read the original built-in shader: " << path.filename() << "\n";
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
    const auto compileStage = [&](const GLenum stage, const char* stageName, const char* define) {
        // Match the runtime's combined source convention without rewriting the declared version.
        const auto staged = source.substr(0, versionEnd) + define + source.substr(versionEnd);
        GLuint shader = create(stage);
        if (shader == 0U) {
            std::cerr << path.filename() << " (" << stageName << "): no shader object.\n";
            return false;
        }
        const char* text = staged.c_str();
        shaderSource(shader, 1, &text, nullptr);
        compile(shader);
        GLint accepted = GL_FALSE;
        get(shader, GL_COMPILE_STATUS, &accepted);
        if (accepted != GL_TRUE) {
            std::array<char, 4096> log{};
            info(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
            std::cerr << path.filename() << " (" << stageName << "): " << log.data() << "\n";
        }
        dispose(shader);
        return accepted == GL_TRUE;
    };
    const auto vertex = compileStage(GL_VERTEX_SHADER, "vertex", "#define VERTEX_SHADER 1\n");
    const auto fragment = compileStage(GL_FRAGMENT_SHADER, "fragment", "#define FRAGMENT_SHADER 1\n");
    return vertex && fragment;
}

} // namespace

int main(const int argc, char** argv) {
    std::filesystem::path shaderDirectory;
    if (argc == 3 && std::string_view(argv[1]) == "--check-original-shaders") {
        shaderDirectory = argv[2];
    } else if (argc != 1) {
        std::cerr << "Usage: ae_window_probe [--check-original-shaders <built-in shader directory>]\n";
        return kInvalidArguments;
    }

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
        std::cerr << "Afterlight failed to create its GLFW window. Run in a graphical session.\n";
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
    if (!shaderDirectory.empty()) {
        // Some drivers accept out-of-profile syntax despite their reported GLSL version, so a
        // successful compile alone must not qualify an authored shader for this context.
        const auto maximumGlsl = ReportedGlslVersion(glsl);
        const auto basic = CheckAuthoredBaseline(shaderDirectory / "basic_3d.glsl", maximumGlsl);
        const auto ui = CheckAuthoredBaseline(shaderDirectory / "ui_overlay.glsl", maximumGlsl);
        if (!basic || !ui) return kShaderIncompatible;
        std::cout << "AE_ORIGINAL_GAME_SHADER_STAGES_COMPILE\n";
    }
    return 0;
}
