// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <filesystem>
#include <string>

#include "asset_manager.h"
#include "shader_asset.h"

namespace AE::Render::Tests {

inline constexpr const char* kInstanceTestVertexHeader = R"GLSL(#version 430 core
layout(location = 0) in vec3 aPosition;
uniform mat4 uViewProjection;
#if defined(AE_INSTANCED) || defined(AE_INDIRECT_INSTANCED)
layout(std430, binding = 0) readonly buffer InstanceTransformBlock { mat4 instanceModels[]; };
layout(std430, binding = 2) readonly buffer InstanceBaseBlock { int uInstanceBaseIndex; };
#else
uniform mat4 uModel;
#endif
)GLSL";

inline constexpr const char* kInstanceTestVertexIndirect = R"GLSL(
#if defined(AE_INDIRECT_INSTANCED)
layout(std430, binding = 3) readonly buffer VisibleIndexBlock { uint visibleIndices[]; };
mat4 SelectIndirectModel() {
    return instanceModels[uInstanceBaseIndex + int(visibleIndices[gl_InstanceID])];
}
#endif
)GLSL";

inline constexpr const char* kInstanceTestVertexFooter = R"GLSL(
void main() {
#if defined(AE_INDIRECT_INSTANCED)
    mat4 model = SelectIndirectModel();
#elif defined(AE_INSTANCED)
    mat4 model = instanceModels[uInstanceBaseIndex + gl_InstanceID];
#else
    mat4 model = uModel;
#endif
    gl_Position = uViewProjection * model * vec4(aPosition, 1.0);
}
)GLSL";

inline constexpr const char* kInstanceTestFragment = R"GLSL(#version 430 core
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(0.9, 0.2, 0.1, 1.0); }
)GLSL";

inline void UseInstancingTestShaders(Asset::AssetManager& assetManager, const bool indirect) {
    assetManager.RegisterLoader<Asset::ShaderAsset>(
        [indirect](const std::filesystem::path& path, Asset::ShaderAsset& shader) {
            if (path.stem().string().ends_with("_vertex")) {
                shader.sourceCode = kInstanceTestVertexHeader;
                if (indirect) {
                    shader.sourceCode += kInstanceTestVertexIndirect;
                } else {
                    shader.sourceCode += "// AE_INDIRECT_INSTANCED uses visibleIndices in a different shader.\n";
                }
                shader.sourceCode += kInstanceTestVertexFooter;
            } else {
                shader.sourceCode = kInstanceTestFragment;
            }
            return true;
        });
}

} // namespace AE::Render::Tests
