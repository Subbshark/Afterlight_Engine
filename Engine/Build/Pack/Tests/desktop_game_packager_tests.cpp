// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stop_token>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "Support/test_scratch.h"
#include "ae_file_envelope.h"
#include "desktop_game_packager.h"
#include "editor_project_package.h"

namespace AE::Pack::Tests {
namespace {

namespace fs = std::filesystem;

class DesktopGamePackagerTest : public ::testing::Test {
protected:
    fs::path root;
    DesktopGamePackageOptions options;

    void SetUp() override {
#if !defined(_WIN32) && !defined(__linux__)
        GTEST_SKIP() << "No native desktop game export for this host";
#endif
        root = AE::Tests::MakeTestCaseDirectory("desktop-game");
        const auto source = root / "source";
        const auto engine = root / "engine";
        options.projectFile = source / "First Game.aeproject";
        options.outputDirectory = root / "packaged";
        options.runtimeExecutablePath = engine / "runtime";
        fs::create_directories(source / "content");
        fs::create_directories(engine / "shaders");
        Platform::EditorProjectPackage package;
        package.revision = 1;
        package.projectId = "desktop-package-test";
        package.displayName = "First Game";
        package.productMetadata.name = "First Game";
        package.productMetadata.shortName = "first-game";
        package.contentRoot = "content";
        package.startupScenePath = "main.asset";
        package.assetDatabasePath = ".aeassetdb";
        package.settingsPath = "project.aesettings";
        ASSERT_TRUE(Platform::EditorProjectPackageCodec::Save(options.projectFile, package).IsAccepted());
        const std::string scene = "{\"entities\":[]}";
        const auto* data = reinterpret_cast<const std::byte*>(scene.data());
        for (const auto name : {"main.asset", "alternate.asset"}) {
            ASSERT_TRUE(Asset::WriteAeFile(source / "content" / name, Asset::AssetKind::Scene,
                                           {data, data + scene.size()}));
        }
        std::ofstream(engine / "shaders" / "basic_3d.glsl") << "stub shader";
        std::ofstream(source / "content" / "authoring.png") << "not a runtime file";

        // A header fixture, not a runnable game. Real launch is exercised in the integration smoke.
        std::array<unsigned char, 70> bytes{};
#if defined(_WIN32)
        bytes[0] = 'M'; bytes[1] = 'Z'; bytes[60] = 64;
        bytes[64] = 'P'; bytes[65] = 'E'; bytes[68] = 0x64; bytes[69] = 0x86;
#else
        bytes[0] = 0x7f; bytes[1] = 'E'; bytes[2] = 'L'; bytes[3] = 'F';
        bytes[4] = 2; bytes[5] = 1; bytes[16] = 3;
#if defined(__aarch64__)
        bytes[18] = 183;
#else
        bytes[18] = 62;
#endif
#endif
        std::ofstream bin(options.runtimeExecutablePath, std::ios::binary);
        bin.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        bin.close();
#if !defined(_WIN32)
        fs::permissions(options.runtimeExecutablePath, fs::perms::owner_exec, fs::perm_options::add);
#endif
    }

    void TearDown() override {
        if (!root.empty()) fs::remove_all(root);
    }
};

TEST_F(DesktopGamePackagerTest, PublishesStandaloneLayoutAndOnlyOverridesTheExportedStartup) {
    options.startupSceneOverride = "alternate.asset";
    const auto result = PackageDesktopGame(options);
    ASSERT_TRUE(result.IsSuccess()) << result.message;
    EXPECT_TRUE(fs::is_regular_file(result.launcherPath));
    EXPECT_TRUE(fs::is_regular_file(options.outputDirectory / "shaders" / "basic_3d.glsl"));
    EXPECT_FALSE(fs::exists(options.outputDirectory / "content" / "authoring.png"));
    std::ifstream boot(options.outputDirectory / DesktopGameBootFile, std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(boot), {}), "First Game.aeproject");
    const auto saved = Platform::EditorProjectPackageCodec::Load(options.projectFile);
    const auto exported = Platform::EditorProjectPackageCodec::Load(options.outputDirectory / options.projectFile.filename());
    ASSERT_TRUE(saved.IsAccepted());
    ASSERT_TRUE(exported.IsAccepted());
    EXPECT_EQ(saved.package->startupScenePath, fs::path("main.asset"));
    EXPECT_EQ(exported.package->startupScenePath, fs::path("alternate.asset"));
}

TEST_F(DesktopGamePackagerTest, CarriesEngineNoticesInTheStandaloneDistribution) {
    const auto notices = options.runtimeExecutablePath.parent_path() / "AfterlightNotices";
    fs::create_directory(notices);
    std::ofstream(notices / "THIRD_PARTY_NOTICES.md") << "fixture notices";
    const auto result = PackageDesktopGame(options);
    ASSERT_TRUE(result.IsSuccess()) << result.message;
    std::ifstream exported(options.outputDirectory / "AfterlightNotices/THIRD_PARTY_NOTICES.md", std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(exported), {}), "fixture notices");
}

TEST_F(DesktopGamePackagerTest, ExistingOrRacingDestinationIsNeverReplaced) {
    fs::create_directory(options.outputDirectory);
    EXPECT_FALSE(PackageDesktopGame(options).IsSuccess());
    ASSERT_TRUE(fs::is_empty(options.outputDirectory));
    fs::remove(options.outputDirectory);
    bool created = false;
    const auto result = PackageDesktopGame(options, [&](const std::string_view message) {
        if (message == "Publishing the standalone game") created = fs::create_directory(options.outputDirectory);
    });
    EXPECT_TRUE(created);
    EXPECT_FALSE(result.IsSuccess());
    EXPECT_TRUE(fs::is_empty(options.outputDirectory));
    for (const auto& entry : fs::directory_iterator(root)) {
        EXPECT_FALSE(entry.path().filename().string().starts_with(".afterlight-package-"));
    }
}

TEST_F(DesktopGamePackagerTest, CancellationAndMalformedRuntimeLeaveNoPartialOutput) {
    std::stop_source stop;
    const auto stopped = PackageDesktopGame(options, [&](const std::string_view message) {
        if (message == "Staging runtime, shaders and dependencies") stop.request_stop();
    }, stop.get_token());
    EXPECT_EQ(stopped.code, DesktopGamePackageCode::Cancelled);
    EXPECT_FALSE(fs::exists(options.outputDirectory));
    std::ofstream(options.runtimeExecutablePath, std::ios::trunc) << "wrong runtime";
    EXPECT_FALSE(PackageDesktopGame(options).IsSuccess());
    EXPECT_FALSE(fs::exists(options.outputDirectory));
}

} // namespace
} // namespace AE::Pack::Tests
