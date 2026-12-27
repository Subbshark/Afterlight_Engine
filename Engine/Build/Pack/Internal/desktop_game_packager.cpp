// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "desktop_game_packager.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include <nlohmann/json.hpp>

#include "asset_cooker.h"
#include "editor_project_package.h"

namespace AE::Pack {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

struct StopRequested {};

void CheckStop(const std::stop_token stop) {
    if (stop.stop_requested()) throw StopRequested{};
}

[[nodiscard]] bool IsLocalRelative(const fs::path& path) {
    return !path.empty() && !path.has_root_path() &&
        std::none_of(path.begin(), path.end(), [](const auto& part) { return part == ".."; });
}

[[nodiscard]] bool IsChildOf(const fs::path& parent, const fs::path& child) {
    const auto relative = child.lexically_relative(parent);
    return !relative.empty() && IsLocalRelative(relative);
}

void CopyRegularFile(const fs::path& from, const fs::path& to) {
    if (!fs::is_regular_file(from)) throw std::runtime_error("Missing required file: " + from.string());
    fs::create_directories(to.parent_path());
    fs::copy_file(from, to);
}

void CopyTree(const fs::path& source, const fs::path& dest, const std::stop_token stop) {
    if (!fs::is_directory(source)) throw std::runtime_error("Missing required directory: " + source.string());
    const auto canonicalSource = fs::canonical(source);
    for (const auto& entry : fs::recursive_directory_iterator(source)) {
        CheckStop(stop);
        if (entry.is_directory() && !entry.is_symlink()) continue;
        if (!IsChildOf(canonicalSource, fs::canonical(entry.path())) || !entry.is_regular_file()) {
            throw std::runtime_error("Unsupported linked export dependency: " + entry.path().string());
        }
        CopyRegularFile(entry.path(), dest / entry.path().lexically_relative(source));
    }
}

struct StagingDirectory final {
    fs::path root;
    ~StagingDirectory() {
        if (!root.empty()) {
            std::error_code ignored;
            fs::remove_all(root, ignored);
        }
    }
};

void PublishNewDirectory(const fs::path& staged, const fs::path& output) {
#if defined(_WIN32)
    if (MoveFileExW(staged.c_str(), output.c_str(), 0)) return;
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                            "Cannot publish game (the destination must be new)");
#elif defined(__linux__) && !defined(__ANDROID__) && defined(SYS_renameat2)
    constexpr unsigned kRenameNoReplace = 1;
    if (::syscall(SYS_renameat2, AT_FDCWD, staged.c_str(), AT_FDCWD, output.c_str(), kRenameNoReplace) == 0) return;
    throw std::system_error(errno, std::generic_category(), "Cannot publish game (the destination must be new)");
#else
    throw std::runtime_error("Safe package publication is not available on this host.");
#endif
}

void CheckRuntime(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::array<unsigned char, 64> header{};
    if (!input.read(reinterpret_cast<char*>(header.data()), header.size())) {
        throw std::runtime_error("A matching desktop game runtime is missing or unreadable.");
    }
#if defined(_WIN32)
    if (header[0] != 'M' || header[1] != 'Z') throw std::runtime_error("Expected a Windows runtime.");
    const std::uint32_t offset = header[60] | (static_cast<std::uint32_t>(header[61]) << 8) |
        (static_cast<std::uint32_t>(header[62]) << 16) | (static_cast<std::uint32_t>(header[63]) << 24);
    input.seekg(offset);
    std::array<unsigned char, 6> pe{};
    if (!input.read(reinterpret_cast<char*>(pe.data()), pe.size()) || pe[0] != 'P' || pe[1] != 'E' ||
        pe[2] != 0 || pe[3] != 0 || pe[4] != 0x64 || pe[5] != 0x86) {
        throw std::runtime_error("Expected an x86-64 Windows runtime.");
    }
#elif defined(__linux__) && !defined(__ANDROID__)
    constexpr unsigned char kMachine =
#if defined(__aarch64__)
        183;
#else
        62;
#endif
    if (header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' || header[3] != 'F' ||
        header[4] != 2 || header[5] != 1 || (header[16] != 2 && header[16] != 3) ||
        header[17] != 0 || header[18] != kMachine || header[19] != 0 ||
        ::access(path.c_str(), X_OK) != 0) {
        throw std::runtime_error("Expected an executable Linux runtime for this CPU.");
    }
#else
    throw std::runtime_error("Desktop export is not available on this host.");
#endif
}

[[nodiscard]] fs::path LauncherName(const fs::path& manifest) {
    std::string name = "Play-";
    const auto stem = manifest.stem().u8string();
    for (const auto c : stem) {
        if (name.size() >= 85) break;
        if ((c >= u8'a' && c <= u8'z') || (c >= u8'A' && c <= u8'Z') ||
            (c >= u8'0' && c <= u8'9') || c == u8'-' || c == u8'_') {
            name.push_back(static_cast<char>(c));
        } else if (name.back() != '-') {
            name.push_back('-');
        }
    }
    if (name == "Play-") name += "Game";
#if defined(_WIN32)
    name += ".exe";
#endif
    return fs::path(name);
}

void CopyRuntimePlugins(const fs::path& source, const fs::path& target, const std::stop_token stop) {
    if (!fs::is_directory(source)) return;
    for (const auto& entry : fs::directory_iterator(source)) {
        CheckStop(stop);
        if (!entry.is_directory() || entry.is_symlink()) continue;
        for (const auto& file : fs::directory_iterator(entry.path())) {
            CheckStop(stop);
            if ((file.path().extension() != ".aplug" && file.path().extension() != ".plugin") || !file.is_regular_file()) continue;
            if (file.is_symlink() || file.file_size() > 256 * 1024) {
                throw std::runtime_error("Invalid plugin descriptor: " + file.path().string());
            }
            std::ifstream input(file.path());
            const auto plugin = Json::parse(input);
            if (plugin.value("editorOnly", false)) continue;
#if defined(_WIN32)
            constexpr auto kPlatform = "windows";
#else
            constexpr auto kPlatform = "linux";
#endif
            const auto platformLibrary = plugin.at("libraries").value(kPlatform, std::string{});
            if (platformLibrary.empty()) {
                throw std::runtime_error("A runtime plugin does not provide this target: " + file.path().string());
            }
            const fs::path lib(std::u8string(platformLibrary.begin(), platformLibrary.end()));
            if (!IsLocalRelative(lib) || !fs::is_regular_file(entry.path() / lib)) {
                throw std::runtime_error("A runtime plugin binary is missing: " + file.path().string());
            }
            const fs::path releasePlugin = target / entry.path().filename();
            if (fs::exists(releasePlugin)) throw std::runtime_error("Duplicate runtime plugin package: " + releasePlugin.string());
            CopyTree(entry.path(), releasePlugin, stop);
            break;
        }
    }
}

} // namespace

DesktopGamePackageResult PackageDesktopGame(const DesktopGamePackageOptions& options,
                                             const std::function<void(std::string_view)>& progress,
                                             const std::stop_token stop) {
    try {
        CheckStop(stop);
        const auto report = [&progress](const std::string_view message) { if (progress) progress(message); };
        report("Checking saved project and native runtime");
        const auto project = fs::canonical(options.projectFile);
        const auto projectRoot = project.parent_path();
        const auto runtime = fs::absolute(options.runtimeExecutablePath).lexically_normal();
        const auto runtimeDirectory = runtime.parent_path();
        const auto requested = fs::absolute(options.outputDirectory).lexically_normal();
        if (requested.filename().empty() || !fs::is_directory(requested.parent_path())) {
            throw std::runtime_error("Choose an existing parent folder and a new game folder.");
        }
        const auto output = fs::canonical(requested.parent_path()) / requested.filename();
        if (fs::symlink_status(output).type() != fs::file_type::not_found) {
            throw std::runtime_error("An export folder already exists here. Choose a new folder.");
        }
        if (IsChildOf(projectRoot, output)) throw std::runtime_error("Export outside the source project folder.");
        if (IsChildOf(runtimeDirectory, output)) throw std::runtime_error("Export outside the engine installation.");
        CheckRuntime(runtime);
        const auto manifest = Platform::EditorProjectPackageCodec::Load(project);
        if (!manifest.IsAccepted()) throw std::runtime_error(manifest.result.message);
        const auto& scene = options.startupSceneOverride.empty() ? manifest.package->startupScenePath : options.startupSceneOverride;
        if (!IsLocalRelative(scene)) throw std::runtime_error("Select a saved startup level inside the project's content folder.");
        const auto content = fs::canonical(projectRoot / manifest.package->contentRoot);
        const auto sourceScene = fs::canonical(content / scene);
        if (!IsChildOf(content, sourceScene) || !fs::is_regular_file(sourceScene)) {
            throw std::runtime_error("The saved startup level is missing or outside the content folder.");
        }
        const auto manifestName = project.filename().u8string();
        if (manifestName.size() > 256 || manifestName.find_first_of(u8"\r\n") != std::u8string::npos) {
            throw std::runtime_error("The project filename cannot be used in a standalone launch descriptor.");
        }
        const auto shaders = runtimeDirectory / "shaders";
        if (!fs::is_regular_file(shaders / "basic_3d.glsl")) {
            throw std::runtime_error("The runtime installation is missing its bundled shaders.");
        }

        StagingDirectory staging;
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned retry = 0; retry < 32; ++retry) {
            const auto candidate = output.parent_path() /
                (".afterlight-package-" + std::to_string(nonce) + "-" + std::to_string(retry));
            if (fs::create_directory(candidate)) { staging.root = candidate; break; }
        }
        if (staging.root.empty()) throw std::runtime_error("Cannot reserve a package staging directory.");
        const auto game = staging.root / "game";
#if defined(_WIN32)
        constexpr auto target = CookTarget::Windows;
#else
        constexpr auto target = CookTarget::Linux;
#endif
        report("Cooking assets and the startup level");
        CheckStop(stop);
        const auto cooked = CookProjectAssets(project, game, target, options.startupSceneOverride, stop);
        CheckStop(stop);
        if (!cooked.success) throw std::runtime_error("Cook failed: " + cooked.message);

        report("Staging runtime, shaders and dependencies");
        const auto launcher = LauncherName(project);
        CopyRegularFile(runtime, game / launcher);
        fs::permissions(game / launcher, fs::status(runtime).permissions());
        CopyTree(shaders, game / "shaders", stop);
        // Older or source-built runtime installations may not carry packaged notice files.
        const auto noticeDirectory = runtimeDirectory / "AfterlightNotices";
        if (fs::exists(noticeDirectory)) {
            if (fs::is_symlink(noticeDirectory)) throw std::runtime_error("Unsupported linked notices directory.");
            CopyTree(noticeDirectory, game / "AfterlightNotices", stop);
        }
        if (fs::is_directory(runtimeDirectory / "lib")) CopyTree(runtimeDirectory / "lib", game / "lib", stop);
#if defined(_WIN32)
        for (const auto& file : fs::directory_iterator(runtimeDirectory)) {
            CheckStop(stop);
            auto extension = file.path().extension().wstring();
            for (auto& c : extension) if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
            if (extension == L".dll" && file.is_regular_file()) {
                CopyRegularFile(file.path(), game / file.path().filename());
            }
        }
#endif
        CopyRuntimePlugins(runtimeDirectory / "Plugins", game / "Plugins", stop);
        CopyRuntimePlugins(projectRoot / "Plugins", game / "Plugins", stop);
        {
            std::ofstream boot(game / DesktopGameBootFile, std::ios::binary);
            boot.write(reinterpret_cast<const char*>(manifestName.data()), static_cast<std::streamsize>(manifestName.size()));
            boot.close();
            if (!boot) throw std::runtime_error("Could not write the standalone game launch descriptor.");
        }
        CheckRuntime(game / launcher);
        if (!fs::is_regular_file(game / project.filename()) || !fs::is_regular_file(game / "cooked.json")) {
            throw std::runtime_error("The staged package is missing its cooked project files.");
        }
        report("Publishing the standalone game");
        CheckStop(stop);
        PublishNewDirectory(game, output);
        return {DesktopGamePackageCode::Success, "Standalone game package ready.", output / launcher};
    } catch (const StopRequested&) {
        return {DesktopGamePackageCode::Cancelled, "Packaging cancelled. No output was replaced.", {}};
    } catch (const std::exception& error) {
        return {DesktopGamePackageCode::Failed, error.what(), {}};
    }
}

} // namespace AE::Pack
