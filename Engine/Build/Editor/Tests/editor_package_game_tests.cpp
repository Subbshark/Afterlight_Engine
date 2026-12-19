// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_package_game_plan.h"

#include "Support/test_scratch.h"
#include "ae_file_envelope.h"
#include "editor_project_package.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace AE::Editor {
namespace {

namespace fs = std::filesystem;

class EditorPackageGameTest : public ::testing::Test {
protected:
    fs::path root, project, runtime, current, startup, builds;

    void SetUp() override {
#if !defined(_WIN32) && (!defined(__linux__) || defined(__ANDROID__))
        GTEST_SKIP() << "No native desktop game exporter on this host";
#endif
        root = AE::Tests::MakeTestCaseDirectory("game-preview");
        project = root / "source" / "First Game.aeproject";
        runtime = root / "engine" / "runtime";
        builds = root / "My Builds";
        current = root / "source" / "content" / "Level 2.asset";
        startup = current.parent_path() / "Level 1.asset";
        fs::create_directories(current.parent_path());
        fs::create_directories(runtime.parent_path() / "shaders");
        fs::create_directories(builds);
        Platform::EditorProjectPackage manifest;
        manifest.revision = 1;
        manifest.projectId = "desktop-preview-test";
        manifest.displayName = "Prototype";
        manifest.productMetadata.name = "First Game";
        manifest.productMetadata.version = "1.2.0";
        manifest.contentRoot = "content";
        manifest.startupScenePath = startup.filename();
        manifest.assetDatabasePath = ".aeassetdb";
        manifest.settingsPath = "project.aesettings";
        ASSERT_TRUE(Platform::EditorProjectPackageCodec::Save(project, manifest).IsAccepted());
        for (const auto& path : {current, startup}) {
            const std::string payload = "{\"entities\":[]}";
            const auto* bytes = reinterpret_cast<const std::byte*>(payload.data());
            ASSERT_TRUE(Asset::WriteAeFile(path, Asset::AssetKind::Scene, {bytes, bytes + payload.size()}));
        }
        std::ofstream(runtime) << "preview fixture";
        std::ofstream(runtime.parent_path() / "shaders" / "basic_3d.glsl") << "preview fixture";
    }
};

TEST_F(EditorPackageGameTest, SourceEditorUsesOnlyItsMatchingCompleteTemplate) {
#if defined(_WIN32)
    constexpr auto platform = "Windows";
    constexpr auto editorName = "ae_editor.exe";
    constexpr auto runtimeName = "ae_runtime.exe";
#else
    constexpr auto platform = "Linux";
    constexpr auto editorName = "ae_editor";
    constexpr auto runtimeName = "ae_runtime";
#endif
    const auto bin = root / ".aebt" / "bin" / platform / "Debug";
    const auto build = root / "Engine" / "Build";
    const auto base = build / "ExportTemplates" / platform;
    const auto staged = base / "Debug";
    const auto release = base / "Release";
    fs::create_directories(bin);
    fs::create_directories(release / "shaders");
    fs::create_directories(staged / "shaders");
    std::ofstream(build / "README.md") << "source marker";
    std::ofstream(release / runtimeName) << "different configuration";
    std::ofstream(release / "shaders" / "basic_3d.glsl") << "fixture";
    EXPECT_EQ(ResolveDesktopGameRuntime(bin / editorName), bin / runtimeName);
    std::ofstream(staged / runtimeName) << "debug";
    EXPECT_EQ(ResolveDesktopGameRuntime(bin / editorName), bin / runtimeName);
    std::ofstream(staged / "shaders" / "basic_3d.glsl") << "fixture";
    EXPECT_EQ(ResolveDesktopGameRuntime(bin / editorName), staged / runtimeName);
    const auto installed = root / "install";
    EXPECT_EQ(ResolveDesktopGameRuntime(installed / editorName), installed / runtimeName);
}

TEST_F(EditorPackageGameTest, AndroidPreviewUsesSavedIdAndSeparateOutputWithoutDesktopRuntime) {
    auto loaded = Platform::EditorProjectPackageCodec::Load(project);
    ASSERT_TRUE(loaded.IsAccepted());
    loaded.package->applicationSettings.applicationIdentifiersByTarget["android"] = "com.example.echo";
    ASSERT_TRUE(Platform::EditorProjectPackageCodec::Save(project, *loaded.package).IsAccepted());
    const auto kit = root / "Engine" / "Build" / "ExportTemplates" / "android-arm64-v8a";
    fs::create_directories(kit);
    const auto preview = InspectPackageGame(project, current, kit, builds, true, true);
    ASSERT_TRUE(preview.problem.empty()) << preview.problem;
    EXPECT_TRUE(preview.android);
    EXPECT_EQ(preview.runtimeSource, kit);
    EXPECT_EQ(preview.applicationIdentifier, "com.example.echo");
    EXPECT_EQ(preview.output.filename(), "First Game-Android");
    EXPECT_EQ(preview.StartupLevel(), current.filename());
    EXPECT_FALSE(fs::exists(preview.output));
    EXPECT_FALSE(InspectPackageGame(project, current, kit, kit, true, true).problem.empty());
    const auto bundle = InspectPackageGame(project, current, kit, builds, true, true, true);
    ASSERT_TRUE(bundle.problem.empty()) << bundle.problem;
    EXPECT_TRUE(bundle.androidBundle);
    EXPECT_FALSE(preview.androidBundle);
    EXPECT_EQ(bundle.output.filename(), "First Game-Android-AAB");
    EXPECT_EQ(bundle.applicationIdentifier, preview.applicationIdentifier);
    EXPECT_EQ(bundle.StartupLevel(), preview.StartupLevel());
    EXPECT_TRUE(fs::is_empty(builds));
}

TEST_F(EditorPackageGameTest, PreviewSwitchesBetweenSavedLevelsWithoutChangingTheProject) {
    const auto initial = InspectPackageGame(project, current, runtime, {}, false);
    ASSERT_TRUE(initial.problem.empty()) << initial.problem;
    EXPECT_EQ(initial.game, "First Game");
    EXPECT_EQ(initial.version, "1.2.0");
    EXPECT_EQ(initial.StartupLevel(), startup.filename());
    EXPECT_EQ(initial.output.parent_path(), fs::canonical(root));
    EXPECT_FALSE(fs::exists(initial.output));
    const auto changed = InspectPackageGame(project, current, runtime, builds, true);
    ASSERT_TRUE(changed.problem.empty()) << changed.problem;
    EXPECT_EQ(changed.StartupLevel(), current.filename());
    EXPECT_EQ(changed.output.parent_path(), fs::canonical(builds));
    EXPECT_TRUE(fs::is_empty(builds));
    const auto saved = Platform::EditorProjectPackageCodec::Load(project);
    ASSERT_TRUE(saved.IsAccepted());
    EXPECT_EQ(saved.package->startupScenePath, startup.filename());
}

TEST_F(EditorPackageGameTest, EveryBuildGetsANewFolderEvenWithFileNameCollisions) {
    const auto first = InspectPackageGame(project, {}, runtime, builds, false);
    ASSERT_TRUE(first.problem.empty()) << first.problem;
    fs::create_directory(first.output);
    std::ofstream(first.output / "keep.txt") << "previous";
    auto file = first.output;
    file += "-2";
    std::ofstream(file) << "occupied";
    const auto next = InspectPackageGame(project, {}, runtime, builds, false);
    ASSERT_TRUE(next.problem.empty()) << next.problem;
    auto expected = first.output;
    expected += "-3";
    EXPECT_EQ(next.output, expected);
    EXPECT_FALSE(fs::exists(next.output));
    EXPECT_TRUE(fs::is_regular_file(first.output / "keep.txt"));
}

TEST_F(EditorPackageGameTest, InvalidProjectAndOutputLocationsBlockTheBuild) {
    EXPECT_FALSE(InspectPackageGame({}, current, runtime, builds, false).problem.empty());
    for (const auto& parent : {project.parent_path(), current.parent_path(), runtime.parent_path(),
                               runtime.parent_path() / "shaders", builds / "not created"}) {
        const auto invalid = InspectPackageGame(project, current, runtime, parent, false);
        EXPECT_FALSE(invalid.problem.empty());
        EXPECT_TRUE(invalid.output.empty());
    }
    EXPECT_TRUE(fs::is_empty(builds));
}

TEST_F(EditorPackageGameTest, RejectsAnUnsavedLevelOrALevelFromAnotherProject) {
    const auto outside = builds / current.filename();
    fs::copy_file(current, outside);
    EXPECT_FALSE(InspectPackageGame(project, outside, runtime, builds, true).problem.empty());
    EXPECT_FALSE(InspectPackageGame(project, {}, runtime, builds, true).problem.empty());
    ASSERT_TRUE(fs::remove(startup));
    EXPECT_FALSE(InspectPackageGame(project, outside, runtime, builds, false).problem.empty());
    const auto fallback = InspectPackageGame(project, current, runtime, builds, false);
    EXPECT_TRUE(fallback.problem.empty()) << fallback.problem;
    EXPECT_FALSE(fallback.projectLevelAvailable);
    EXPECT_TRUE(fallback.useCurrent);
    EXPECT_EQ(fallback.StartupLevel(), current.filename());
}

TEST_F(EditorPackageGameTest, MissingDesktopRuntimeOrShadersExplainsWhatToRestore) {
    EXPECT_NE(InspectPackageGame(project, current, {}, builds, true).problem.find("AERuntime"), std::string::npos);
    ASSERT_TRUE(fs::remove(runtime.parent_path() / "shaders" / "basic_3d.glsl"));
    EXPECT_NE(InspectPackageGame(project, current, runtime, builds, true).problem.find("shaders"), std::string::npos);
}

TEST_F(EditorPackageGameTest, FollowsFolderAliasesBeforeCheckingProjectBoundaries) {
    const auto backToSource = builds / "alias";
    std::error_code error;
    fs::create_directory_symlink(current.parent_path(), backToSource, error);
    if (error) GTEST_SKIP() << "Folder links not available on this machine: " << error.message();
    EXPECT_FALSE(InspectPackageGame(project, current, runtime, backToSource, false).problem.empty());
    const auto outside = current.parent_path() / "outside";
    fs::create_directory_symlink(builds, outside);
    fs::copy_file(current, builds / "other.asset");
    const auto external = InspectPackageGame(project, outside / "other.asset", runtime, builds, true);
    EXPECT_TRUE(external.currentLevel.empty());
    EXPECT_FALSE(external.problem.empty());
}

TEST_F(EditorPackageGameTest, InvalidOrNonSceneEnvelopeIsNeverOfferedAsALevel) {
    std::ofstream(startup, std::ios::binary) << "invalid envelope";
    ASSERT_TRUE(Asset::WriteAeFile(current, Asset::AssetKind::Texture, {std::byte{1}}));
    const auto plan = InspectPackageGame(project, current, runtime, builds, false);
    EXPECT_FALSE(plan.problem.empty());
    EXPECT_FALSE(plan.projectLevelAvailable);
    EXPECT_TRUE(plan.currentLevel.empty());
    EXPECT_TRUE(fs::is_empty(builds));
}

} // namespace
} // namespace AE::Editor
