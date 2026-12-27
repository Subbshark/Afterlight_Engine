// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "asset_cooker.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include "Support/test_scratch.h"
#include "asset_database.h"
#include "mesh_asset.h"
#include "model_animations.h"
#include "animation_clip_asset.h"
#include "texture_asset.h"
#include "texture_compression.h"
#include "ae_file_envelope.h"
#include "editor_project_package.h"
#include "particle_system_asset.h"
#include "pose_database_asset.h"
namespace AE::Pack::Tests {
namespace {
class AssetCookerTest : public ::testing::Test {
protected:
    std::filesystem::path root, output;
    Platform::EditorProjectPackage package;
    Asset::AssetGuid guid;
    void SetUp() override {
        root=::AE::Tests::MakeTestCaseDirectory("cook-source");
        output=::AE::Tests::ScratchPath("cooked-output");
        std::filesystem::create_directories(root/"content");
        package.revision=1; package.projectId="cook-test"; package.displayName="Cook Test";
        package.productMetadata.name="Cook Test"; package.productMetadata.shortName="cook-test";
        package.contentRoot="content"; package.startupScenePath="main.asset";
        package.settingsPath="project.aesettings";package.assetDatabasePath=".aeassetdb";
        ASSERT_TRUE(Platform::EditorProjectPackageCodec::Save(root/"game.aeproject",package).IsAccepted());
        const std::string scene="{\"entities\":[]}";
        const auto* bytes=reinterpret_cast<const std::byte*>(scene.data());
        ASSERT_TRUE(Asset::WriteAeFile(root/"content/main.asset",Asset::AssetKind::Scene,{bytes,bytes+scene.size()}));
        Asset::TextureAsset texture; texture.width=2048;texture.height=4;
        texture.pixels.resize(2048*4*4,std::byte{255});
        ASSERT_TRUE(Asset::SaveTextureAsset(texture,root/"content/hero.asset"));
        Asset::AssetDatabase db;guid=db.Register("content/hero.asset"); ASSERT_TRUE(db.Save(root/".aeassetdb"));
        std::ofstream(root/"content/authoring.png")<<"not runtime content";
        std::ofstream(root/"content/player.glsl")<<"void main() {}\n";
    }
    void TearDown() override {std::filesystem::remove_all(root);std::filesystem::remove_all(output);}
};
TEST_F(AssetCookerTest, CopiedAuthoringCatalogCooksWithOriginalProjectStillAvailable) {
    Asset::AssetDatabase authoring;
    ASSERT_TRUE(authoring.BindAuthoringRoot(root));
    ASSERT_TRUE(authoring.Load(root / ".aeassetdb"));
    ASSERT_EQ(authoring.Register(root / "content/hero.asset"), guid);
    ASSERT_TRUE(authoring.Save());

    const auto clone = ::AE::Tests::MakeTestCaseDirectory("copied-project");
    std::filesystem::copy(root, clone, std::filesystem::copy_options::recursive);
    Asset::AssetDatabase cloned;
    ASSERT_TRUE(cloned.BindAuthoringRoot(clone));
    ASSERT_TRUE(cloned.Load(clone / ".aeassetdb"));
    EXPECT_EQ(cloned.Resolve(guid), clone / "content/hero.asset");
    EXPECT_EQ(cloned.Register(clone / "content/hero.asset"), guid);
    ASSERT_TRUE(cloned.Save());

    const auto cooked = CookProjectAssets(clone / "game.aeproject", output, CookTarget::Windows);
    ASSERT_TRUE(cooked.success) << cooked.message;
    Asset::AssetDatabase shipped;
    ASSERT_TRUE(shipped.Load(output / ".aeassetdb"));
    ASSERT_TRUE(shipped.RootPaths(output));
    EXPECT_EQ(shipped.Resolve(guid), std::filesystem::canonical(output / "content/hero.asset"));
    EXPECT_TRUE(std::filesystem::is_regular_file(root / "content/hero.asset"));
}

TEST_F(AssetCookerTest, RegisteredDerivedModelAndNamedTakeSurviveSourceRemoval) {
    const auto model = std::filesystem::path("DerivedData/Imported/Hero.fbx.amodel");
    std::filesystem::create_directories((root / model).parent_path());
    Asset::MeshAsset mesh;
    mesh.vertices.resize(3);
    mesh.vertices[1].position.x = 1.F;
    mesh.vertices[2].position.y = 1.F;
    mesh.indices = {0U, 1U, 2U};
    mesh.localBounds.max = {1.F, 1.F, 0.F};
    ASSERT_TRUE(Asset::SaveMeshAsset(mesh, root / model));
    Asset::AnimationClipAsset clip;
    clip.clipId = "Walk";
    clip.durationSeconds = 1.0;
    clip.samples = {Asset::AnimationAssetSample{0.0, Asset::AnimationAssetPose{}}};
    ASSERT_TRUE(Asset::SaveModelAnimations(root / model, {clip}));
    Asset::AssetDatabase authoring;
    ASSERT_TRUE(authoring.Load(root / ".aeassetdb"));
    const auto modelGuid = authoring.Register(model);
    const auto takeGuid = authoring.Register(model.generic_string() + "#Walk");
    ASSERT_NE(modelGuid, Asset::kInvalidAssetGuid);
    ASSERT_NE(takeGuid, Asset::kInvalidAssetGuid);
    ASSERT_TRUE(authoring.Save(root / ".aeassetdb"));
    const auto cooked = CookProjectAssets(root / "game.aeproject", output, CookTarget::Linux);
    ASSERT_TRUE(cooked.success) << cooked.message;
    std::filesystem::remove_all(root);
    Asset::AssetDatabase shipped;
    ASSERT_TRUE(shipped.Load(output / ".aeassetdb"));
    ASSERT_TRUE(shipped.RootPaths(output));
    Asset::MeshAsset reloaded;
    ASSERT_TRUE(Asset::LoadMeshAsset(shipped.Resolve(modelGuid), reloaded));
    Asset::AnimationClipAsset reopened;
    ASSERT_TRUE(Asset::LoadAnimationClipAsset(shipped.Resolve(takeGuid), reopened));
    EXPECT_EQ(reopened.clipId, "Walk");
}
TEST_F(AssetCookerTest, RegisteredNativeFileOutsideContentAndImportedIsRejected) {
    const auto untrusted = std::filesystem::path("DerivedData/Import/not-a-runtime-cache.atext");
    std::filesystem::create_directories((root / untrusted).parent_path());
    std::filesystem::copy_file(root / "content/hero.asset", root / untrusted);
    Asset::AssetDatabase authoring;
    ASSERT_TRUE(authoring.Load(root / ".aeassetdb"));
    ASSERT_NE(authoring.Register(untrusted), Asset::kInvalidAssetGuid);
    ASSERT_TRUE(authoring.Save(root / ".aeassetdb"));
    const auto cooked = CookProjectAssets(root / "game.aeproject", output, CookTarget::Linux);
    EXPECT_FALSE(cooked.success);
    EXPECT_FALSE(std::filesystem::exists(output));
}

TEST_F(AssetCookerTest, AndroidProfileBoundsTexturesPreservesGuidAndRelocatesWithoutSources) {
    const auto cooked=CookProjectAssets(root/"game.aeproject",output,CookTarget::Android);
    ASSERT_TRUE(cooked.success)<<cooked.message;
    EXPECT_FALSE(std::filesystem::exists(output/"content/authoring.png"));
    EXPECT_TRUE(std::filesystem::exists(output/"content/player.glsl"));
    Asset::TextureAsset texture;
    ASSERT_TRUE(Asset::LoadTextureAsset(output/"content/hero.asset",texture));
    EXPECT_LE(texture.width,1024U); EXPECT_LE(texture.height,1024U);
    std::filesystem::remove_all(root);
    Asset::AssetDatabase db;ASSERT_TRUE(db.Load(output/".aeassetdb"));
    ASSERT_TRUE(db.RootPaths(output));EXPECT_TRUE(db.HasGuid(guid));
    EXPECT_EQ(db.Resolve(guid),std::filesystem::canonical(output/"content/hero.asset"));
    EXPECT_TRUE(Asset::LoadTextureAsset(db.Resolve(guid),texture));
}
TEST_F(AssetCookerTest, ApplePayloadsIdentifyPlatformWithoutIncludingRuntime) {
    const auto mac = CookProjectAssets(root / "game.aeproject", output, CookTarget::MacOS);
    ASSERT_TRUE(mac.success) << mac.message;
    nlohmann::json report;
    std::ifstream(output / "cooked.json") >> report;
    EXPECT_EQ(report.at("target"), "macos");
    EXPECT_FALSE(std::filesystem::exists(output / "ae_runtime"));
    std::filesystem::remove_all(output);

    const auto ios = CookProjectAssets(root / "game.aeproject", output, CookTarget::IOS);
    ASSERT_TRUE(ios.success) << ios.message;
    std::ifstream(output / "cooked.json") >> report;
    EXPECT_EQ(report.at("target"), "ios");
    EXPECT_EQ(report.at("assetBudgetBytes"), 134217728U);
    Asset::TextureAsset texture;
    ASSERT_TRUE(Asset::LoadTextureAsset(output / "content/hero.asset", texture));
    EXPECT_LE(texture.width, 1024U);
}

TEST_F(AssetCookerTest, ShipsOnlyPoseDatabaseSidecarsPairedWithTypedAuthoredAssets) {
    Asset::PoseDatabaseAsset authored;
    authored.databaseId = "Locomotion";
    ASSERT_TRUE(Asset::SavePoseDatabaseAsset(authored, root / "content/Locomotion.asset"));
    ASSERT_TRUE(Asset::SavePoseDatabaseAsset(authored, root / "content/Unbuilt.asset"));
    // Minimal opaque bytes to exercise pairing and package accounting, not plugin image validation.
    const std::string marker = "PDDBopaque-sidecar";
    std::ofstream(root / "content/Locomotion.pddb", std::ios::binary) << marker;
    std::ofstream(root / "content/hero.pddb", std::ios::binary) << marker; // texture, not a Pose Database
    std::ofstream(root / "content/orphan.pddb", std::ios::binary) << marker;
    std::filesystem::create_directories(root / "Plugins");
    std::ofstream(root / "Plugins/plugins.json") << R"({"enabled":["ae.posedrive"],"disabled":["ae.example"]})";
    std::ofstream(root / "Plugins/authoring-only.so") << "not part of the project's plugin selection";
    const auto cooked = CookProjectAssets(root / "game.aeproject", output, CookTarget::Android);
    ASSERT_TRUE(cooked.success) << cooked.message;
    std::ifstream image(output / "content/Locomotion.pddb", std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(image), {}), marker);
    EXPECT_FALSE(std::filesystem::exists(output / "content/hero.pddb"));
    EXPECT_FALSE(std::filesystem::exists(output / "content/orphan.pddb"));
    EXPECT_FALSE(std::filesystem::exists(output / "content/Unbuilt.pddb"));
    std::ifstream report(output / "cooked.json");
    const auto runtimeFiles = nlohmann::json::parse(report).at("runtimeFiles");
    EXPECT_NE(std::find(runtimeFiles.begin(), runtimeFiles.end(), "content/Locomotion.pddb"), runtimeFiles.end());
    EXPECT_NE(std::find(runtimeFiles.begin(), runtimeFiles.end(), "Plugins/plugins.json"), runtimeFiles.end());
    std::ifstream pluginSelection(output / "Plugins/plugins.json");
    const auto selection = nlohmann::json::parse(pluginSelection);
    EXPECT_EQ(selection.at("enabled"), nlohmann::json::array({"ae.posedrive"}));
    EXPECT_EQ(selection.at("disabled"), nlohmann::json::array({"ae.example"}));
    EXPECT_FALSE(std::filesystem::exists(output / "Plugins/authoring-only.so"));
}

TEST_F(AssetCookerTest, PoseDatabaseRequiresItsLinkedSchemaGuid) {
    Asset::PoseDatabaseAsset authored;
    authored.databaseId = "Locomotion";
    authored.schemaAsset = Asset::AssetGuid{852U};
    ASSERT_TRUE(Asset::SavePoseDatabaseAsset(authored, root / "content/Locomotion.asset"));
    const auto cooked = CookProjectAssets(root / "game.aeproject", output, CookTarget::Windows);
    EXPECT_FALSE(cooked.success);
    EXPECT_NE(cooked.message.find("Missing asset GUID dependency"), std::string::npos);
}

TEST_F(AssetCookerTest, MalformedPairedPoseDatabaseSidecarDoesNotPublish) {
    Asset::PoseDatabaseAsset authored;
    authored.databaseId = "Locomotion";
    ASSERT_TRUE(Asset::SavePoseDatabaseAsset(authored, root / "content/Locomotion.asset"));
    std::ofstream(root / "content/Locomotion.pddb", std::ios::binary) << "invalid header";
    const auto cooked = CookProjectAssets(root / "game.aeproject", output, CookTarget::Linux);
    EXPECT_FALSE(cooked.success);
    EXPECT_NE(cooked.message.find("Invalid Pose Database sidecar"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(output));
}

TEST_F(AssetCookerTest, MalformedProjectPluginSelectionDoesNotPublish) {
    std::filesystem::create_directories(root / "Plugins");
    std::ofstream(root / "Plugins/plugins.json") << R"({"enabled":"ae.posedrive"})";
    const auto cooked = CookProjectAssets(root / "game.aeproject", output, CookTarget::Android);
    EXPECT_FALSE(cooked.success);
    EXPECT_NE(cooked.message.find("Invalid project plugin selection"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(output));
}

TEST_F(AssetCookerTest, RepeatCookingProducesIdenticalCatalogAndTextureBytes) {
    const auto other=::AE::Tests::ScratchPath("cook-second");
    ASSERT_TRUE(CookProjectAssets(root/"game.aeproject",output,CookTarget::Windows).success);
    ASSERT_TRUE(CookProjectAssets(root/"game.aeproject",other,CookTarget::Windows).success);
    for(const auto& p:{".aeassetdb","content/hero.asset","cooked.json"}) {
        std::ifstream a(output/p,std::ios::binary),b(other/p,std::ios::binary);
        const std::string x{std::istreambuf_iterator<char>(a),{}},y{std::istreambuf_iterator<char>(b),{}};
        EXPECT_EQ(x,y)<<p;
    }
    std::filesystem::remove_all(other);
}
TEST_F(AssetCookerTest, CorruptRegisteredContentDoesNotPublishOrDeleteExistingStaging) {
    std::ofstream(root/"content/hero.asset",std::ios::trunc)<<"bad";
    const auto stage=std::filesystem::path(output.string()+".cooking");
    std::filesystem::create_directories(stage);std::ofstream(stage/"keep")<<"preexisting";
    auto result=CookProjectAssets(root/"game.aeproject",output,CookTarget::Android);
    EXPECT_FALSE(result.success);EXPECT_TRUE(std::filesystem::exists(stage/"keep"));
    std::filesystem::remove_all(stage);
    result=CookProjectAssets(root/"game.aeproject",output,CookTarget::Android);
    EXPECT_FALSE(result.success);EXPECT_FALSE(std::filesystem::exists(output));EXPECT_FALSE(std::filesystem::exists(stage));
}
TEST_F(AssetCookerTest, MissingRegistryEntryAndEscapingSymlinkFailClosed) {
    std::filesystem::remove(root/"content/hero.asset");
    EXPECT_FALSE(CookProjectAssets(root/"game.aeproject",output,CookTarget::Windows).success);
    Asset::TextureAsset v;v.width=1;v.height=1;v.pixels.resize(4);
    ASSERT_TRUE(Asset::SaveTextureAsset(v,root/"content/hero.asset"));
    std::error_code error;
    std::filesystem::create_symlink(root/"game.aeproject",root/"content/escape.glsl",error);
    if(error) GTEST_SKIP()<<"Symlink creation unavailable";
    EXPECT_FALSE(CookProjectAssets(root/"game.aeproject",output,CookTarget::Windows).success);
}
TEST_F(AssetCookerTest, MissingSceneGuidAndMalformedRegistryAreRejected) {
    const std::string scene="{\"entities\":[{\"components\":{\"PrimitiveMeshComponent\":{\"materialGuid\":999}}}]}";
    const auto* bytes=reinterpret_cast<const std::byte*>(scene.data());
    ASSERT_TRUE(Asset::WriteAeFile(root/"content/main.asset",Asset::AssetKind::Scene,{bytes,bytes+scene.size()}));
    auto result=CookProjectAssets(root/"game.aeproject",output,CookTarget::Windows);
    EXPECT_FALSE(result.success);EXPECT_NE(result.message.find("Missing asset GUID"),std::string::npos);
    std::ofstream(root/".aeassetdb",std::ios::trunc)<<"{\"not-a-guid\":\"content/hero.asset\"}";
    result=CookProjectAssets(root/"game.aeproject",output,CookTarget::Windows);
    EXPECT_FALSE(result.success);EXPECT_NE(result.message.find("database GUID"),std::string::npos);
}
TEST_F(AssetCookerTest, OutputInsideContentIsRejectedBeforeCreatingStaging) {
    auto result=CookProjectAssets(root/"game.aeproject",root/"content/build",CookTarget::Android);
    EXPECT_FALSE(result.success);EXPECT_FALSE(std::filesystem::exists(root/"content/build.cooking"));
    std::error_code error;
    std::filesystem::create_directory_symlink(root/"content",root/"content-alias",error);
    if(error) GTEST_SKIP()<<"Directory symlink unavailable";
    result=CookProjectAssets(root/"game.aeproject",root/"content-alias/build",CookTarget::Android);
    EXPECT_FALSE(result.success);EXPECT_FALSE(std::filesystem::exists(root/"content/build.cooking"));
}
TEST_F(AssetCookerTest, OmitsRegisteredAuthoringSourcesButRejectsRuntimeReferencesToThem) {
    Asset::AssetDatabase db;ASSERT_TRUE(db.Load(root/".aeassetdb"));
    const auto sourceGuid=db.Register("content/authoring.png");ASSERT_TRUE(db.Save());
    const auto cooked=CookProjectAssets(root/"game.aeproject",output,CookTarget::Android);
    ASSERT_TRUE(cooked.success)<<cooked.message;
    Asset::AssetDatabase shipped;ASSERT_TRUE(shipped.Load(output/".aeassetdb"));
    EXPECT_TRUE(shipped.HasGuid(guid));EXPECT_FALSE(shipped.HasGuid(sourceGuid));
    EXPECT_FALSE(std::filesystem::exists(output/"content/authoring.png"));
    std::filesystem::remove_all(output);
    const auto scene=nlohmann::json{{"entities",nlohmann::json::array({
        {{"components",{{"PrimitiveMeshComponent",{{"materialGuid",sourceGuid.value}}}}}}})}}.dump();
    const auto* bytes=reinterpret_cast<const std::byte*>(scene.data());
    ASSERT_TRUE(Asset::WriteAeFile(root/"content/main.asset",Asset::AssetKind::Scene,{bytes,bytes+scene.size()}));
    const auto rejected=CookProjectAssets(root/"game.aeproject",output,CookTarget::Android);
    EXPECT_FALSE(rejected.success);EXPECT_NE(rejected.message.find("authoring source"),std::string::npos);
}
TEST_F(AssetCookerTest, ExistingDanglingStagingSymlinkIsNeverOwnedOrRemoved) {
    const auto stage=std::filesystem::path(output.string()+".cooking");
    std::error_code error;
    std::filesystem::create_symlink(root/"missing-target",stage,error);
    if(error) GTEST_SKIP()<<"Symlink creation unavailable";
    const auto result=CookProjectAssets(root/"game.aeproject",output,CookTarget::Android);
    EXPECT_FALSE(result.success);EXPECT_TRUE(std::filesystem::is_symlink(std::filesystem::symlink_status(stage)));
    std::filesystem::remove(stage);
}
TEST_F(AssetCookerTest, RootedCatalogRefusesTraversalWithoutChangingRecords) {
    std::ofstream(root/"bad-db")<<"{\"0000000000000001\":\"../outside\"}";
    Asset::AssetDatabase db; ASSERT_TRUE(db.Load(root/"bad-db"));
    EXPECT_FALSE(db.RootPaths(root));EXPECT_EQ(db.Resolve({1}),std::filesystem::path("../outside"));
}
TEST_F(AssetCookerTest, ParticleSystemAssetsAndDependenciesAreValidatedDuringCook) {
    Asset::ParticleSystemAsset sys;
    Asset::ParticleEmitterAsset em;
    em.name = "Sparks";
    em.emitterUpdate.push_back(Asset::MakeDefaultParticleModule(1U, Asset::ParticleModuleType::SpawnRate));
    em.particleSpawn.push_back(Asset::MakeDefaultParticleModule(2U, Asset::ParticleModuleType::ShapePoint));
    auto sprite = Asset::MakeDefaultParticleModule(3U, Asset::ParticleModuleType::SpriteRenderer);
    sprite.strings["Texture"] = "hero.asset";
    em.render.push_back(sprite);
    sys.emitters.push_back(em);
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(sys, root/"content/VFX_Sparks.asset"));

    Asset::AssetDatabase db;
    ASSERT_TRUE(db.Load(root/".aeassetdb"));
    const auto vfxGuid = db.Register("content/VFX_Sparks.asset");
    ASSERT_TRUE(db.Save());

    const auto cooked = CookProjectAssets(root/"game.aeproject", output, CookTarget::Windows);
    ASSERT_TRUE(cooked.success) << cooked.message;
    EXPECT_TRUE(std::filesystem::exists(output/"content/VFX_Sparks.asset"));
    Asset::AssetDatabase shipped;
    ASSERT_TRUE(shipped.Load(output/".aeassetdb"));
    EXPECT_TRUE(shipped.HasGuid(vfxGuid));
    std::filesystem::remove_all(output);

    const auto sourceGuid = db.Register("content/authoring.png");
    ASSERT_TRUE(db.Save());
    sys.emitters[0].render[0].strings["Texture"] = std::to_string(sourceGuid.value);
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(sys, root/"content/VFX_Sparks.asset"));
    const auto rejectedSource = CookProjectAssets(root/"game.aeproject", output, CookTarget::Windows);
    EXPECT_FALSE(rejectedSource.success);
    EXPECT_NE(rejectedSource.message.find("authoring source"), std::string::npos);

    sys.emitters[0].render[0].strings["Texture"] = "999999999999";
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(sys, root/"content/VFX_Sparks.asset"));
    const auto rejectedMissing = CookProjectAssets(root/"game.aeproject", output, CookTarget::Windows);
    EXPECT_FALSE(rejectedMissing.success);
    EXPECT_NE(rejectedMissing.message.find("Missing asset GUID"), std::string::npos);
}
TEST_F(AssetCookerTest, BuiltinParticleFlipbooksCookOnlyAsKnownTextureAliases) {
    Asset::ParticleSystemAsset sys;
    Asset::ParticleEmitterAsset emitter;
    emitter.name = "Gas";
    emitter.render.push_back(Asset::MakeDefaultParticleModule(1U, Asset::ParticleModuleType::SpriteRenderer));
    sys.emitters.push_back(emitter);
    const auto path = root/"content/VFX_Gas.asset";
    auto& strings = sys.emitters[0].render[0].strings;
    Asset::AssetDatabase db;
    ASSERT_TRUE(db.Load(root/".aeassetdb"));
    ASSERT_NE(db.Register("content/VFX_Gas.asset").value, 0U);
    ASSERT_TRUE(db.Save());
    for (const auto* alias : {"builtin://vfx/fire", "builtin://vfx/smoke"}) {
        strings["Texture"] = alias;
        ASSERT_TRUE(Asset::SaveParticleSystemAsset(sys, path));
        const auto cooked = CookProjectAssets(root/"game.aeproject", output, CookTarget::Windows);
        ASSERT_TRUE(cooked.success) << cooked.message;
        Asset::ParticleSystemAsset shipped;
        ASSERT_TRUE(Asset::LoadParticleSystemAsset(output/"content/VFX_Gas.asset", shipped));
        EXPECT_EQ(shipped.emitters[0].render[0].strings.at("Texture"), alias);
        std::filesystem::remove_all(output);
    }
    strings["Texture"] = "builtin://vfx/unrecognized";
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(sys, path));
    EXPECT_FALSE(CookProjectAssets(root/"game.aeproject", output, CookTarget::Windows).success);
    strings["Texture"] = "builtin://vfx/fire";
    strings["Material"] = "builtin://vfx/smoke";
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(sys, path));
    EXPECT_FALSE(CookProjectAssets(root/"game.aeproject", output, CookTarget::Windows).success);
}
TEST_F(AssetCookerTest, CooksAuthoredMaterialsEntitiesAndHonorsConfiguredMaxTextureSize) {
    const std::string entityJson = "{\"entities\":[]}";
    const auto* entityBytes = reinterpret_cast<const std::byte*>(entityJson.data());
    for (const std::string_view file : {"hero.aentity", "legacy.asset", "legacy.aent", "legacy.apfb", "legacy.aeprefab"}) {
        ASSERT_TRUE(Asset::WriteAeFile(root/"content"/file, Asset::AssetKind::Prefab,
                                      {entityBytes, entityBytes + entityJson.size()}));
    }
    Asset::TextureAsset largeTex;
    largeTex.width = 4096U;
    largeTex.height = 4U;
    largeTex.pixels.resize(4096U * 4U * 4U, std::byte{255});
    ASSERT_TRUE(Asset::SaveTextureAsset(largeTex, root/"content/albedo.asset"));
    std::ofstream(root/"project.aesettings") << "{\"rendering\":{\"textures\":{\"maxSizePerTier\":4096}}}\n";

    Asset::AssetDatabase db;
    ASSERT_TRUE(db.Load(root/".aeassetdb"));
    const auto entityGuid = db.Register("content/hero.aentity");
    const auto legacyGuid = db.Register("content/legacy.asset");
    ASSERT_TRUE(db.Save());

    const auto cooked = CookProjectAssets(root/"game.aeproject", output, CookTarget::Windows);
    ASSERT_TRUE(cooked.success) << cooked.message;
    for (const std::string_view file : {"hero.aentity", "legacy.asset", "legacy.aent", "legacy.apfb", "legacy.aeprefab"}) {
        const auto prefab = Asset::ReadAeFile(output/"content"/file);
        ASSERT_TRUE(prefab.has_value()) << file;
        EXPECT_EQ(prefab->first.assetType, Asset::AssetKind::Prefab);
    }
    Asset::AssetDatabase shipped;
    ASSERT_TRUE(shipped.Load(output/".aeassetdb"));
    EXPECT_TRUE(shipped.HasGuid(entityGuid));
    EXPECT_TRUE(shipped.HasGuid(legacyGuid));
    Asset::TextureAsset cookedTex;
    ASSERT_TRUE(Asset::LoadTextureAsset(output/"content/albedo.asset", cookedTex));
    EXPECT_EQ(cookedTex.width, 4096U);
}

TEST_F(AssetCookerTest, CookLinuxTargetWritesLinuxMetadata) {
    const auto cooked = CookProjectAssets(root/"game.aeproject", output, CookTarget::Linux);
    ASSERT_TRUE(cooked.success) << cooked.message;
    std::ifstream report(output/"cooked.json");
    ASSERT_TRUE(report.good());
    const std::string contents((std::istreambuf_iterator<char>(report)), std::istreambuf_iterator<char>());
    EXPECT_NE(contents.find("\"target\": \"linux\""), std::string::npos);
}
} // namespace
} // namespace AE::Pack::Tests
