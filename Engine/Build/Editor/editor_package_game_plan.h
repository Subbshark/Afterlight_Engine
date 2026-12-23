// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace AE::Editor {

/// A point-in-time preview of the active project's saved inputs. This never creates an output
/// directory or saves a project. The worker repeats all checks before it publishes the package.
struct PackageGamePlan final {
    std::filesystem::path project;
    std::filesystem::path projectLevel;
    std::filesystem::path output;
    std::filesystem::path runtimeSource;
    std::string game;
    std::string version;
    std::string applicationIdentifier;
    std::string problem;
    bool projectLevelAvailable = false;
    std::uint64_t projectRevision = 0;
    bool android = false;
    bool androidBundle = false;

    [[nodiscard]] const std::filesystem::path& StartupLevel() const noexcept {
        return projectLevel;
    }
    [[nodiscard]] bool operator==(const PackageGamePlan&) const = default;
};

/// Resolves a source-built editor's matching staged template or the installed sibling runtime.
[[nodiscard]] std::filesystem::path ResolveDesktopGameRuntime(const std::filesystem::path& editorExecutable);

[[nodiscard]] std::filesystem::path ResolveAndroidGameTemplate(const std::filesystem::path& editorExecutable);

[[nodiscard]] PackageGamePlan InspectPackageGame(
    const std::filesystem::path& project, const std::filesystem::path& runtime,
    const std::filesystem::path& destinationParent, bool android = false, bool androidBundle = false);

/// Save one content-relative scene as the project-wide boot level. Empty result means success.
[[nodiscard]] std::string SaveProjectMainLevel(const std::filesystem::path& project,
    const std::filesystem::path& contentRelativeScene, std::uint64_t expectedRevision);

} // namespace AE::Editor
