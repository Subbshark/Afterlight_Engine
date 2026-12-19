// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "render_resource_descs.h"

namespace AE::Render::Shader {

enum class ShaderTargetDialect : std::uint8_t {
    OpenGL430 = 0,
    OpenGLES300 = 1,
    VulkanGlsl450 = 2,
    OpenGL410 = 3,
};

struct ShaderCrossCompileResult final {
    bool ok = false;
    std::string source;
    std::string errorMessage;
};

/// Storage-buffer paths explicitly implemented by an authored vertex shader.
enum class VertexInstancing : std::uint8_t { None, Direct, DirectAndIndirect };

[[nodiscard]] VertexInstancing DetectVertexInstancing(std::string_view source, ShaderTargetDialect dialect);

/// Translates a single-source AfterlightEngine GLSL shader (supporting `#ifdef VERTEX_SHADER` /
/// `#ifdef FRAGMENT_SHADER` / compute kernels) into a concrete backend dialect header,
/// precision qualifiers, and stage macro preamble ready for the selected backend. OpenGL 4.1
/// requires a compatible graphics variant; translating the header cannot emulate newer features.
[[nodiscard]] ShaderCrossCompileResult TranspileShaderSourceForDialect(
    std::string_view singleSource, ShaderStage stage, ShaderTargetDialect dialect);

} // namespace AE::Render::Shader
