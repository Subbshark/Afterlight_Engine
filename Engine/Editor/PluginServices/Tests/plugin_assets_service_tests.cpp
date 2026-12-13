// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "ae_assets.h"
#include "ae_file_envelope.h"
#include "editor.h"
#include "engine_core.h"
#include "plugin_host_context.h"
#include "Support/test_scratch.h"
#include "editor_asset_type_extension.h"
#include "native_plugin_host.h"
#include "plugin_services_editor.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <thread>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace AE::PluginServices::Tests {
namespace {

const std::filesystem::path kAssetsPluginPath{AE_TEST_PLUGIN_ASSETS_PATH};

struct ReportService final {
    AeServiceHeader header{sizeof(ReportService), 1U};
    void (*note)(const char* what) = nullptr;
};

std::vector<std::string>& Notes() {
    static std::vector<std::string> notes;
    return notes;
}

ReportService& Report() {
    static ReportService report{{sizeof(ReportService), 1U}, [](const char* what) { Notes().emplace_back(what); }};
    return report;
}

TEST(PluginAssetsService, APluginRegistersAnAssetTypeTheEditorListsAndRemovesOnUnload) {
    Notes().clear();
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(services.Register("ae.report.v1", &Report()));
    ASSERT_TRUE(RegisterEditorPluginServices(services));
    EXPECT_FALSE(RegisterEditorPluginServices(services)) << "registered once";

    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    const Plugins::NativePluginLoadResult loaded = host.Load(kAssetsPluginPath);
    ASSERT_TRUE(loaded.IsLoaded()) << loaded.message;
    EXPECT_EQ(Notes(), (std::vector<std::string>{"second register: busy", "bad extension: refused"}));

    const Editor::EditorAssetTypeExtension type = Editor::EditorAssetTypes().Find(".asset", AE_ASSET_KIND_POSE_DATABASE);
    EXPECT_EQ(type.label, "Test Asset");
    EXPECT_EQ(type.addGroup, "Tests");
    EXPECT_FALSE(type.hideFromAdd) << "old descriptor has no flags";
    const auto legacy = Editor::EditorAssetTypes().Find(".aetest");
    EXPECT_TRUE(legacy.hideFromAdd);
    EXPECT_EQ(legacy.label, "Legacy Test Asset");
    EXPECT_TRUE(std::ranges::none_of(Editor::EditorAssetTypes().ListCreatable(), [](const auto& entry) {
        return entry.extension == ".aetest";
    }));
    const auto legacyFile = std::filesystem::temp_directory_path() / "existing.aetest";
    Notes().clear();
    EXPECT_TRUE(legacy.open(legacyFile));
    EXPECT_EQ(Notes(), (std::vector<std::string>{"open", legacyFile.generic_string()}));

    Notes().clear();
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / "ae_plugin_assets_test";
    std::filesystem::create_directories(directory);
    const std::string file = (directory / "new.asset").generic_string();
    EXPECT_TRUE(type.create(file));
    EXPECT_TRUE(type.open(file));
    EXPECT_EQ(Notes(), (std::vector<std::string>{"create", file, "write own: ok", "write other: denied", "open", file}));
    EXPECT_FALSE(std::filesystem::exists(file + ".other"));
    std::filesystem::remove_all(directory);

    Notes().clear();
    EXPECT_TRUE(host.Unload("ae.test-assets"));
    EXPECT_TRUE(Editor::EditorAssetTypes().Find(".aetest").extension.empty()) << "the type goes with the plugin";
    EXPECT_EQ(Notes(), (std::vector<std::string>{"shutdown"}));
    UnregisterEditorPluginServices(services);
}

TEST(PluginAssetsService, CreateExclusiveOwnsPublicationAndNeverReplaces) {
    namespace fs = std::filesystem;
    const auto scratch = ::AE::Tests::MakeTestCaseDirectory("plugin_create_asset_exclusive");
    const auto content = scratch / "Content";
    ASSERT_TRUE(fs::create_directories(content));

    Core::EngineConfig config{};
    config.headless = true;
    config.projectContentRoot = content;
    config.assetDatabaseFilePath = scratch / "project.aeassetdb";
    config.logFilePath = scratch / "editor.log";
    config.settingsFilePath = scratch / "settings.json";
    config.projectSettingsFilePath = scratch / "project_settings.json";
    config.inputMapFilePath = scratch / "input_map.json";
    config.saveDirectoryPath = scratch / "saves";
    config.shaderCachePath = scratch / "shader_cache";
    config.shaderSourceRealDirectory = ::AE::Tests::RepositoryRoot() / "Engine/Runtime/RHI/Shader/built_in";
    config.shaderSourceMountPrefix = "shaders";
    Core::EngineCore engine(config);
    engine.Init();
    ASSERT_TRUE(engine.Load());
    {
        Editor::Editor editor(engine.GetServices(), content / "main.aescene", 16U, &engine);
        editor.Init();
        Plugins::PluginServiceRegistry services;
        ASSERT_TRUE(RegisterEditorPluginServices(services));
        BindEditor(&editor, scratch);
        struct Cleanup final {
            Plugins::PluginServiceRegistry& services;
            Editor::Editor& editor;
            ~Cleanup() {
                BindEditor(nullptr);
                UnregisterEditorPluginServices(services);
                editor.Shutdown();
            }
        } cleanup{services, editor};
        Plugins::PluginHostContext context("ae.test-exclusive", {AE_CAPABILITY_EDITOR_ASSETS}, &services, nullptr);
        struct ContextCleanup final {
            Plugins::PluginHostContext& context;
            ~ContextCleanup() { context.RunUnload(); }
        } contextCleanup{context};
        const auto* host = context.Host();
        const auto* assets = static_cast<const AeAssetsService*>(host->getService(host, AE_SERVICE_ASSETS));
        ASSERT_NE(assets, nullptr);
        ASSERT_GE(assets->header.structSize, sizeof(AeAssetsService));
        ASSERT_NE(assets->createProjectAssetExclusive, nullptr);
        const auto typeAction = +[](void*, const char*) -> AeResult { return AE_OK; };
        const std::uint32_t kind = AE_ASSET_KIND_POSE_INTERACTION;
        const AeAssetTypeDesc type{sizeof(type), ".asset", "Interaction Test", "", typeAction, typeAction,
                                   nullptr, kind, 0U};
        ASSERT_EQ(assets->registerAssetType(host, &type), AE_OK);
        const std::uint8_t data[]{'{', '}'};
        const auto create = [&](const fs::path& path, const std::uint32_t wantedKind) {
            const auto utf8 = path.generic_u8string();
            return assets->createProjectAssetExclusive(host, reinterpret_cast<const char*>(utf8.c_str()),
                                                        wantedKind, data, sizeof(data));
        };
        const auto in = content / "new.asset";
        const auto out = scratch / "outside.asset";
        EXPECT_EQ(create(out, kind), AE_ERR_INVALID_ARGUMENT);
        EXPECT_FALSE(fs::exists(out));
        EXPECT_EQ(create(in, AE_ASSET_KIND_POSE_ROUTER), AE_ERR_DENIED);
        EXPECT_FALSE(fs::exists(in));
        AeResult wrongThread = AE_OK;
        std::thread worker([&] { wrongThread = create(in, kind); });
        worker.join();
        EXPECT_EQ(wrongThread, AE_ERR_WRONG_THREAD);
        EXPECT_FALSE(fs::exists(in));

        const auto occupied = content / "occupied.asset";
        { std::ofstream stream(occupied); stream << "existing file"; }
        EXPECT_EQ(create(occupied, kind), AE_ERR_BUSY);
        std::ifstream existing(occupied);
        std::string untouched;
        std::getline(existing, untouched);
        EXPECT_EQ(untouched, "existing file");

        const auto alias = content / "dangling.asset";
        std::error_code error;
        fs::create_symlink(out, alias, error);
        if (!error) {
            EXPECT_EQ(create(alias, kind), AE_ERR_BUSY);
            EXPECT_TRUE(fs::is_symlink(alias));
            EXPECT_FALSE(fs::exists(out));
            fs::remove(alias, error);
        }

        EXPECT_EQ(create(in, kind), AE_OK);
        EXPECT_EQ(create(in, kind), AE_ERR_BUSY);
        const auto decoded = Asset::ReadAeFile(in);
        ASSERT_TRUE(decoded.has_value());
        EXPECT_EQ(decoded->first.assetType, Asset::AssetKind::PoseInteraction);
        EXPECT_EQ(decoded->second, (std::vector<std::byte>{std::byte{'{'}, std::byte{'}'}}));
        EXPECT_EQ(engine.GetServices().GetAssetDatabase().GetRegisteredAssets().size(), 1U);
        const auto snapshot = engine.GetServices().GetProjectFileIndex().GetSnapshot();
        const auto entry = std::ranges::find(snapshot.entries, in.filename(), &Asset::ProjectFileEntry::relativePath);
        ASSERT_NE(entry, snapshot.entries.end());
        EXPECT_TRUE(entry->registeredAssetGuid.has_value());
        EXPECT_TRUE(std::ranges::none_of(fs::directory_iterator(content), [](const auto& item) {
            return item.path().filename().string().starts_with(".ae-asset-create-");
        }));
    }
    engine.Shutdown();
}

} // namespace
} // namespace AE::PluginServices::Tests
