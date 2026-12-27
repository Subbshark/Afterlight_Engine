// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "engine_core.h"
#include "export_templates.h"
#include "editor_package_game_plan.h"

#include "ae_file_envelope.h"
#include "editor_project_package.h"

#include <cstdint>
#include <exception>
#include <filesystem>
#include <limits>
#include <string>
#include <system_error>
#include <utility>

namespace AE::Editor {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] fs::path Inside(const fs::path& directory, const fs::path& path) {
    const auto relative = path.lexically_relative(directory);
    return relative.empty() || *relative.begin() == ".." ? fs::path{} : relative;
}

[[nodiscard]] fs::path SavedScene(const fs::path& content, const fs::path& path) {
    if (path.empty()) return {};
    std::error_code error;
    const auto absolute = fs::canonical(path, error);
    if (error || !fs::is_regular_file(absolute, error)) return {};
    const auto relative = Inside(content, absolute);
    if (relative.empty()) return {};
    // Inspect only the fixed-size header on the UI thread. A valid file name alone is not
    // enough: a material and a scene can both have the .asset extension.
    const auto header = Asset::ReadAeFileHeader(absolute);
    return header && header->assetType == Asset::AssetKind::Scene ? relative : fs::path{};
}

} // namespace

fs::path ResolveDesktopGameRuntime(const fs::path& editorExecutable) {
    if (editorExecutable.empty()) return {};
#if defined(_WIN32)
    constexpr auto platform = "Windows";
    constexpr auto runtimeName = "ae_runtime.exe";
#elif defined(__linux__) && !defined(__ANDROID__)
    constexpr auto platform = "Linux";
    constexpr auto runtimeName = "ae_runtime";
#else
    return {};
#endif
#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
    const auto bin = editorExecutable.parent_path();
    if (const auto installed = Pack::InstalledExportTemplates(Core::EngineCore::GetEngineVersion().ToString());
        !installed.empty()) return installed / platform / runtimeName;
    const auto host = bin.parent_path();
    const auto outputs = host.parent_path();
    const auto aebt = outputs.parent_path();
    if (host.filename() == platform && outputs.filename() == "bin" && aebt.filename() == ".aebt") {
        const auto build = aebt.parent_path() / "Engine" / "Build";
        const auto folder = build / "ExportTemplates" / platform / bin.filename();
        std::error_code error;
        if (fs::is_regular_file(build / "README.md", error) &&
            fs::is_regular_file(folder / runtimeName, error) &&
            fs::is_regular_file(folder / "shaders" / "basic_3d.glsl", error)) {
            return folder / runtimeName;
        }
    }
    return bin / runtimeName;
#endif
}

fs::path ResolveAndroidGameTemplate(const fs::path& editorExecutable) {
#if defined(_WIN32)
    constexpr auto platform = "Windows";
#elif defined(__linux__) && !defined(__ANDROID__)
    constexpr auto platform = "Linux";
#else
    static_cast<void>(editorExecutable);
    return {};
#endif
#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
    if (editorExecutable.empty()) return {};
    if (const auto shared = Pack::InstalledExportTemplates(Core::EngineCore::GetEngineVersion().ToString());
        !shared.empty()) return shared / "android-arm64-v8a";
    const auto bin = editorExecutable.parent_path();
    const auto installed = bin / "ExportTemplates" / "android-arm64-v8a";
    std::error_code error;
    if (fs::is_directory(installed, error)) return installed;
    const auto host = bin.parent_path();
    const auto outputs = host.parent_path();
    const auto aebt = outputs.parent_path();
    if (host.filename() == platform && outputs.filename() == "bin" && aebt.filename() == ".aebt") {
        const auto build = aebt.parent_path() / "Engine" / "Build";
        if (fs::is_regular_file(build / "README.md", error)) {
            return build / "ExportTemplates" / "android-arm64-v8a";
        }
    }
    return installed;
#endif
}

std::string SaveProjectMainLevel(const fs::path& project, const fs::path& contentRelativeScene,
                                 const std::uint64_t expectedRevision) {
    try {
        const auto manifestPath = fs::canonical(project);
        auto loaded = Platform::EditorProjectPackageCodec::Load(manifestPath);
        if (!loaded.IsAccepted()) return loaded.result.message;
        auto& manifest = *loaded.package;
        if (manifest.revision != expectedRevision) return "Project settings changed. Reopen this window and try again.";
        if (contentRelativeScene.empty() || contentRelativeScene.has_root_path() ||
            contentRelativeScene != contentRelativeScene.lexically_normal()) return "Choose a saved level in this project.";
        const auto root = manifestPath.parent_path();
        const auto content = fs::canonical(root / manifest.contentRoot);
        const auto saved = SavedScene(content, content / contentRelativeScene);
        if (Inside(root, content).empty() || saved.empty() || saved != contentRelativeScene) {
            return "That path is not a saved level inside this project's Content folder.";
        }
        if (manifest.startupScenePath == saved) return {};
        if (manifest.revision == std::numeric_limits<std::uint64_t>::max()) return "The project revision cannot be increased.";
        manifest.startupScenePath = saved;
        ++manifest.revision;
        const auto result = Platform::EditorProjectPackageCodec::ApplyUpdate(manifestPath, expectedRevision, manifest);
        return result.IsAccepted() ? std::string{} : result.message;
    } catch (const std::exception& error) {
        return std::string("Could not save the main level: ") + error.what();
    }
}

PackageGamePlan InspectPackageGame(const fs::path& project, const fs::path& runtime,
                                   const fs::path& destinationParent, const bool android, const bool androidBundle) {
    PackageGamePlan plan;
    plan.android = android;
    plan.androidBundle = android && androidBundle;
    plan.runtimeSource = runtime;
    try {
        if (project.empty() || !fs::is_regular_file(project)) {
            plan.problem = "Open a saved project in Afterlight before packaging.";
            return plan;
        }
        plan.project = fs::canonical(project);
        const auto loaded = Platform::EditorProjectPackageCodec::Load(plan.project);
        if (!loaded.IsAccepted()) {
            plan.problem = "Cannot read the active project: " + loaded.result.message;
            return plan;
        }
        const auto& package = *loaded.package;
        plan.game = package.productMetadata.name.empty() ? package.displayName : package.productMetadata.name;
        plan.version = package.productMetadata.version;
        if (android) {
            const auto& ids = package.applicationSettings.applicationIdentifiersByTarget;
            if (const auto it = ids.find("android"); it != ids.end()) plan.applicationIdentifier = it->second;
        }
        const auto root = plan.project.parent_path();
        const auto content = fs::canonical(root / package.contentRoot);
        if (Inside(root, content).empty()) {
            plan.problem = "The content folder points outside this project.";
            return plan;
        }
        plan.projectRevision = package.revision;
        plan.projectLevel = package.startupScenePath;
        plan.projectLevelAvailable = !SavedScene(content, content / plan.projectLevel).empty();
        if (!plan.projectLevelAvailable) {
            plan.problem = "Set a saved Main Level in Project Settings. The open viewport is not used for export.";
        }
#if defined(_WIN32)
        constexpr auto desktopSuffix = "-Windows";
#elif defined(__linux__) && !defined(__ANDROID__)
        constexpr auto desktopSuffix = "-Linux";
#else
        constexpr auto desktopSuffix = "-Game";
        if (plan.problem.empty()) plan.problem = "Open this project on Windows or Linux to package a desktop game.";
#endif
        const auto suffix = plan.androidBundle ? "-Android-AAB" : (android ? "-Android" : desktopSuffix);
        if (!android && plan.problem.empty() && (runtime.empty() || !fs::is_regular_file(runtime))) {
            plan.problem = "Missing desktop runtime. Build AERuntime in the matching configuration or reinstall the engine.";
        }
        if (!android && plan.problem.empty() && !fs::is_regular_file(runtime.parent_path() / "shaders" / "basic_3d.glsl")) {
            plan.problem = "Missing built-in shaders. Restore the engine's shaders folder.";
        }
        const auto parent = fs::canonical(destinationParent.empty() ? root.parent_path() : destinationParent);
        if (!fs::is_directory(parent) || !Inside(root, parent).empty() ||
            (!runtime.empty() &&
             !Inside(fs::weakly_canonical(android ? runtime : runtime.parent_path()), parent).empty())) {
            plan.problem = "Choose an output folder outside the project and the engine installation.";
            return plan;
        }
        auto name = plan.project.stem();
        name += suffix;
        for (unsigned i = 1; i <= 1000; ++i) {
            auto candidate = parent / name;
            if (i > 1) candidate += "-" + std::to_string(i);
            if (fs::symlink_status(candidate).type() == fs::file_type::not_found) {
                plan.output = std::move(candidate);
                return plan;
            }
        }
        plan.problem = "Choose a different folder. All build names are taken.";
    } catch (const std::exception& error) {
        plan.problem = std::string("Check the project and output paths: ") + error.what();
    }
    return plan;
}

} // namespace AE::Editor
