// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "macos_game_packager_internal.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(__APPLE__) && TARGET_OS_OSX
#include <cerrno>
#include <cstdlib>
#include <spawn.h>
#include <stdio.h>
#include <system_error>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

#include <nlohmann/json.hpp>

#include "asset_cooker.h"
#include "editor_project_package.h"
#if defined(__APPLE__) && TARGET_OS_OSX
#include "engine_core.h"
#endif

namespace AE::Pack {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace MacGameInternal;

constexpr std::string_view kTemplateDescriptor = "export-template.json";
constexpr std::string_view kTemplateExecutable = "ae_runtime";
constexpr std::string_view kDylibPrefix = "@rpath/";
constexpr std::string_view kFrameworks = "Frameworks";
constexpr std::string_view kPlugins = "Plugins";

void CheckStop(const std::stop_token stop) {
    if (stop.stop_requested()) throw StopRequested{};
}

[[nodiscard]] bool IsRegular(const fs::path& path) {
    return fs::is_regular_file(fs::symlink_status(path));
}

[[nodiscard]] bool OwnDirectory(const fs::path& path) {
    return fs::is_directory(fs::symlink_status(path));
}

[[nodiscard]] Json ReadJson(const fs::path& path, const std::uintmax_t limit = 64U * 1024U) {
    if (!IsRegular(path) || fs::file_size(path) > limit) {
        throw std::runtime_error("Missing or invalid metadata file: " + path.string());
    }
    std::ifstream input(path);
    return Json::parse(input);
}

[[nodiscard]] bool SafeName(const std::string_view name, const std::size_t max = 128) {
    return !name.empty() && name.size() <= max && name != "." && name != ".." &&
           std::all_of(name.begin(), name.end(), [](const char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == '-' || c == '_' || c == '.';
           });
}

[[nodiscard]] std::string LowerAscii(std::string value) {
    for (char& c : value) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return value;
}

[[nodiscard]] bool GoodIdentifier(const std::string_view identifier) {
    if (!SafeName(identifier) || identifier.find('.') == std::string_view::npos ||
        identifier.find('_') != std::string_view::npos) return false;
    std::size_t begin = 0;
    while (begin < identifier.size()) {
        const auto separator = identifier.find('.', begin);
        const auto part = identifier.substr(begin, separator == std::string_view::npos ? separator : separator - begin);
        if (part.empty() || part.front() == '-' || part.back() == '-') return false;
        if (separator == std::string_view::npos) return true;
        begin = separator + 1;
    }
    return false;
}

[[nodiscard]] bool GoodReleaseVersion(const std::string_view version) {
    unsigned pieces = 0;
    std::size_t begin = 0;
    while (begin < version.size()) {
        const auto separator = version.find('.', begin);
        const auto number = version.substr(begin, separator == std::string_view::npos ? separator : separator - begin);
        if (number.empty() || number.size() > 9 ||
            !std::all_of(number.begin(), number.end(), [](const char c) { return c >= '0' && c <= '9'; })) return false;
        ++pieces;
        if (separator == std::string_view::npos) return pieces == 3;
        begin = separator + 1;
    }
    return false;
}

[[nodiscard]] std::string MinimumVersion(const std::uint32_t version) {
    return std::to_string(version >> 16U) + "." + std::to_string((version >> 8U) & 0xffU) +
           "." + std::to_string(version & 0xffU);
}

[[nodiscard]] std::string EscapeXml(const std::string_view value) {
    std::string escaped;
    for (const unsigned char c : value) {
        if (c < 0x20 && c != '\t' && c != '\r' && c != '\n') {
            throw std::runtime_error("The product name or copyright contains an invalid control character.");
        }
        switch (c) {
        case '&': escaped += "&amp;"; break;
        case '<': escaped += "&lt;"; break;
        case '>': escaped += "&gt;"; break;
        case '\'': escaped += "&apos;"; break;
        case '"': escaped += "&quot;"; break;
        default: escaped.push_back(static_cast<char>(c)); break;
        }
    }
    return escaped;
}

void WriteInfoPlist(const fs::path& path, const Platform::EditorProjectPackage& package,
                    const std::string_view identifier, const std::uint32_t minimum) {
    const auto& product = package.productMetadata;
    const auto& title = product.name.empty() ? package.displayName : product.name;
    const auto shortTitle = product.shortName.empty() ? title : product.shortName;
    std::ofstream plist(path, std::ios::binary);
    plist << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
             "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
             "<plist version=\"1.0\"><dict>\n";
    const auto field = [&plist](const std::string_view key, const std::string_view value) {
        plist << "<key>" << key << "</key><string>" << EscapeXml(value) << "</string>\n";
    };
    field("CFBundleInfoDictionaryVersion", "6.0");
    field("CFBundlePackageType", "APPL");
    field("CFBundleExecutable", MacGameExecutable);
    field("CFBundleIdentifier", identifier);
    field("CFBundleName", shortTitle);
    field("CFBundleDisplayName", title);
    field("CFBundleShortVersionString", product.version);
    field("CFBundleVersion", std::to_string(std::max(product.buildNumber, 1U)));
    field("LSMinimumSystemVersion", MinimumVersion(minimum));
    if (!package.applicationSettings.copyrightLine.empty()) {
        field("NSHumanReadableCopyright", package.applicationSettings.copyrightLine);
    }
    plist << "<key>CFBundleSupportedPlatforms</key><array><string>MacOSX</string></array>\n"
             "<key>NSHighResolutionCapable</key><true/>\n"
             "</dict></plist>\n";
    plist.close();
    if (!plist) throw std::runtime_error("Could not write macOS bundle metadata.");
}

void CopyFile(const fs::path& source, const fs::path& destination, const bool executable = false) {
    if (!IsRegular(source)) throw std::runtime_error("Missing regular file: " + source.string());
    fs::create_directories(destination.parent_path());
    fs::copy_file(source, destination);
    using P = fs::perms;
    fs::permissions(destination, P::owner_read | P::owner_write | P::group_read | P::others_read |
        (executable ? P::owner_exec | P::group_exec | P::others_exec : P::none));
}

void RequireResource(const fs::path& path) {
    if (!IsRegular(path)) throw std::runtime_error("Non-regular bundled resource: " + path.string());
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Unreadable bundled resource: " + path.string());
    std::array<unsigned char, 4> magic{};
    input.read(reinterpret_cast<char*>(magic.data()), magic.size());
    if (input.gcount() < static_cast<std::streamsize>(magic.size())) return;
    if (magic == std::array<unsigned char, 4>{0xcf, 0xfa, 0xed, 0xfe} ||
        magic == std::array<unsigned char, 4>{0xce, 0xfa, 0xed, 0xfe} ||
        magic == std::array<unsigned char, 4>{0xfe, 0xed, 0xfa, 0xcf} ||
        magic == std::array<unsigned char, 4>{0xfe, 0xed, 0xfa, 0xce} ||
        magic == std::array<unsigned char, 4>{0xca, 0xfe, 0xba, 0xbe} ||
        magic == std::array<unsigned char, 4>{0xca, 0xfe, 0xba, 0xbf} ||
        magic == std::array<unsigned char, 4>{0xbe, 0xba, 0xfe, 0xca} ||
        magic == std::array<unsigned char, 4>{0xbf, 0xba, 0xfe, 0xca} ||
        magic == std::array<unsigned char, 4>{0x7f, 'E', 'L', 'F'} ||
        (magic[0] == 'M' && magic[1] == 'Z')) {
        throw std::runtime_error("Native code must not be copied as a bundle resource: " + path.string());
    }
}

void CopyResources(const fs::path& source, const fs::path& destination, const std::set<fs::path>& excluded,
                   const std::stop_token stop) {
    if (!OwnDirectory(source)) throw std::runtime_error("Missing resource directory: " + source.string());
    for (const auto& entry : fs::recursive_directory_iterator(source)) {
        CheckStop(stop);
        if (OwnDirectory(entry.path())) continue;
        if (excluded.contains(entry.path())) continue;
        RequireResource(entry.path());
        CopyFile(entry.path(), destination / entry.path().lexically_relative(source));
    }
}

struct Library final {
    fs::path source;
    NativeImage image;
};

using Libraries = std::map<std::string, Library>;

void AddLibrary(Libraries& libraries, const fs::path& source, const Cpu cpu) {
    const auto name = source.filename().string();
    if (!SafeName(name) || source.extension() != ".dylib" || !IsRegular(source)) {
        throw std::runtime_error("Missing plain macOS runtime dylib: " + source.string());
    }
    auto image = ReadNativeImage(source, ImageType::DynamicLibrary);
    if (cpu != image.cpu || !image.installName.starts_with(kDylibPrefix) ||
        image.installName.substr(kDylibPrefix.size()) != name) {
        throw std::runtime_error("Wrong dylib CPU or nonportable install name: " + source.string());
    }
    if (!libraries.emplace(LowerAscii(name), Library{source, std::move(image)}).second) {
        throw std::runtime_error("Two macOS runtime libraries use the same bundle filename: " + name);
    }
}

void CheckDependencies(const NativeImage& image, const Libraries& libraries, const bool runtimeHasFrameworksPath) {
    for (const std::string& dep : image.dependencies) {
        const auto path = fs::path(dep);
        const bool system = dep.starts_with("/usr/lib/") || dep.starts_with("/System/Library/Frameworks/");
        if (system && std::none_of(path.begin(), path.end(), [](const auto& part) { return part == ".." || part == "."; })) {
            continue;
        }
        if (dep.starts_with(kDylibPrefix) && runtimeHasFrameworksPath) {
            const auto name = dep.substr(kDylibPrefix.size());
            const auto bundled = libraries.find(LowerAscii(name));
            if (bundled != libraries.end() && bundled->second.source.filename() == name) continue;
        }
        throw std::runtime_error("Unbundled or nonportable macOS dependency: " + dep);
    }
}

struct PluginSelection final {
    std::set<std::string> enabled;
    std::set<std::string> disabled;
};

[[nodiscard]] PluginSelection ReadPluginSelection(const fs::path& directory) {
    if (fs::symlink_status(directory).type() == fs::file_type::not_found) return {};
    if (!OwnDirectory(directory)) throw std::runtime_error("Invalid project plugin directory.");
    const auto path = directory / "plugins.json";
    if (fs::symlink_status(path).type() == fs::file_type::not_found) return {};
    const auto metadata = ReadJson(path);
    if (!metadata.is_object()) throw std::runtime_error("Invalid runtime plugin selection.");
    const auto read = [&metadata](const char* key) {
        std::set<std::string> result;
        if (!metadata.contains(key)) return result;
        if (!metadata.at(key).is_array()) throw std::runtime_error("Invalid runtime plugin selection.");
        for (const auto& item : metadata.at(key)) {
            const auto id = item.get<std::string>();
            if (!SafeName(id, 64) || LowerAscii(id) != id) throw std::runtime_error("Invalid runtime plugin identifier.");
            result.insert(id);
        }
        return result;
    };
    return {read("enabled"), read("disabled")};
}

void StagePlugins(const fs::path& source, const fs::path& resources, const fs::path& frameworks,
                  const PluginSelection& selection, std::set<std::string>& seen, Libraries& libraries,
                  const Cpu cpu, const std::stop_token stop) {
    if (fs::symlink_status(source).type() == fs::file_type::not_found) return;
    if (!OwnDirectory(source)) throw std::runtime_error("Invalid plugin package directory: " + source.string());
    for (fs::recursive_directory_iterator it(source), end; it != end; ++it) {
        CheckStop(stop);
        if (!OwnDirectory(it->path())) {
            if (it->is_symlink()) throw std::runtime_error("Linked files are not accepted in plugin packages.");
            continue;
        }
        fs::path descriptor;
        for (const auto& entry : fs::directory_iterator(it->path())) {
            if ((entry.path().extension() != ".aplug" && entry.path().extension() != ".plugin")) continue;
            if (!descriptor.empty()) throw std::runtime_error("A native plugin must have exactly one descriptor per folder.");
            descriptor = entry.path();
        }
        if (descriptor.empty()) continue;
        it.disable_recursion_pending();
        const auto metadata = ReadJson(descriptor);
        const auto id = metadata.at("id").get<std::string>();
        if (!SafeName(id, 64) || LowerAscii(id) != id || !seen.insert(id).second) {
            throw std::runtime_error("Invalid or duplicate runtime plugin id: " + id);
        }
        if (metadata.value("editorOnly", false) || selection.disabled.contains(id)) continue;
        const auto supported = metadata.value("platforms", std::vector<std::string>{});
        const auto names = metadata.value("libraries", Json::object());
        const auto native = names.value("macos", std::string{});
        if (native.empty() || (!supported.empty() && std::find(supported.begin(), supported.end(), "macos") == supported.end())) {
            if (selection.enabled.contains(id) || metadata.value("enabledByDefault", true)) {
                throw std::runtime_error("An enabled plugin has no macOS runtime binary: " + id);
            }
            continue;
        }
        if (!SafeName(native)) throw std::runtime_error("Invalid macOS plugin library filename: " + id);
        const auto binary = it->path() / native;
        AddLibrary(libraries, binary, cpu);
        std::set<fs::path> excludes;
        for (const auto& name : names) {
            const auto filename = name.get<std::string>();
            if (!SafeName(filename)) throw std::runtime_error("Invalid plugin library filename: " + id);
            excludes.insert(it->path() / filename);
        }
        const auto plugin = resources / kPlugins / id;
        CopyResources(it->path(), plugin, excludes, stop);
        // PluginManager resolves a plain filename beside its descriptor. Keep the Mach-O in the
        // code directory instead; the only on-disk link here is created by us, inside the bundle.
        fs::create_symlink((frameworks / native).lexically_relative(plugin), plugin / native);
    }
}

#if defined(__APPLE__) && TARGET_OS_OSX
[[nodiscard]] bool HasAncestor(const fs::path& path, const fs::path& possibleAncestor) {
    for (auto current = path; !current.empty(); current = current.parent_path()) {
        if (fs::equivalent(current, possibleAncestor)) return true;
        if (current == current.parent_path()) break;
    }
    return false;
}

struct TemporaryStage final {
    fs::path path;
    ~TemporaryStage() {
        if (!path.empty()) {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    }
};

void Codesign(const std::vector<std::string>& args, const fs::path& path) {
    constexpr char tool[] = "/usr/bin/codesign";
    std::vector<std::string> words;
    words.reserve(args.size() + 2);
    words.emplace_back(tool);
    words.insert(words.end(), args.begin(), args.end());
    words.push_back(path.string());
    std::vector<char*> argv;
    argv.reserve(words.size() + 1);
    for (auto& word : words) argv.push_back(word.data());
    argv.push_back(nullptr);
    pid_t pid{};
    const int spawned = ::posix_spawn(&pid, tool, nullptr, nullptr, argv.data(), environ);
    if (spawned != 0) {
        throw std::system_error(spawned, std::generic_category(), "Unable to start native macOS codesign");
    }
    int status = 0;
    pid_t result;
    do { result = ::waitpid(pid, &status, 0); } while (result == -1 && errno == EINTR);
    if (result < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        throw std::runtime_error("macOS signing or verification failed for " + path.filename().string() + ".");
    }
}
#endif

} // namespace

MacGameInternal::BundleStage MacGameInternal::StageBundle(
    const MacGamePackageOptions& options, const fs::path& stageRoot, const Cpu cpu,
    const std::string_view engineVersion, const std::function<void(std::string_view)>& progress,
    const std::stop_token stop) {
    CheckStop(stop);
    const auto report = [&](const std::string_view message) { if (progress) progress(message); };
    report("Checking macOS runtime template and project metadata");
    const auto project = fs::canonical(options.projectFile);
    const auto root = fs::canonical(options.runtimeTemplateDirectory);
    if (!OwnDirectory(root)) throw std::runtime_error("The macOS game runtime template is missing.");
    const auto marker = ReadJson(root / kTemplateDescriptor);
    const auto expectedArch = cpu == Cpu::Arm64 ? "arm64" : "x86_64";
    if (marker.value("schema", 0) != 1 || marker.value("bootProtocol", 0) != 1 ||
        marker.value("kind", std::string{}) != "afterlight-game-runtime" ||
        marker.value("target", std::string{}) != "macos" || marker.value("architecture", std::string{}) != expectedArch ||
        marker.value("engineVersion", std::string{}) != engineVersion) {
        throw std::runtime_error("The macOS game template does not match this engine build or CPU.");
    }
    const auto runtime = root / kTemplateExecutable;
    if (!IsRegular(runtime)) throw std::runtime_error("The native macOS game runtime is missing.");
    const auto image = ReadNativeImage(runtime, ImageType::Executable);
    if (image.cpu != cpu) throw std::runtime_error("The macOS game runtime belongs to a different CPU.");
    const auto shaders = root / "shaders";
    if (!OwnDirectory(shaders) || !IsRegular(shaders / "basic_3d.glsl")) {
        throw std::runtime_error("The macOS game runtime template is missing its bundled shaders.");
    }

    const auto loaded = Platform::EditorProjectPackageCodec::Load(project);
    if (!loaded.IsAccepted()) throw std::runtime_error(loaded.result.message);
    const auto& package = *loaded.package;
    const auto& ids = package.applicationSettings.applicationIdentifiersByTarget;
    const auto identifier = ids.find("macos");
    if (identifier == ids.end() || !GoodIdentifier(identifier->second)) {
        throw std::runtime_error("Set a macOS application identifier such as com.studio.game in Project Settings.");
    }
    if (!GoodReleaseVersion(package.productMetadata.version)) {
        throw std::runtime_error("Use a three-part numeric version such as 1.0.0 for the macOS app.");
    }
    if (package.applicationSettings.portableUserData) {
        throw std::runtime_error("Disable portable user data before exporting a signed macOS app.");
    }
    const auto manifest = project.filename().u8string();
    if (project.extension() != ".aeproject" || manifest.empty() || manifest.size() > 256 ||
        manifest.find_first_of(u8"/\\\r\n") != std::u8string::npos) {
        throw std::runtime_error("The project filename cannot be used in a standalone launch descriptor.");
    }

    const auto bundle = stageRoot / "Game.app";
    if (!fs::create_directory(bundle)) throw std::runtime_error("Cannot reserve the macOS bundle building directory.");
    const auto contents = bundle / "Contents";
    const auto resources = contents / MacGameResources;
    const auto cookedRoot = resources / MacGameProject;
    const auto frameworks = contents / kFrameworks;
    const auto launcher = contents / "MacOS" / MacGameExecutable;
    fs::create_directories(resources);

    Libraries libraries;
    const auto bundledLibraries = root / kFrameworks;
    if (fs::symlink_status(bundledLibraries).type() != fs::file_type::not_found) {
        if (!OwnDirectory(bundledLibraries)) throw std::runtime_error("Invalid macOS Frameworks template directory.");
        for (const auto& file : fs::directory_iterator(bundledLibraries)) {
            CheckStop(stop);
            AddLibrary(libraries, file.path(), cpu);
        }
    }
    const auto projectPlugins = project.parent_path() / kPlugins;
    const auto selection = ReadPluginSelection(projectPlugins);
    std::set<std::string> seen;
    StagePlugins(root / kPlugins, resources, frameworks, selection, seen, libraries, cpu, stop);
    StagePlugins(projectPlugins, resources, frameworks, selection, seen, libraries, cpu, stop);
    for (const auto& id : selection.enabled) {
        if (!selection.disabled.contains(id) && !seen.contains(id)) {
            throw std::runtime_error("An enabled plugin is absent from the macOS runtime template: " + id);
        }
    }
    CheckDependencies(image, libraries, image.usesBundledFrameworks);
    for (const auto& [name, library] : libraries) {
        CheckDependencies(library.image, libraries, image.usesBundledFrameworks);
    }

    report("Cooking the saved project for macOS");
    CheckStop(stop);
    const auto cooked = CookProjectAssets(project, cookedRoot, CookTarget::MacOS, options.startupSceneOverride, stop);
    CheckStop(stop);
    if (!cooked.success) throw std::runtime_error("macOS cook failed: " + cooked.message);
    const auto cookedProject = cookedRoot / project.filename();
    if (!IsRegular(cookedProject) ||
        ReadJson(cookedRoot / "cooked.json", 16U * 1024U * 1024U).value("target", std::string{}) != "macos") {
        throw std::runtime_error("The staged project is not a macOS cook.");
    }
    auto expectedProject = package;
    if (!options.startupSceneOverride.empty()) expectedProject.startupScenePath = options.startupSceneOverride;
    const auto cookedPackage = Platform::EditorProjectPackageCodec::Load(cookedProject);
    const auto cookedSelection = ReadPluginSelection(cookedRoot / kPlugins);
    if (!cookedPackage.IsAccepted() || *cookedPackage.package != expectedProject ||
        cookedSelection.enabled != selection.enabled || cookedSelection.disabled != selection.disabled) {
        throw std::runtime_error("The project or its plugin selection changed while packaging. Save and try again.");
    }

    report("Assembling the native macOS app bundle");
    CopyFile(runtime, launcher, true);
    CopyResources(shaders, resources / "shaders", {}, stop);
    BundleStage result{bundle, {}};
    auto minimum = image.minimumSystemVersion;
    for (const auto& [name, library] : libraries) {
        CheckStop(stop);
        const auto destination = frameworks / library.source.filename();
        CopyFile(library.source, destination, true);
        result.dylibs.push_back(destination);
        minimum = std::max(minimum, library.image.minimumSystemVersion);
    }
    {
        std::ofstream boot(resources / DesktopGameBootFile, std::ios::binary);
        boot.write(reinterpret_cast<const char*>(manifest.data()), static_cast<std::streamsize>(manifest.size()));
        boot.close();
        if (!boot) throw std::runtime_error("Cannot write the macOS launch descriptor.");
    }
    WriteInfoPlist(contents / "Info.plist", package, identifier->second, minimum);
    return result;
}

DesktopGamePackageResult PackageMacGame(const MacGamePackageOptions& options,
                                       const std::function<void(std::string_view)>& progress,
                                       const std::stop_token stop) {
#if defined(__APPLE__) && TARGET_OS_OSX
    try {
        CheckStop(stop);
        if (options.projectFile.empty() || options.runtimeTemplateDirectory.empty() || options.outputBundle.empty()) {
            throw std::runtime_error("Choose a saved project, native macOS runtime template and new .app output.");
        }
        const auto requested = fs::absolute(options.outputBundle).lexically_normal();
        if (requested.extension() != ".app" || !fs::is_directory(requested.parent_path())) {
            throw std::runtime_error("Choose a new .app path in an existing output folder.");
        }
        const auto outputParent = fs::canonical(requested.parent_path());
        const auto output = outputParent / requested.filename();
        if (fs::symlink_status(output).type() != fs::file_type::not_found) {
            throw std::runtime_error("The destination already exists. Choose a new .app.");
        }
        const auto templateRoot = fs::canonical(options.runtimeTemplateDirectory);
        const auto projectRoot = fs::canonical(options.projectFile).parent_path();
        if (HasAncestor(outputParent, projectRoot) || HasAncestor(outputParent, templateRoot)) {
            throw std::runtime_error("Export outside the source project and engine runtime template.");
        }
        if (::access("/usr/bin/codesign", X_OK) != 0) {
            throw std::runtime_error("Native macOS codesign is required for local .app testing.");
        }
        auto name = (outputParent / ".afterlight-macos-XXXXXX").string();
        TemporaryStage temporary;
        if (::mkdtemp(name.data()) == nullptr) throw std::runtime_error("Cannot create a private macOS package staging folder.");
        temporary.path = name;
#if defined(__aarch64__) || defined(__arm64__)
        constexpr auto cpu = Cpu::Arm64;
#elif defined(__x86_64__)
        constexpr auto cpu = Cpu::X86_64;
#else
        throw std::runtime_error("No supported native macOS architecture.");
#endif
        const auto staged = StageBundle(options, temporary.path, cpu, Core::EngineCore::GetEngineVersion().ToString(),
                                        progress, stop);
        if (progress) progress("Signing and verifying the local macOS app");
        const std::vector<std::string> sign{"--force", "--sign", "-", "--timestamp=none"};
        for (const auto& library : staged.dylibs) {
            CheckStop(stop);
            Codesign(sign, library);
        }
        CheckStop(stop);
        Codesign(sign, staged.bundle);
        CheckStop(stop);
        Codesign({"--verify", "--deep", "--strict"}, staged.bundle);
        if (progress) progress("Publishing the signed development app");
        CheckStop(stop);
        if (::renamex_np(staged.bundle.c_str(), output.c_str(), RENAME_EXCL) != 0) {
            throw std::system_error(errno, std::generic_category(), "Cannot publish the app (the destination must be new)");
        }
        return {DesktopGamePackageCode::Success, "Local macOS app ready (ad-hoc signed; not for distribution).", output};
    } catch (const StopRequested&) {
        return {DesktopGamePackageCode::Cancelled, "Packaging cancelled. No output was replaced.", {}};
    } catch (const std::exception& error) {
        return {DesktopGamePackageCode::Failed, error.what(), {}};
    }
#else
    static_cast<void>(options);
    static_cast<void>(progress);
    if (stop.stop_requested()) return {DesktopGamePackageCode::Cancelled, "Packaging cancelled.", {}};
    return {DesktopGamePackageCode::Failed, "macOS app completion requires a native Mac and a verified macOS runtime template.", {}};
#endif
}

} // namespace AE::Pack
