// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

#include "desktop_game_packager.h"

namespace AE::Pack {

enum class AndroidGameFormat { TestApk, AppBundle };

struct AndroidGamePackageOptions final {
    std::filesystem::path projectFile;
    std::filesystem::path templateDirectory;
    std::filesystem::path outputDirectory;
    std::filesystem::path startupSceneOverride;
    // A blank value uses the saved Android ID, or a deterministic, isolated development ID.
    std::string applicationIdentifier;
    AndroidGameFormat format = AndroidGameFormat::TestApk;
};

struct AndroidGamePackageResult final {
    DesktopGamePackageCode code = DesktopGamePackageCode::Failed;
    std::string message;
    std::filesystem::path artifactPath;
    std::string applicationIdentifier;
    [[nodiscard]] bool IsSuccess() const noexcept { return code == DesktopGamePackageCode::Success; }
};

/// In-process availability check; does not run or install tools or generate a key.
[[nodiscard]] bool IsAndroidGameExportAvailable(const std::filesystem::path& templateDirectory, std::string& reason,
                                               AndroidGameFormat format = AndroidGameFormat::TestApk);

/// Builds a locally signed ARM64 sideload APK or an unsigned Android App Bundle. Runs on a worker;
/// never replaces previous exports or modifies the source project.
[[nodiscard]] AndroidGamePackageResult PackageAndroidGame(
    const AndroidGamePackageOptions& options,
    const std::function<void(std::string_view)>& progress = {},
    std::stop_token stop = {});

} // namespace AE::Pack
