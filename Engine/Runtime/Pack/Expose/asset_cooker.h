// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include <filesystem>
#include <cstddef>
#include <string>
#include <stop_token>
#include <cstdint>
namespace AE::Pack {
enum class CookTarget { Windows, Android, Linux, MacOS, IOS };
struct AssetCookResult {
    bool success = false;
    std::string message;
    std::uintmax_t sourceBytes = 0;
    std::uintmax_t cookedBytes = 0;
    std::size_t fileCount = 0;
};
/// Consumes imported native assets; never mutates the authoring project. Publishes to a fresh
/// directory only after every file/catalog validates. Native paths and GUIDs stay stable.
[[nodiscard]] AssetCookResult CookProjectAssets(const std::filesystem::path& projectFile,
    const std::filesystem::path& output, CookTarget target,
    const std::filesystem::path& startupSceneOverride = {}, std::stop_token stop = {});
} // namespace AE::Pack
