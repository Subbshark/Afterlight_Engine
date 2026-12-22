// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>

#include "android_game_packager.h"
#include "asset_cooker.h"
#include "desktop_game_packager.h"
#include "engine_core.h"
#include "export_templates.h"
#include "macos_game_packager.h"
#include "project_packager.h"

namespace {

constexpr int kSuccessExitCode = 0;
constexpr int kUsageExitCode = 2;
constexpr int kOperationalFailureExitCode = 3;

void PrintUsage() {
    std::cerr << "Usage: ae_pack --project <path-to.aeproject> --runtime <path-to-ae_runtime> "
                 "--output <distributable-folder> [--cook windows|android|linux | --desktop-game]\n"
                 "       ae_pack --cook-only --project <path-to.aeproject> --output <new-cooked-folder> "
                 "--cook windows|android|linux|macos|ios [--startup-level <relative-scene>]\n"
                 "       ae_pack --android-game|--android-aab --project <path-to.aeproject> --template <arm64-directory> "
                 "--output <new-game-folder> [--startup-level <relative-scene>] [--application-id <id>]\n"
                 "       ae_pack --macos-app --project <path-to.aeproject> --template <matching-Mac-template> "
                 "--output <new-game.app> [--startup-level <relative-scene>] (native development preview)\n"
                 "       ae_pack --install-export-templates <afterlight.aetemplates>\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::cout << AE::Core::EngineCore::GetEngineVersion().ToString() << '\n';
        return kSuccessExitCode;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--install-export-templates") {
        const auto version = AE::Core::EngineCore::GetEngineVersion().ToString();
        const auto problem = AE::Pack::InstallExportTemplates(
            std::filesystem::path{reinterpret_cast<const char8_t*>(argv[2])}, AE::Pack::ExportTemplateStore(version), version);
        if (!problem.empty()) {
            std::cerr << problem << '\n';
            return kOperationalFailureExitCode;
        }
        std::cout << AE::Pack::InstalledExportTemplates(version).string() << '\n';
        return kSuccessExitCode;
    }
    AE::Pack::ProjectPackOptions options{};
    bool desktopGame = false;
    bool cookOnly = false;
    bool androidGame = false;
    bool androidBundle = false;
    bool macApp = false;
    std::filesystem::path gameTemplate;
    std::string applicationIdentifier;
    std::filesystem::path startupLevel;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        if ((argument == "--project" || argument == "--runtime" || argument == "--output" || argument == "--cook" || argument == "--startup-level" ||
             argument == "--template" || argument == "--application-id") && index + 1 >= argc) {
            PrintUsage();
            return kUsageExitCode;
        }
        if (argument == "--project") {
            options.projectFile = argv[++index];
        } else if (argument == "--runtime") {
            options.runtimeExecutablePath = argv[++index];
        } else if (argument == "--output") {
            options.outputDirectory = argv[++index];
        } else if (argument == "--desktop-game") {
            desktopGame = true;
        } else if (argument == "--android-game") {
            androidGame = true;
        } else if (argument == "--android-aab") {
            androidBundle = true;
        } else if (argument == "--macos-app") {
            macApp = true;
        } else if (argument == "--template") {
            gameTemplate = argv[++index];
        } else if (argument == "--application-id") {
            applicationIdentifier = argv[++index];
        } else if (argument == "--cook-only") {
            cookOnly = true;
        } else if (argument == "--startup-level") {
            startupLevel = argv[++index];
        } else if (argument == "--cook") {
            const std::string_view target = argv[++index];
            if (target == "windows") options.cookTarget = AE::Pack::CookTarget::Windows;
            else if (target == "android") options.cookTarget = AE::Pack::CookTarget::Android;
            else if (target == "linux") options.cookTarget = AE::Pack::CookTarget::Linux;
            else if (target == "macos") options.cookTarget = AE::Pack::CookTarget::MacOS;
            else if (target == "ios") options.cookTarget = AE::Pack::CookTarget::IOS;
            else { PrintUsage(); return kUsageExitCode; }
        } else {
            PrintUsage();
            return kUsageExitCode;
        }
    }
    if (options.projectFile.empty() || options.outputDirectory.empty()) {
        PrintUsage();
        return kUsageExitCode;
    }
    if (androidGame || androidBundle) {
        if ((androidGame && androidBundle) || macApp || desktopGame || cookOnly || options.cookTarget || gameTemplate.empty() ||
            !options.runtimeExecutablePath.empty()) {
            PrintUsage();
            return kUsageExitCode;
        }
        const auto android = AE::Pack::PackageAndroidGame(
            {options.projectFile, gameTemplate, options.outputDirectory, startupLevel, applicationIdentifier,
             androidBundle ? AE::Pack::AndroidGameFormat::AppBundle : AE::Pack::AndroidGameFormat::TestApk},
            [](const std::string_view progress) { std::cout << progress << '\n'; });
        if (!android.IsSuccess()) {
            std::cerr << "ae_pack failed: " << android.message << '\n';
            return kOperationalFailureExitCode;
        }
        std::cout << android.artifactPath.string() << '\n';
        return kSuccessExitCode;
    }
    if (macApp) {
        if (desktopGame || cookOnly || options.cookTarget || gameTemplate.empty() ||
            !options.runtimeExecutablePath.empty() || !applicationIdentifier.empty()) {
            PrintUsage();
            return kUsageExitCode;
        }
        const auto mac = AE::Pack::PackageMacGame(
            {options.projectFile, gameTemplate, options.outputDirectory, startupLevel},
            [](const std::string_view progress) { std::cout << progress << '\n'; });
        if (!mac.IsSuccess()) {
            std::cerr << "ae_pack failed: " << mac.message << '\n';
            return kOperationalFailureExitCode;
        }
        std::cout << mac.launcherPath.string() << '\n';
        return kSuccessExitCode;
    }
    if (!gameTemplate.empty() || !applicationIdentifier.empty()) {
        PrintUsage();
        return kUsageExitCode;
    }
    if (cookOnly) {
        if (desktopGame || !options.cookTarget || !options.runtimeExecutablePath.empty()) {
            PrintUsage();
            return kUsageExitCode;
        }
        const auto cooked = AE::Pack::CookProjectAssets(options.projectFile, options.outputDirectory,
                                                       *options.cookTarget, startupLevel);
        if (!cooked.success) {
            std::cerr << "ae_pack cook failed: " << cooked.message << '\n';
            return kOperationalFailureExitCode;
        }
        std::cout << cooked.message << '\n';
        return kSuccessExitCode;
    }
    if (options.runtimeExecutablePath.empty() || !startupLevel.empty() ||
        options.cookTarget == AE::Pack::CookTarget::MacOS || options.cookTarget == AE::Pack::CookTarget::IOS) {
        PrintUsage();
        return kUsageExitCode;
    }

    if (desktopGame) {
        if (options.cookTarget.has_value()) { PrintUsage(); return kUsageExitCode; }
        const auto desktop = AE::Pack::PackageDesktopGame(
            {options.projectFile, options.runtimeExecutablePath, options.outputDirectory, {}},
            [](const std::string_view progress) { std::cout << progress << '\n'; });
        if (!desktop.IsSuccess()) {
            std::cerr << "ae_pack failed: " << desktop.message << '\n';
            return kOperationalFailureExitCode;
        }
        std::cout << desktop.launcherPath.string() << '\n';
        return kSuccessExitCode;
    }

    const AE::Pack::ProjectPackResult result = AE::Pack::ProjectPackager::Pack(options);
    if (result.IsSuccess()) {
        std::cout << result.message << '\n';
        return kSuccessExitCode;
    }
    std::cerr << "ae_pack failed: " << result.message << '\n';
    return kOperationalFailureExitCode;
}
