// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "shader_cross_compiler.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "built_in_shaders.h"

namespace AE::Render::Shader::Tests {
namespace {

TEST(ShaderGL410Test, SelectsCompatibilityGraphicsSourceWithoutChangingModernGL) {
    constexpr std::string_view source = R"GLSL(#version 450 core
#ifdef FRAGMENT_SHADER
#ifdef AE_GL_410
float profile410() { return 0.4; }
#else
float modern() { return 0.6; }
#endif
#endif
)GLSL";
    const auto compat = TranspileShaderSourceForDialect(source, ShaderStage::Fragment, ShaderTargetDialect::OpenGL410);
    ASSERT_TRUE(compat.ok) << compat.errorMessage;
    EXPECT_TRUE(compat.source.starts_with("#version 410 core\n"));
    EXPECT_NE(compat.source.find("profile410()"), std::string::npos);
    EXPECT_EQ(compat.source.find("modern()"), std::string::npos);

    const auto modern = TranspileShaderSourceForDialect(source, ShaderStage::Fragment, ShaderTargetDialect::OpenGL430);
    ASSERT_TRUE(modern.ok) << modern.errorMessage;
    EXPECT_TRUE(modern.source.starts_with("#version 430 core\n"));
    EXPECT_NE(modern.source.find("modern()"), std::string::npos);
    EXPECT_EQ(modern.source.find("profile410()"), std::string::npos);
}

TEST(ShaderGL410Test, EarlyOpaqueVariantDoesNotRequireEarlyFragmentExtension) {
    const std::string source = "#define AE_COMPATIBILITY 1\n#define AE_EARLY_Z 1\n" +
                               std::string(BuiltIn::kLitShadowed3DSource);
    const auto compat = TranspileShaderSourceForDialect(source, ShaderStage::Fragment, ShaderTargetDialect::OpenGL410);
    ASSERT_TRUE(compat.ok) << compat.errorMessage;
    EXPECT_EQ(compat.source.find("layout(early_fragment_tests)"), std::string::npos);
    EXPECT_EQ(compat.source.find("layout(std430"), std::string::npos);
    EXPECT_NE(compat.source.find("void main()"), std::string::npos);
    const auto modern = TranspileShaderSourceForDialect(source, ShaderStage::Fragment, ShaderTargetDialect::OpenGL430);
    ASSERT_TRUE(modern.ok) << modern.errorMessage;
    EXPECT_NE(modern.source.find("layout(early_fragment_tests)"), std::string::npos);
}

TEST(ShaderGL410Test, RejectsComputeInsteadOfEmittingAnUnsupportedStage) {
    constexpr std::string_view source = "#version 430 core\nlayout(local_size_x=1) in;\nvoid main() {}";
    const auto result = TranspileShaderSourceForDialect(source, ShaderStage::Compute, ShaderTargetDialect::OpenGL410);
    EXPECT_FALSE(result.ok);
    EXPECT_TRUE(result.source.empty());
    EXPECT_NE(result.errorMessage.find("OpenGL 4.3"), std::string::npos);
}

} // namespace
} // namespace AE::Render::Shader::Tests
