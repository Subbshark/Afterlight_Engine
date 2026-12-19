// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "Support/test_scratch.h"
#include "ae_file_envelope.h"
#include "editor_project_package.h"
#include "macos_game_packager.h"
#include "../Internal/macos_game_packager_internal.h"

namespace AE::Pack::Tests {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace MacGameInternal;

using Bytes = std::vector<unsigned char>;

void Append(Bytes& bytes, const std::uint32_t n) {
    for (const unsigned shift : {0, 8, 16, 24}) bytes.push_back(static_cast<unsigned char>(n >> shift));
}

void Set(Bytes& bytes, const std::size_t offset, const std::uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) bytes.at(offset + i) = static_cast<unsigned char>(n >> (i * 8U));
}

[[nodiscard]] Bytes Words(const std::initializer_list<std::uint32_t> words) {
    Bytes result;
    for (const auto word : words) Append(result, word);
    return result;
}

[[nodiscard]] Bytes PathCommand(const std::uint32_t kind, const std::uint32_t first,
                                const std::string_view path) {
    Bytes result = Words({kind, 0, first});
    result.resize(first);
    for (const char c : path) result.push_back(static_cast<unsigned char>(c));
    result.push_back(0);
    while (result.size() % 8 != 0) result.push_back(0);
    Set(result, 4, static_cast<std::uint32_t>(result.size()));
    return result;
}

/// File-format fixture, not an executable or a substitute for a Mac native launch.
[[nodiscard]] Bytes Image(const bool executable = true, const std::uint32_t platform = 1,
                          const Cpu cpu = Cpu::Arm64, const std::string_view dependency = "/usr/lib/libSystem.B.dylib",
                          const std::string_view installName = {},
                          const std::uint32_t minimumSystemVersion = 13U << 16U) {
    std::vector<Bytes> commands{Words({0x32, 24, platform, minimumSystemVersion, 15U << 16U, 0})};
    if (executable) {
        commands.push_back(Words({0x80000028, 24, 0, 0, 0, 0}));
        commands.push_back(PathCommand(0xe, 12, "/usr/lib/dyld"));
        commands.push_back(PathCommand(0x8000001c, 12, "@executable_path/../Frameworks"));
    } else {
        commands.push_back(PathCommand(0xd, 24, installName));
    }
    commands.push_back(PathCommand(0xc, 24, dependency));
    std::uint32_t commandBytes = 0;
    for (const auto& command : commands) commandBytes += static_cast<std::uint32_t>(command.size());
    if (executable) Set(commands[1], 8, 32 + commandBytes);
    const auto arm = cpu == Cpu::Arm64;
    auto binary = Words({0xfeedfacf, arm ? 0x0100000cU : 0x01000007U, arm ? 0U : 3U,
                         executable ? 2U : 6U, static_cast<std::uint32_t>(commands.size()), commandBytes, 0, 0});
    for (const auto& command : commands) binary.insert(binary.end(), command.begin(), command.end());
    binary.push_back(0);
    return binary;
}

void Write(const fs::path& file, const Bytes& bytes) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

[[nodiscard]] std::string Read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

class MacGamePackagerTest : public ::testing::Test {
protected:
    fs::path root;
    fs::path stage;
    MacGamePackageOptions options;
    Platform::EditorProjectPackage package;

    void SetUp() override {
        root = AE::Tests::MakeTestCaseDirectory("mac-game-export");
        stage = root / "Stage";
        options.projectFile = root / "Editable source" / "Test Game.aeproject";
        options.runtimeTemplateDirectory = root / "Native template";
        options.outputBundle = root / "Finished Game.app";
        options.startupSceneOverride = "Alternate.asset";
        fs::create_directories(stage);
        fs::create_directories(options.projectFile.parent_path() / "content");
        fs::create_directories(options.runtimeTemplateDirectory / "shaders");
        package.revision = 1;
        package.projectId = "mac-game-export-test";
        package.displayName = "Test Game";
        package.productMetadata.name = "Test <Game> & Relay";
        package.productMetadata.shortName = "game";
        package.productMetadata.buildNumber = 24;
        package.contentRoot = "content";
        package.startupScenePath = "Main.asset";
        package.assetDatabasePath = ".aeassetdb";
        package.settingsPath = "project.aesettings";
        package.applicationSettings.applicationIdentifiersByTarget["macos"] = "com.afterlight.test-game";
        ASSERT_TRUE(Platform::EditorProjectPackageCodec::Save(options.projectFile, package).IsAccepted());
        const std::string scene = "{\"entities\":[]}";
        const auto* data = reinterpret_cast<const std::byte*>(scene.data());
        for (const auto name : {"Main.asset", "Alternate.asset"}) {
            ASSERT_TRUE(Asset::WriteAeFile(options.projectFile.parent_path() / "content" / name,
                                           Asset::AssetKind::Scene, {data, data + scene.size()}));
        }
        std::ofstream(options.projectFile.parent_path() / "content" / "draft.fbx") << "not shipped";
        std::ofstream(options.runtimeTemplateDirectory / "shaders" / "basic_3d.glsl") << "fixture";
        std::ofstream(options.runtimeTemplateDirectory / "export-template.json")
            << R"({"schema":1,"bootProtocol":1,"kind":"afterlight-game-runtime","target":"macos","architecture":"arm64","engineVersion":"0.6.5+build.0"})";
        Write(options.runtimeTemplateDirectory / "ae_runtime", Image());
    }

    void TearDown() override {
        if (!root.empty()) fs::remove_all(root);
    }

    [[nodiscard]] BundleStage Stage() {
        return StageBundle(options, stage, Cpu::Arm64, "0.6.5+build.0", {}, {});
    }
};

TEST_F(MacGamePackagerTest, StagesNativeLayoutAndCookWithoutChangingSource) {
    const auto original = Read(options.projectFile);
    const auto staged = Stage();
    EXPECT_FALSE(fs::exists(options.outputBundle)); // only native verification may publish
    const auto contents = staged.bundle / "Contents";
    const auto resources = contents / "Resources";
    const auto project = resources / "Game";
    EXPECT_EQ(Read(options.projectFile), original);
    EXPECT_TRUE(fs::is_regular_file(contents / "MacOS" / MacGameExecutable));
    EXPECT_EQ(Read(resources / DesktopGameBootFile), "Test Game.aeproject");
    EXPECT_EQ(Json::parse(Read(project / "cooked.json")).at("target"), "macos");
    const auto exported = Platform::EditorProjectPackageCodec::Load(project / options.projectFile.filename());
    ASSERT_TRUE(exported.IsAccepted());
    EXPECT_EQ(exported.package->startupScenePath, "Alternate.asset");
    EXPECT_FALSE(fs::exists(project / "content" / "draft.fbx"));
    EXPECT_TRUE(fs::is_regular_file(resources / "shaders" / "basic_3d.glsl"));
    const auto plist = Read(contents / "Info.plist");
    EXPECT_NE(plist.find("<key>CFBundleIdentifier</key><string>com.afterlight.test-game</string>"), std::string::npos);
    EXPECT_NE(plist.find("<key>CFBundleDisplayName</key><string>Test &lt;Game&gt; &amp; Relay</string>"), std::string::npos);
    EXPECT_NE(plist.find("<key>CFBundleVersion</key><string>24</string>"), std::string::npos);
    EXPECT_NE(plist.find("<key>LSMinimumSystemVersion</key><string>13.0.0</string>"), std::string::npos);
}

TEST_F(MacGamePackagerTest, RejectsWrongEngineCpuAndApplePlatform) {
    EXPECT_THROW(static_cast<void>(StageBundle(options, stage, Cpu::Arm64, "0.0.0", {}, {})), std::runtime_error);
    EXPECT_THROW(static_cast<void>(StageBundle(options, stage, Cpu::X86_64, "0.6.5+build.0", {}, {})), std::runtime_error);
    for (const auto platform : {2U, 6U, 7U}) { // iOS, Catalyst, Simulator
        Write(options.runtimeTemplateDirectory / "ae_runtime", Image(true, platform));
        EXPECT_THROW(static_cast<void>(Stage()), std::runtime_error) << platform;
    }
    Write(options.runtimeTemplateDirectory / "ae_runtime", Image(true, 1, Cpu::X86_64));
    EXPECT_THROW(static_cast<void>(Stage()), std::runtime_error);
    EXPECT_TRUE(fs::is_empty(stage));
}

TEST_F(MacGamePackagerTest, RejectsMalformedImagesAndNonportableDependencies) {
    const auto executable = options.runtimeTemplateDirectory / "ae_runtime";
    auto truncated = Image();
    truncated.pop_back();
    EXPECT_NO_THROW(static_cast<void>(ReadNativeImage(executable, ImageType::Executable)));
    Write(executable, truncated);
    EXPECT_THROW(static_cast<void>(ReadNativeImage(executable, ImageType::Executable)), std::runtime_error);
    auto malformed = Image();
    Set(malformed, 36, 0);
    Write(executable, malformed);
    EXPECT_THROW(static_cast<void>(ReadNativeImage(executable, ImageType::Executable)), std::runtime_error);
    Write(executable, Image(true, 1, Cpu::Arm64, "/opt/homebrew/lib/libglfw.3.dylib"));
    EXPECT_THROW(static_cast<void>(Stage()), std::runtime_error);
    fs::remove_all(stage / "Game.app");
    Write(executable, Image(true, 1, Cpu::Arm64, "@rpath/libMissing.dylib"));
    EXPECT_THROW(static_cast<void>(Stage()), std::runtime_error);
}

TEST_F(MacGamePackagerTest, CopiesPrivateLibrariesAndRecordsHighestDeploymentMinimum) {
    const auto frameworks = options.runtimeTemplateDirectory / "Frameworks";
    fs::create_directory(frameworks);
    Write(options.runtimeTemplateDirectory / "ae_runtime", Image(true, 1, Cpu::Arm64, "@rpath/libGame.dylib"));
    Write(frameworks / "libGame.dylib",
          Image(false, 1, Cpu::Arm64, "/usr/lib/libSystem.B.dylib", "@rpath/libGame.dylib", 14U << 16U));
    const auto staged = Stage();
    ASSERT_EQ(staged.dylibs.size(), 1U);
    EXPECT_EQ(staged.dylibs.front(), staged.bundle / "Contents" / "Frameworks" / "libGame.dylib");
    EXPECT_TRUE(fs::is_regular_file(staged.dylibs.front()));
    EXPECT_NE(Read(staged.bundle / "Contents" / "Info.plist").find("<string>14.0.0</string>"),
              std::string::npos);
}

#if !defined(_WIN32)
TEST_F(MacGamePackagerTest, SeparatesRuntimePluginCodeFromResourcesAndExcludesEditorPlugins) {
    const auto dir = options.runtimeTemplateDirectory / "Plugins" / "Grouped" / "Native";
    const auto editor = options.runtimeTemplateDirectory / "Plugins" / "Editor";
    fs::create_directories(dir);
    fs::create_directories(editor);
    std::ofstream(dir / "Native.plugin")
        << R"({"id":"ae.fixture","version":"1.0.0","libraries":{"macos":"libNative.dylib","linux":"native.so"}})";
    std::ofstream(dir / "native.so") << "never copied";
    Write(dir / "libNative.dylib",
          Image(false, 1, Cpu::Arm64, "/usr/lib/libSystem.B.dylib", "@rpath/libNative.dylib"));
    std::ofstream(editor / "Editor.plugin") << R"({"id":"ae.editor","editorOnly":true})";
    const auto staged = Stage();
    const auto contents = staged.bundle / "Contents";
    const auto plugin = contents / "Resources" / "Plugins" / "ae.fixture";
    const auto binary = contents / "Frameworks" / "libNative.dylib";
    EXPECT_TRUE(fs::is_regular_file(plugin / "Native.plugin"));
    EXPECT_TRUE(fs::is_symlink(plugin / "libNative.dylib"));
    EXPECT_EQ(fs::canonical(plugin / "libNative.dylib"), fs::canonical(binary));
    EXPECT_FALSE(fs::exists(plugin / "native.so"));
    EXPECT_FALSE(fs::exists(contents / "Resources" / "Plugins" / "ae.editor"));
}
#endif

TEST_F(MacGamePackagerTest, RequiresBundleIdentityAndProtectsReadonlyRuntimeData) {
    package.applicationSettings.applicationIdentifiersByTarget.clear();
    ASSERT_TRUE(Platform::EditorProjectPackageCodec::Save(options.projectFile, package).IsAccepted());
    EXPECT_THROW(static_cast<void>(Stage()), std::runtime_error);
    package.applicationSettings.applicationIdentifiersByTarget["macos"] = "com.afterlight.valid";
    package.applicationSettings.portableUserData = true;
    ASSERT_TRUE(Platform::EditorProjectPackageCodec::Save(options.projectFile, package).IsAccepted());
    EXPECT_THROW(static_cast<void>(Stage()), std::runtime_error);
    EXPECT_TRUE(fs::is_empty(stage));
}

TEST_F(MacGamePackagerTest, DoesNotSilentlyOmitSelectedRuntimePlugin) {
    const auto plugins = options.projectFile.parent_path() / "Plugins";
    fs::create_directory(plugins);
    std::ofstream(plugins / "plugins.json") << R"({"enabled":["ae.missing-runtime"]})";
    EXPECT_THROW(static_cast<void>(Stage()), std::runtime_error);
}

TEST_F(MacGamePackagerTest, RejectsProjectMetadataChangedWhilePreparingCook) {
    bool changed = false;
    const auto progress = [&](const std::string_view message) {
        if (message != "Cooking the saved project for macOS") return;
        package.applicationSettings.portableUserData = true;
        changed = Platform::EditorProjectPackageCodec::Save(options.projectFile, package).IsAccepted();
    };
    EXPECT_THROW(static_cast<void>(StageBundle(options, stage, Cpu::Arm64, "0.6.5+build.0", progress, {})),
                 std::runtime_error);
    EXPECT_TRUE(changed);
    EXPECT_FALSE(fs::exists(options.outputBundle));
}

TEST_F(MacGamePackagerTest, CancellationCanStopBeforeCook) {
    std::stop_source cancellation;
    const auto progress = [&](const std::string_view message) {
        if (message == "Cooking the saved project for macOS") cancellation.request_stop();
    };
    EXPECT_THROW(static_cast<void>(StageBundle(options, stage, Cpu::Arm64, "0.6.5+build.0", progress,
                                              cancellation.get_token())), StopRequested);
    EXPECT_FALSE(fs::exists(options.outputBundle));
    EXPECT_FALSE(fs::exists(stage / "Game.app" / "Contents" / "Resources" / "Game"));
}

#if !defined(__APPLE__)
TEST_F(MacGamePackagerTest, PublicApiFailsClosedOffMacEvenWithAFormatFixture) {
    const auto result = PackageMacGame(options);
    EXPECT_FALSE(result.IsSuccess());
    EXPECT_NE(result.message.find("native Mac"), std::string::npos);
    EXPECT_FALSE(fs::exists(options.outputBundle));
    EXPECT_TRUE(fs::is_empty(stage));
}
#endif

} // namespace
} // namespace AE::Pack::Tests
