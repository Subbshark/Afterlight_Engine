// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

namespace AE::Pack {

inline constexpr std::string_view DesktopGameBootFile = "afterlight-game.boot";

struct DesktopGamePackageOptions final {
    std::filesystem::path projectFile;
    std::filesystem::path runtimeExecutablePath;
    std::filesystem::path outputDirectory;
    // Optional, saved scene relative to the content root. Only the exported manifest changes.
    std::filesystem::path startupSceneOverride;
};

enum class DesktopGamePackageCode { Success, Failed, Cancelled };

struct DesktopGamePackageResult final {
    DesktopGamePackageCode code = DesktopGamePackageCode::Failed;
    std::string message;
    std::filesystem::path launcherPath;
    [[nodiscard]] bool IsSuccess() const noexcept { return code == DesktopGamePackageCode::Success; }
};

/// Run on a worker. The destination must not exist. Never edits the source project or
/// replaces an existing export. Reports progress from the calling thread.
[[nodiscard]] DesktopGamePackageResult PackageDesktopGame(
    const DesktopGamePackageOptions& options,
    const std::function<void(std::string_view)>& progress = {},
    std::stop_token stop = {});

} // namespace AE::Pack
