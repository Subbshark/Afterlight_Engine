// Copyright (c) 2026 Westward Studio. All Rights Reserved.

// The AfterlightEngine editor as an Android shared library. Afterlight Hub loads it from an installed engine
// package and calls AeEditorRun on the Hub's own activity; the editor takes over the activity's
// callbacks while it runs and gives them back by returning.

#include <android/log.h>
#include <android/thermal.h>
#include <dlfcn.h>
#include <chrono>
#include <thread>
#include <android_native_app_glue.h>

#include <array>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <optional>

#include "android_host.h"
#include "android_glfw.h"
#include "android_motion_event.h"
#include "android_touch_router.h"
#include "engine_core.h"
#include "primary_touch_pointer.h"
#include "editor.h"
#include "editor_main.h"
#include "editor_frame_pacing.h"
#include "prism/Application.h"
#include "ae_android_editor_abi.h"

namespace {

inline constexpr const char* kEditorRenderedMarker = "AE_EDITOR_RENDERED";
/// Folders of the engine package beside the editor library (Engine/Build/package_engine.py).
inline constexpr std::string_view kPrismAssetsDirectoryName = "prism_assets";
inline constexpr std::string_view kShadersDirectory = "shaders";
inline constexpr std::string_view kShaderCacheDirectory = "shader_cache";
/// Process exit code when the editor cannot start on this activity.
inline constexpr int kEditorStartFailedExitCode = 1;

// The thermal service is optional on API 28/29. Resolve all three functions
// together and keep the manager alive only while the Hub is hosting the editor.
class EditorThermalMonitor final {
public:
    EditorThermalMonitor() {
        if (!library) return;
        auto acquire = reinterpret_cast<AThermalManager* (*)()>(dlsym(library, "AThermal_acquireManager"));
        status = reinterpret_cast<AThermalStatus (*)(AThermalManager*)>(dlsym(library, "AThermal_getCurrentThermalStatus"));
        release = reinterpret_cast<void (*)(AThermalManager*)>(dlsym(library, "AThermal_releaseManager"));
        if (acquire && status && release) manager = acquire();
    }
    EditorThermalMonitor(const EditorThermalMonitor&) = delete;
    EditorThermalMonitor& operator=(const EditorThermalMonitor&) = delete;
    ~EditorThermalMonitor() {
        if (manager) release(manager);
        if (library) dlclose(library);
    }

    void Pace(bool editing) {
        if (!manager) return;
        const auto now = Clock::now();
        if (now >= nextPoll) {
            thermal = status(manager);
            nextPoll = now + std::chrono::seconds(2);
        }
        const auto deadline = pacing.NextFrame(now, editing, thermal);
        if (deadline > now) std::this_thread::sleep_until(deadline);
    }

private:
    using Clock = std::chrono::steady_clock;
    void* library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    AThermalManager* manager = nullptr;
    AThermalStatus (*status)(AThermalManager*) = nullptr;
    void (*release)(AThermalManager*) = nullptr;
    AThermalStatus thermal = ATHERMAL_STATUS_NONE;
    Clock::time_point nextPoll{};
    AE::Editor::EditorThermalPacing pacing;
};

} // namespace

/// Reports the Android editor host ABI version implemented by this library (contracts/v2).
extern "C" __attribute__((visibility("default"))) std::uint32_t AeEditorAbiVersion(void) {
    return AE_ANDROID_EDITOR_ABI_VERSION;
}

/// The editor's entry point on Android (engine_install.h, kEditorAndroidEntryPoint): runs the
/// editor on `app`'s activity with the given command line and returns its exit code.
extern "C" __attribute__((visibility("default"))) int AeEditorRun(android_app* const app, const int argc,
                                                                      char** const argv) {
    if (app == nullptr || argc < 1 || argv == nullptr) {
        return kEditorStartFailedExitCode;
    }
    struct AppCallbackRestore final {
        android_app* app = nullptr;
        void* userData = nullptr;
        void (*onAppCmd)(android_app*, int32_t) = nullptr;
        int32_t (*onInputEvent)(android_app*, AInputEvent*) = nullptr;
        explicit AppCallbackRestore(android_app* target) noexcept
            : app(target),
              userData(target->userData),
              onAppCmd(target->onAppCmd),
              onInputEvent(target->onInputEvent) {}
        ~AppCallbackRestore() {
            app->userData = userData;
            app->onAppCmd = onAppCmd;
            app->onInputEvent = onInputEvent;
        }
    } restoreAppCallbacks{app};
    AE::AndroidHost::ActivityState activity;
    AE::AndroidHost::Attach(activity, app);
    // Back closes the editor's menus and dialogs (Escape); leaving the editor is its own command.
    activity.backIsEscape = true;
    if (!AE::AndroidHost::WaitForWindow(activity)) {
        return kEditorStartFailedExitCode;
    }
    const std::filesystem::path package = std::filesystem::path(argv[0]).parent_path();
    const std::filesystem::path dataRoot(app->activity->internalDataPath);
    AE::App::EditorPlatform platform;
    platform.nativeSurface = app->window;
    platform.prismAssetsDirectory = package / kPrismAssetsDirectoryName;
    platform.shaderDirectory = package / kShadersDirectory;
    platform.shaderCacheDirectory = dataRoot / kShaderCacheDirectory;
    platform.logDirectory = dataRoot;
    platform.safeArea = [&activity]() -> std::array<float, 4> {
        const float scale = prism::Application::exists() ? prism::Application::get().dpiScale() : 1.0F;
        const float invScale = scale > 0.0F ? (1.0F / scale) : 1.0F;
        const AE::Window::AndroidSafeArea& area = activity.safeArea;
        return {static_cast<float>(area.left) * invScale, static_cast<float>(area.top) * invScale,
                static_cast<float>(area.right) * invScale, static_cast<float>(area.imeBottom) * invScale};
    };
    struct PlayInput {
        AE::Input::AndroidTouchRouter router;
        AE::Input::PrimaryTouchPointer pointer;
    };
    std::optional<PlayInput> playInput;
    const AE::Input::IMobileInputSystem* playSink = nullptr;
    EditorThermalMonitor monitor;
    using Mode = AE::App::EditorPlatform::FrameMode;
    platform.beforeFrame = [&activity, &playInput, &playSink, &monitor](AE::Core::EngineCore& core, Mode mode) {
        monitor.Pace(mode != Mode::Realtime);
        auto& services = core.GetServices();
        auto& sink = services.GetMobileInputSystem();
        auto& gestures = services.GetMobileGestureSystem();
        if (!playInput || playSink != &sink) {
            playInput.emplace(PlayInput{AE::Input::AndroidTouchRouter(sink), {}});
            playSink = &sink;
        }
        PlayInput& input = *playInput;
        // This callback only lives during event pumping, while the current engine is alive.
        activity.playTouchEvent = [&input, &gestures](const AInputEvent* event) {
            if (event) AE::Input::RouteAndroidMotionEvent(input.router, event, &gestures, &input.pointer);
            else {
                AE::Input::CancelAndroidInput(input.router, gestures);
                input.pointer.Cancel();
            }
        };
        if (!AE::Window::AndroidGlfwPlayTouchActive() && activity.playTouchOwned) activity.playTouchEvent(nullptr);
        const bool running = AE::AndroidHost::BeforeFrame(activity, core, kEditorRenderedMarker,
            mode == Mode::IdleEligible ? AE::Editor::kEditorIdleWaitMs : 0);
        activity.playTouchEvent = {};
        core.SetUiTouchFrame(AE::Window::AndroidGlfwPlayTouchActive() ? input.pointer.NextFrame() : std::nullopt);
        return running;
    };
    __android_log_print(ANDROID_LOG_INFO, AE::AndroidHost::kLogTag, "AE_EDITOR_STARTED");
    // Import opens Android's own file manager directly (multi-select files and whole folders).
    static const std::vector<std::string> kImportExtensions{
        ".fbx", ".gltf", ".glb", ".obj", ".asset", ".aentity", ".aent", ".apfb", ".aeprefab", ".arig", ".acast", ".astd", ".aorm",
        ".ashd", ".acpp", ".amodel", ".atext", ".audio", ".alib", ".amcast", ".amlib", ".afx", ".awg", ".abp", ".albp", ".alevel", ".afont", ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".hdr", ".wav", ".ogg", ".mp3", ".flac", ".ttf", ".otf",
        ".glsl", ".vert", ".frag", ".comp"};
    AE::Editor::SetSystemImportFilesPicker(
        [&activity](std::function<void(const std::vector<std::filesystem::path>&)> onPicked) {
            return AE::AndroidHost::StartMultiFilePick(
                activity, kImportExtensions, std::move(onPicked), [](const std::string& reason) {
                    __android_log_print(ANDROID_LOG_WARN, AE::AndroidHost::kLogTag, "AE_IMPORT_PICK %s",
                                        reason.c_str());
                });
        });
    AE::Editor::SetSystemImportFolderPicker(
        [&activity](std::function<void(const std::vector<std::filesystem::path>&)> onPicked) {
            return AE::AndroidHost::StartFolderPick(
                activity, std::move(onPicked), [](const std::string& reason) {
                    __android_log_print(ANDROID_LOG_WARN, AE::AndroidHost::kLogTag, "AE_IMPORT_FOLDER_PICK %s",
                                        reason.c_str());
                });
        });
    int exitCode = kEditorStartFailedExitCode;
    try {
        exitCode = AE::App::RunEditor(argc, argv, platform);
    } catch (const std::exception& error) {
        __android_log_print(ANDROID_LOG_ERROR, AE::AndroidHost::kLogTag, "AE_EDITOR_FAILED %s", error.what());
    }
    AE::Editor::SetSystemImportFilesPicker({});
    AE::Editor::SetSystemImportFolderPicker({});
    AE::Editor::SetSystemImportPicker({});
    activity.pendingPick = nullptr;
    activity.pendingPickError = nullptr;
    activity.pendingMultiPick = nullptr;
    activity.pendingMultiPickError = nullptr;
    AE::AndroidHost::DetachEngine(activity);
    __android_log_print(ANDROID_LOG_INFO, AE::AndroidHost::kLogTag, "AE_EDITOR_STOPPED %d", exitCode);
    return exitCode;
}

/// Every Android library AEBT links carries the activity glue, which calls android_main. The editor
/// library never starts an activity of its own: opened directly, it says where it belongs and closes.
extern "C" void android_main(android_app* const app) {
    __android_log_print(ANDROID_LOG_ERROR, AE::AndroidHost::kLogTag,
                        "AE_EDITOR_FAILED the editor library runs inside Afterlight Hub, not on its own");
    ANativeActivity_finish(app->activity);
    AE::AndroidHost::DrainUntilDestroyed(app);
}
