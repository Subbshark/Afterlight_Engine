// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "material_asset.h"

#include "ae_file_envelope.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "Support/test_scratch.h"

namespace AE::Asset::Tests {
namespace {

TEST(ShaderMaterialBindingTest, NewMaterialsCompileOnlyShaderKindAndPreserveDormantData) {
    const auto scratch = ::AE::Tests::MakeTestCaseDirectory("new_shader_material_binding");
    const auto path = scratch / "Surface.astd";
    for (const auto kind : {MaterialKind::Standard, MaterialKind::Orm, MaterialKind::Shader}) {
        SCOPED_TRACE(static_cast<int>(kind));
        MaterialAsset written{};
        written.kind = kind;
        written.shaderGraph = AssetGuid{41};
        written.graphParameters["tint"] = {0.125F, 0.25F, 0.5F, 1.0F};
        written.graphTextures["Detail"] = AssetGuid{42};
        ASSERT_TRUE(SaveMaterialAsset(written, path));
        MaterialAsset loaded{};
        ASSERT_TRUE(LoadMaterialAsset(path, loaded));
        EXPECT_EQ(loaded.kind, kind);
        EXPECT_EQ(loaded.shaderGraph, written.shaderGraph);
        EXPECT_EQ(loaded.graphParameters, written.graphParameters);
        EXPECT_EQ(loaded.graphTextures, written.graphTextures);
        EXPECT_FALSE(loaded.legacyShaderGraphBinding);
        EXPECT_EQ(MaterialCanAuthorShaderGraph(loaded), kind == MaterialKind::Shader);
        EXPECT_EQ(MaterialUsesShaderGraph(loaded), kind == MaterialKind::Shader);

        loaded.vertexShader = AssetGuid{51};
        EXPECT_EQ(MaterialUsesShaderGraph(loaded), kind == MaterialKind::Shader);
        loaded.fragmentShader = AssetGuid{52};
        EXPECT_TRUE(MaterialHasRawShaderPair(loaded));
        EXPECT_FALSE(MaterialCanAuthorShaderGraph(loaded));
        EXPECT_FALSE(MaterialUsesShaderGraph(loaded));
    }
    std::filesystem::remove_all(scratch);
}

TEST(ShaderMaterialBindingTest, LegacyGraphStaysLiveUntilExplicitConversionWithoutRewritingOnLoad) {
    const auto scratch = ::AE::Tests::MakeTestCaseDirectory("legacy_shader_material_binding");
    const auto path = scratch / "Surface.astd";
    for (const auto kind : {MaterialKind::Standard, MaterialKind::Orm}) {
        SCOPED_TRACE(static_cast<int>(kind));
        MaterialAsset authored{};
        authored.kind = kind;
        authored.shaderGraph = AssetGuid{61};
        authored.albedoTexture = AssetGuid{64};
        authored.graphParameters["tint"] = {0.2F, 0.8F, 0.5F, 1.0F};
        authored.graphTextures["Detail"] = AssetGuid{62};

        // Reconstruct the old unmarked payload, without hard-coding unrelated required fields.
        const auto newBytes = EncodeMaterialAssetPayload(authored);
        auto old = nlohmann::json::parse(reinterpret_cast<const char*>(newBytes.data()),
                                         reinterpret_cast<const char*>(newBytes.data()) + newBytes.size());
        ASSERT_EQ(old.erase("legacyShaderGraphBinding"), 1U);
        const auto serialized = old.dump();
        const auto* first = reinterpret_cast<const std::byte*>(serialized.data());
        const std::vector<std::byte> legacy(first, first + serialized.size());
        ASSERT_TRUE(WriteAeFile(path, AssetKind::Material, legacy));

        MaterialAsset loaded{};
        ASSERT_TRUE(LoadMaterialAsset(path, loaded));
        EXPECT_EQ(loaded.kind, kind);
        EXPECT_TRUE(loaded.legacyShaderGraphBinding);
        EXPECT_TRUE(MaterialUsesShaderGraph(loaded));
        EXPECT_FALSE(MaterialCanAuthorShaderGraph(loaded));
        const auto afterRead = ReadAeFile(path);
        ASSERT_TRUE(afterRead.has_value());
        EXPECT_EQ(afterRead->second, legacy);

        // An ordinary material edit must not remove previously visible graph output.
        loaded.roughness = 0.25F;
        ASSERT_TRUE(SaveMaterialAsset(loaded, path));
        ASSERT_TRUE(LoadMaterialAsset(path, loaded));
        EXPECT_TRUE(loaded.legacyShaderGraphBinding);
        EXPECT_TRUE(MaterialUsesShaderGraph(loaded));

        loaded.kind = MaterialKind::Shader;
        loaded.legacyShaderGraphBinding = false;
        ASSERT_TRUE(SaveMaterialAsset(loaded, path));
        ASSERT_TRUE(LoadMaterialAsset(path, loaded));
        EXPECT_TRUE(MaterialCanAuthorShaderGraph(loaded));
        EXPECT_TRUE(MaterialUsesShaderGraph(loaded));
        EXPECT_FALSE(loaded.legacyShaderGraphBinding);
        EXPECT_EQ(loaded.shaderGraph, authored.shaderGraph);
        EXPECT_EQ(loaded.albedoTexture, authored.albedoTexture);
        EXPECT_EQ(loaded.graphParameters, authored.graphParameters);
        EXPECT_EQ(loaded.graphTextures, authored.graphTextures);
    }
    std::filesystem::remove_all(scratch);
}

} // namespace
} // namespace AE::Asset::Tests
