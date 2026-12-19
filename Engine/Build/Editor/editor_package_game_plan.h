// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <filesystem>
#include <string>

namespace AE::Editor {

/// A point-in-time preview of the active project's saved inputs. This never creates an output
/// directory or saves a project. The worker repeats all checks before it publishes the package.
struct PackageGamePlan final {
    std::filesystem::path project;
    std::filesystem::path projectLevel;
    std::filesystem::path currentLevel;
    std::filesystem::path output;
    std::filesystem::path runtimeSource;
    std::string game;
    std::string version;
    std::string applicationIdentifier;
    std::string problem;
    bool projectLevelAvailable = false;
    bool useCurrent = false;
    bool android = false;
    bool androidBundle = false;

    [[nodiscard]] const std::filesystem::path& StartupLevel() const noexcept {
        return useCurrent ? currentLevel : projectLevel;
    }
    [[nodiscard]] bool operator==(const PackageGamePlan&) const = default;
};

/// Resolves a source-built editor's matching staged template or the installed sibling runtime.
[[nodiscard]] std::filesystem::path ResolveDesktopGameRuntime(const std::filesystem::path& editorExecutable);

[[nodiscard]] std::filesystem::path ResolveAndroidGameTemplate(const std::filesystem::path& editorExecutable);

[[nodiscard]] PackageGamePlan InspectPackageGame(
    const std::filesystem::path& project, const std::filesystem::path& savedLevel,
    const std::filesystem::path& runtime, const std::filesystem::path& destinationParent,
    bool useCurrent, bool android = false, bool androidBundle = false);

} // namespace AE::Editor
