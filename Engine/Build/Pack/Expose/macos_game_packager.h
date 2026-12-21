// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <filesystem>
#include <functional>
#include <stop_token>
#include <string_view>

#include "desktop_game_packager.h"

namespace AE::Pack {

// Shared with the native runtime. Signed bundle contents are never used for writable game data.
inline constexpr std::string_view MacGameExecutable = "Play-Afterlight";
inline constexpr std::string_view MacGameResources = "Resources";
inline constexpr std::string_view MacGameProject = "Game";

struct MacGamePackageOptions final {
    std::filesystem::path projectFile;
    std::filesystem::path runtimeTemplateDirectory;
    std::filesystem::path outputBundle;
    std::filesystem::path startupSceneOverride;
};

/// Development .app export. Requires a compatible native macOS game template and codesign.
/// Writes only to a new .app; never edits the source project, a template, or an existing output.
/// Ad-hoc signing is for local smoke testing, not Developer ID distribution or notarization.
[[nodiscard]] DesktopGamePackageResult PackageMacGame(
    const MacGamePackageOptions& options,
    const std::function<void(std::string_view)>& progress = {},
    std::stop_token stop = {});

} // namespace AE::Pack
