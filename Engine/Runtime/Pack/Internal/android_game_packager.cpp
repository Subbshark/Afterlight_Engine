// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "android_game_packager.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif (defined(__linux__) && !defined(__ANDROID__)) || defined(__APPLE__)
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#else
#include <stdio.h>
#endif
extern char** environ;
#endif

#include "asset_cooker.h"
#include "editor_project_package.h"
#include "engine_core.h"

namespace AE::Pack {
namespace {
namespace fs = std::filesystem;
constexpr std::string_view kApkFile = "Game-arm64-v8a.apk";
constexpr std::string_view kBundleFile = "Game-arm64-v8a.aab";
struct Stopped {};

std::string Utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

fs::path Env(const char* name) {
#if defined(_WIN32)
    const std::string key(name);
    const std::wstring wide(key.begin(), key.end());
    if (const auto* value = _wgetenv(wide.c_str())) return value;
#else
    if (const auto* value = std::getenv(name)) return value;
#endif
    return {};
}

bool IsDesktopHost() {
#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__)) || defined(__APPLE__)
    return true;
#else
    return false;
#endif
}

fs::path Executable(std::string_view name, const fs::path& preferred = {}) {
#if defined(_WIN32)
    constexpr char delimiter = ';';
    auto filename = std::string(name) + ".exe";
#else
    constexpr char delimiter = ':';
    auto filename = std::string(name);
#endif
    const auto usable = [](const fs::path& path) {
        std::error_code error;
        return fs::is_regular_file(path, error)
#if !defined(_WIN32) && !defined(__ANDROID__)
            && ::access(path.c_str(), X_OK) == 0
#endif
            ;
    };
    if (!preferred.empty() && usable(preferred / filename)) return fs::absolute(preferred / filename);
    std::istringstream paths(Utf8(Env("PATH")));
    for (std::string part; std::getline(paths, part, delimiter);) {
        if (part.empty()) continue;
        const auto candidate = fs::path(std::u8string(part.begin(), part.end())) / filename;
        if (candidate.is_absolute() && usable(candidate)) return candidate;
    }
    return {};
}

std::string EngineVersion() {
    const auto version = Core::EngineCore::GetEngineVersion();
    return std::to_string(version.major) + "." + std::to_string(version.minor) + "." +
        std::to_string(version.patch) + "." + std::to_string(version.build);
}

struct Tools { fs::path python, sdk, java, keytool, key, bundletool; };

Tools Validate(const fs::path& root, const AndroidGameFormat format) {
    const bool bundle = format == AndroidGameFormat::AppBundle;
    if (!IsDesktopHost()) throw std::runtime_error("Android export requires a desktop editor.");
    if (root.empty() || !fs::is_directory(root)) throw std::runtime_error("Install the Android ARM64 export template.");
    std::ifstream signature(root / "template.marker", std::ios::binary);
    std::string marker;
    std::getline(signature, marker);
    if (!marker.empty() && marker.back() == '\r') marker.pop_back();
    if (marker != "afterlight.android.arm64.v1 " + EngineVersion()) {
        throw std::runtime_error("Install the matching Android ARM64 template for this engine version.");
    }
    if (bundle) {
        std::ifstream capability(root / "bundle-export.marker", std::ios::binary);
        std::getline(capability, marker);
        if (!marker.empty() && marker.back() == '\r') marker.pop_back();
        if (marker != "afterlight.android.aab.v1") {
            throw std::runtime_error("Install an updated Android template that supports App Bundles.");
        }
    }
    for (const auto* filename : {"export_apk.py", "android_apk_payload.py", "AndroidManifest.xml", "classes.dex",
                                 "resources.zip", "runtime.sha256", "assets/shaders/basic_3d.glsl"}) {
        if (!fs::is_regular_file(root / filename)) throw std::runtime_error("Android export template is incomplete.");
    }
    std::ifstream runtime(root / "libae_android.so", std::ios::binary);
    std::array<unsigned char, 20> header{};
    if (!runtime.read(reinterpret_cast<char*>(header.data()), header.size()) ||
        header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' || header[3] != 'F' ||
        header[4] != 2 || header[5] != 1 || header[16] != 3 || header[17] != 0 ||
        header[18] != 183 || header[19] != 0) {
        throw std::runtime_error("Android template must include an ARM64 shared runtime.");
    }
    auto sdk = Env("ANDROID_HOME");
    if (sdk.empty()) sdk = Env("ANDROID_SDK_ROOT");
    const auto buildTools = sdk / "build-tools" / (bundle ? "36.0.0" : "35.0.0");
#if defined(_WIN32)
    constexpr auto aapt2 = "aapt2.exe";
    constexpr auto zipalign = "zipalign.exe";
#else
    constexpr auto aapt2 = "aapt2";
    constexpr auto zipalign = "zipalign";
#endif
    if (sdk.empty() || !fs::is_regular_file(buildTools / aapt2) ||
        !fs::is_regular_file(sdk / (bundle ? "platforms/android-36/android.jar" : "platforms/android-35/android.jar")) ||
        (!bundle && (!fs::is_regular_file(buildTools / zipalign) ||
                     !fs::is_regular_file(buildTools / "lib/apksigner.jar")))) {
        throw std::runtime_error(bundle
            ? "Set ANDROID_HOME to an SDK with Android 36 and Build Tools 36.0.0."
            : "Set ANDROID_HOME to an SDK with Android 35 and Build Tools 35.0.0.");
    }
    auto python = Executable("python3");
#if defined(_WIN32)
    // Use the installed interpreter, not the Microsoft Store app execution alias.
    if (python.empty() || python.parent_path().filename() == "WindowsApps") python = Executable("python");
    if (python.parent_path().filename() == "WindowsApps") python.clear();
#endif
    if (python.empty()) throw std::runtime_error("Install Python 3.10+ and add it to PATH.");
    const auto javaHome = Env("JAVA_HOME");
    const auto jdk = javaHome.empty() ? fs::path{} : javaHome / "bin";
    auto java = Executable("java", jdk);
    if (java.empty()) throw std::runtime_error("Install a Java 17+ JDK and set JAVA_HOME.");
    if (bundle) {
        const auto jar = Env("AFTERLIGHT_BUNDLETOOL_JAR");
        if (!jar.is_absolute() || !fs::is_regular_file(jar) || jar.extension() != ".jar") {
            throw std::runtime_error("Set AFTERLIGHT_BUNDLETOOL_JAR to the full path of the Google bundletool JAR.");
        }
        return {std::move(python), fs::absolute(sdk), std::move(java), {}, {}, jar};
    }
    auto keytool = Executable("keytool", jdk);
    if (keytool.empty()) throw std::runtime_error("Install a Java 17+ JDK and set JAVA_HOME.");
    auto userConfig = Env("ANDROID_USER_HOME");
    if (userConfig.empty()) {
#if defined(_WIN32)
        userConfig = Env("USERPROFILE");
#else
        userConfig = Env("HOME");
#endif
        if (userConfig.empty()) throw std::runtime_error("Android export needs a home folder for its local test key.");
        userConfig /= ".android";
    }
    return {std::move(python), fs::absolute(sdk), std::move(java), std::move(keytool),
            fs::absolute(userConfig) / "afterlight-test.keystore", {}};
}

bool Local(const fs::path& path) {
    return !path.empty() && !path.has_root_path() &&
        std::none_of(path.begin(), path.end(), [](const auto& part) { return part == ".."; });
}

void CheckStop(std::stop_token stop) {
    if (stop.stop_requested()) throw Stopped{};
}

struct Staging {
    fs::path path;
    ~Staging() { if (!path.empty()) { std::error_code ignored; fs::remove_all(path, ignored); } }
};

void Publish(const fs::path& source, const fs::path& output) {
#if defined(_WIN32)
    if (MoveFileExW(source.c_str(), output.c_str(), 0)) return;
    const auto code = GetLastError();
    throw std::system_error(static_cast<int>(code), std::system_category(), "Cannot publish Android APK");
#elif defined(__linux__) && !defined(__ANDROID__) && defined(SYS_renameat2)
    if (::syscall(SYS_renameat2, AT_FDCWD, source.c_str(), AT_FDCWD, output.c_str(), 1U) == 0) return;
    throw std::system_error(errno, std::generic_category(), "Cannot publish Android APK");
#elif defined(__APPLE__)
    if (::renameatx_np(AT_FDCWD, source.c_str(), AT_FDCWD, output.c_str(), RENAME_EXCL) == 0) return;
    throw std::system_error(errno, std::generic_category(), "Cannot publish Android APK");
#else
    throw std::runtime_error("Safe package publication is not available on this host.");
#endif
}

#if defined(_WIN32)
std::wstring Quote(const std::wstring& argument) {
    std::wstring result = L"\"";
    std::size_t slash = 0;
    for (const auto c : argument) {
        if (c == L'\\') { ++slash; continue; }
        result.append(slash * (c == L'"' ? 2U : 1U), L'\\');
        if (c == L'"') result.push_back(L'\\');
        result.push_back(c);
        slash = 0;
    }
    result.append(slash * 2, L'\\');
    result.push_back(L'"');
    return result;
}
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
};
#endif

bool RunWorker(const fs::path& python, std::vector<fs::path> args, const std::stop_token stop) {
    CheckStop(stop);
    const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(30);
#if defined(_WIN32)
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.value || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        throw std::runtime_error("Cannot create isolated Android export process.");
    }
    std::wstring line = Quote(python.wstring());
    for (const auto& arg : args) line += L" " + Quote(arg.wstring());
    STARTUPINFOW startup{}; startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(python.c_str(), line.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &startup, &info)) {
        throw std::runtime_error("Cannot start Python for Android export.");
    }
    Handle child{info.hProcess}, thread{info.hThread};
    if (!AssignProcessToJobObject(job.value, child.value) || ResumeThread(thread.value) == DWORD(-1)) {
        TerminateProcess(child.value, 1);
        WaitForSingleObject(child.value, INFINITE);
        throw std::runtime_error("Cannot supervise Android export process.");
    }
    while (true) {
        const auto wait = WaitForSingleObject(child.value, 50);
        if (wait == WAIT_OBJECT_0) break;
        if (wait != WAIT_TIMEOUT || stop.stop_requested() || std::chrono::steady_clock::now() >= end) {
            TerminateJobObject(job.value, 1);
            WaitForSingleObject(child.value, INFINITE);
            CheckStop(stop);
            throw std::runtime_error("Android export did not finish.");
        }
    }
    DWORD status = 1;
    return GetExitCodeProcess(child.value, &status) && status == 0;
#elif (defined(__linux__) && !defined(__ANDROID__)) || defined(__APPLE__)
    std::vector<std::string> argvStrings{python.string()};
    for (const auto& arg : args) argvStrings.push_back(arg.string());
    std::vector<char*> argv;
    for (auto& arg : argvStrings) argv.push_back(arg.data());
    argv.push_back(nullptr);
    posix_spawnattr_t attr;
    if (posix_spawnattr_init(&attr) != 0) throw std::runtime_error("Cannot configure Android export process.");
    pid_t pid = 0;
    const auto spawned = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP) == 0 &&
        posix_spawnattr_setpgroup(&attr, 0) == 0 &&
        posix_spawn(&pid, python.c_str(), nullptr, &attr, argv.data(), environ) == 0;
    posix_spawnattr_destroy(&attr);
    if (!spawned) throw std::runtime_error("Cannot start Python for Android export.");
    for (;;) {
        int status = 0;
        const auto waited = waitpid(pid, &status, WNOHANG);
        if (waited == pid) return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        if (waited < 0 && errno != EINTR) throw std::runtime_error("Cannot wait for Android export.");
        if (stop.stop_requested() || std::chrono::steady_clock::now() >= end) {
            kill(-pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            CheckStop(stop);
            throw std::runtime_error("Android export timed out.");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
#else
    (void)python; (void)args; (void)end;
    throw std::runtime_error("Android APK export requires a desktop editor.");
#endif
}

std::string DefaultApplicationId(std::string_view id) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : id) { hash ^= c; hash *= 1099511628211ULL; }
    std::ostringstream name;
    name << "com.afterlight.game.p" << std::hex << std::setfill('0') << std::setw(16) << hash;
    return name.str();
}

bool ValidId(std::string_view id) {
    if (id.empty() || id.size() > 128 || id == "com.afterlight.runtime" || id == "com.afterlight.hub") return false;
    bool start = true, dotted = false;
    for (const char c : id) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (c == '.' && !start) { start = dotted = true; }
        else if (letter || (!start && ((c >= '0' && c <= '9') || c == '_'))) start = false;
        else return false;
    }
    return dotted && !start;
}
} // namespace

bool IsAndroidGameExportAvailable(const fs::path& templateDirectory, std::string& reason,
                                  const AndroidGameFormat format) {
    try { (void)Validate(templateDirectory, format); reason.clear(); return true; }
    catch (const std::exception& error) { reason = error.what(); return false; }
}

AndroidGamePackageResult PackageAndroidGame(const AndroidGamePackageOptions& options,
    const std::function<void(std::string_view)>& progress, std::stop_token stop) {
    try {
        CheckStop(stop);
        const auto report = [&progress](std::string_view message) { if (progress) progress(message); };
        report("Checking Android ARM64 template and SDK");
        const bool bundle = options.format == AndroidGameFormat::AppBundle;
        const auto artifact = bundle ? kBundleFile : kApkFile;
        const auto tools = Validate(options.templateDirectory, options.format);
        const auto templ = fs::canonical(options.templateDirectory);
        const auto project = fs::canonical(options.projectFile);
        const auto input = Platform::EditorProjectPackageCodec::Load(project);
        if (!input.IsAccepted()) throw std::runtime_error(input.result.message);
        const auto requested = fs::absolute(options.outputDirectory).lexically_normal();
        if (requested.filename().empty() || !fs::is_directory(requested.parent_path())) {
            throw std::runtime_error("Choose an existing parent folder and a new game folder.");
        }
        const auto output = fs::canonical(requested.parent_path()) / requested.filename();
        if (fs::symlink_status(output).type() != fs::file_type::not_found) {
            throw std::runtime_error("An export folder already exists here. Choose a new folder.");
        }
        if (Local(output.lexically_relative(project.parent_path())) || Local(output.lexically_relative(templ))) {
            throw std::runtime_error("Export outside the source project and Android template folders.");
        }
        const auto configured = input.package->applicationSettings.applicationIdentifiersByTarget.find("android");
        auto appId = options.applicationIdentifier;
        if (appId.empty() && configured != input.package->applicationSettings.applicationIdentifiersByTarget.end()) {
            appId = configured->second;
        }
        if (appId.empty() && bundle) throw std::runtime_error("Set an explicit Android application ID before exporting an App Bundle.");
        if (appId.empty()) appId = DefaultApplicationId(input.package->projectId);
        if (!ValidId(appId)) throw std::runtime_error("Choose a valid Android application ID, not the engine or Hub ID.");

        Staging staging;
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned retry = 0; retry < 32; ++retry) {
            const auto candidate = output.parent_path() /
                (".afterlight-android-" + std::to_string(nonce) + "-" + std::to_string(retry));
            if (fs::create_directory(candidate)) { staging.path = candidate; break; }
        }
        if (staging.path.empty()) throw std::runtime_error("Cannot reserve a package staging directory.");
        report("Cooking the saved project for Android");
        const auto cooked = staging.path / "cooked";
        const auto cook = CookProjectAssets(project, cooked, CookTarget::Android, options.startupSceneOverride, stop);
        CheckStop(stop);
        if (!cook.success) throw std::runtime_error("Cook failed: " + cook.message);
        report(bundle ? "Building and validating the unsigned App Bundle"
                      : "Building, aligning and verifying the signed test APK");
        const auto final = staging.path / "final";
        fs::create_directory(final);
        const auto status = staging.path / "failure.txt";
        std::vector<fs::path> args{"-B", "-I", templ / "export_apk.py", "--template", templ,
                                  "--sdk", tools.sdk, "--java", tools.java, "--project", cooked / project.filename(),
                                  "--app-id", fs::path(appId), "--output", final / artifact, "--error-log", status};
        if (bundle) args.insert(args.end(), {"--format", "aab", "--bundletool", tools.bundletool});
        else args.insert(args.end(), {"--keytool", tools.keytool, "--key", tools.key});
        if (!RunWorker(tools.python, std::move(args), stop)) {
            std::ifstream log(status, std::ios::binary);
            std::string details(4096, '\0');
            log.read(details.data(), static_cast<std::streamsize>(details.size()));
            details.resize(static_cast<std::size_t>(log.gcount()));
            throw std::runtime_error(details.empty() ? "Android export tool failed." : details);
        }
        CheckStop(stop);
        if (!fs::is_regular_file(final / artifact) || fs::file_size(final / artifact) == 0) {
            throw std::runtime_error("Android export tool did not produce a game package.");
        }
        Publish(final, output);
        return {DesktopGamePackageCode::Success,
                bundle ? "Android App Bundle ready. Unsigned; an upload signature is required."
                       : "Android ARM64 test APK ready. Not signed for Google Play.",
                output / artifact, std::move(appId)};
    } catch (const Stopped&) {
        return {DesktopGamePackageCode::Cancelled, "Android export cancelled.", {}, {}};
    } catch (const std::exception& error) {
        return {DesktopGamePackageCode::Failed, error.what(), {}, {}};
    }
}
} // namespace AE::Pack
