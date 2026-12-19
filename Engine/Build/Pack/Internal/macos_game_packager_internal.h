// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "macos_game_packager.h"

namespace AE::Pack::MacGameInternal {

enum class Cpu { Arm64, X86_64 };
enum class ImageType { Executable, DynamicLibrary };

struct NativeImage final {
    Cpu cpu;
    std::uint32_t minimumSystemVersion;
    bool usesBundledFrameworks = false;
    std::string installName;
    std::vector<std::string> dependencies;
};

/// Throws for non-macOS, universal/unsupported, or malformed files. The first exporter targets
/// one native architecture; both slices of a future universal template must be checked separately.
[[nodiscard]] NativeImage ReadNativeImage(const std::filesystem::path& path, ImageType expected);

struct BundleStage final {
    std::filesystem::path bundle;
    std::vector<std::filesystem::path> dylibs;
};

struct StopRequested {};

/// Portable layout and cook step, tested independently of Apple signing and publication.
[[nodiscard]] BundleStage StageBundle(const MacGamePackageOptions& options, const std::filesystem::path& stageRoot,
                                      Cpu cpu, std::string_view engineVersion,
                                      const std::function<void(std::string_view)>& progress, std::stop_token stop);

} // namespace AE::Pack::MacGameInternal
