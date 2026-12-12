// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "ae_renderdiagnostics.h"
#include "ae_windows.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <string>

#if defined(AE_TEST_WINDOWS_DLL)
#include <bit>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
extern "C" const AePluginDescriptor* AeNativePluginEntry();
#endif
namespace {

std::map<AeWidget, std::string> text;
AeWidget nextWidget = 0;
void (*menu)(void*) = nullptr;
void* menuUser = nullptr;
AeUiCallback click = nullptr;
void* clickUser = nullptr;
AeUiCallback change = nullptr;
void* changeUser = nullptr;
void (*onFrame)(void*) = nullptr;
void* frameUser = nullptr;
std::uint64_t now = 1;
int reads = 0;
void (*closeRequested)(void*) = nullptr;
void* closeUser = nullptr;
int created = 0;
int focused = 0;
int closed = 0;
int valueWrites = 0;
std::uint64_t renderNs = 2'345'678U;
enum class InputMode { Normal, NoFrame, NoViewport, MissingService, LegacySnapshot };
InputMode mode = InputMode::Normal;

bool Has(const char* value) {
    return std::any_of(text.begin(), text.end(), [&](const auto& row) { return row.second == value; });
}

AeResult Read(const AeHost*, AeLevelRenderSnapshot* out) {
    assert(out->structSize == sizeof(*out));
    ++reads;
    if (mode == InputMode::NoViewport) {
        return AE_ERR_NOT_FOUND;
    }
    std::strcpy(out->requestedBackend, "Vulkan");
    std::strcpy(out->activeBackend, "OpenGL");
    std::strcpy(out->requestedProfile, "Forward+");
    std::strcpy(out->effectiveProfile, "Compatibility");
    std::strcpy(out->profileFallbackReason, "Missing required GPU support");
    out->hasFrame = mode == InputMode::NoFrame ? 0U : 1U;
    out->width = 640;
    out->height = 480;
    out->cpuRenderNs = renderNs;
    if (mode == InputMode::LegacySnapshot) {
        out->structSize = offsetof(AeLevelRenderSnapshot, cpuRenderNs);
    }
    return AE_OK;
}

const void* GetService(const AeHost*, const char* id) {
    static const auto ui = [] {
        AeUiService s{};
        s.header = {sizeof(s), 3U};
        s.create = [](const AeHost*, AeWidgetKind) { return ++nextWidget; };
        s.release = [](const AeHost*, AeWidget) {};
        s.add = [](const AeHost*, AeWidget, AeWidget, const AeSlot*) -> AeResult { return AE_OK; };
        s.setText = [](const AeHost*, AeWidget widget, AeTextProp prop, const char* value) -> AeResult {
            if (prop == AE_TEXT_VALUE) {
                text[widget] = value;
                ++valueWrites;
            }
            return AE_OK;
        };
        s.setNumber = [](const AeHost*, AeWidget, AeNumberProp, double) -> AeResult { return AE_OK; };
        s.setCallback = [](const AeHost*, AeWidget, AeEventKind kind, AeUiCallback cb, void* user) -> AeResult {
            if (kind == AE_EVENT_CLICK) {
                click = cb;
                clickUser = user;
            }
            if (kind == AE_EVENT_CHANGED) {
                change = cb;
                changeUser = user;
            }
            return AE_OK;
        };
        s.addDestroyHandler = [](const AeHost*, AeWidget, void (*)(void*), void*) -> AeResult { return AE_OK; };
        return s;
    }();
    static const auto windows = [] {
        AeWindowsService s{};
        s.header = {sizeof(s), 1U};
        s.createWindow = [](const AeHost*, const AeWindowDesc* desc) -> AeWindow {
            assert(std::string(desc->title) == "Render Debug Panel" && desc->body != 0);
            onFrame = desc->onFrame;
            frameUser = desc->user;
            closeRequested = desc->onCloseRequested;
            closeUser = desc->user;
            return ++created;
        };
        s.closeWindow = [](const AeHost*, AeWindow) -> AeResult { ++closed; return AE_OK; };
        s.focusWindow = [](const AeHost*, AeWindow) -> AeResult { ++focused; return AE_OK; };
        s.addMenuItem = [](const AeHost*, const char* path, const char*, const char*, void (*fn)(void*), void* user) -> AeResult {
            assert(std::string(path) == "Window/Render Debug");
            menu = fn;
            menuUser = user;
            return AE_OK;
        };
        return s;
    }();
    static const AeRenderDiagnosticsService diagnostics{{sizeof(AeRenderDiagnosticsService), 1U}, &Read};
    if (std::strcmp(id, AE_SERVICE_UI) == 0) {
        return &ui;
    }
    if (std::strcmp(id, AE_SERVICE_WINDOWS) == 0) {
        return &windows;
    }
    if (std::strcmp(id, AE_SERVICE_RENDER_DIAGNOSTICS) == 0 && mode != InputMode::MissingService) {
        return &diagnostics;
    }
    return nullptr;
}

} // namespace

static void RunSmoke(AeNativePluginEntryFn entry) {
    AeHost host{};
    host.structSize = sizeof(host);
    host.abiVersion = AE_PLUGIN_ABI_VERSION;
    host.getService = &GetService;
    host.monotonicTimeNs = [](const AeHost*) { return now; };
    const auto* descriptor = entry();
    assert(descriptor != nullptr);
    assert(descriptor->abiVersion == AE_PLUGIN_ABI_VERSION && descriptor->structSize >= sizeof(*descriptor));
    assert(std::string(descriptor->pluginId) == "ae.renderdebug");
    assert(descriptor->initialize(&host) == 0 && menu != nullptr);
    menu(menuUser);
    assert(created == 1);
    assert(Has("OpenGL") && Has("Requested: Vulkan"));
    assert(Has("Profile fallback: Missing required GPU support"));
    assert(Has("640 × 480 px") && Has("LIVE") && Has("2.35 ms"));
    menu(menuUser);
    assert(created == 1 && focused == 1);
    // Live reads are rate-limited and repeated values do not dirty the UI.
    AeUiEvent event{};
    assert(reads == 1);
    onFrame(frameUser);
    assert(reads == 1);
    const int writesBeforeStableFrame = valueWrites;
    now += 250'000'000;
    onFrame(frameUser);
    assert(reads == 2 && valueWrites == writesBeforeStableFrame);

    // A rendered size must not linger when the current viewport has no fresh frame.
    mode = InputMode::NoFrame;
    now += 250'000'000;
    onFrame(frameUser);
    assert(reads == 3 && Has("Waiting for a frame") && !Has("640 × 480 px") && !Has("2.35 ms"));
    change(changeUser, &event);
    assert(Has("PAUSED"));
    mode = InputMode::Normal;
    now += 300'000'000;
    onFrame(frameUser);
    assert(reads == 3 && Has("Waiting for a frame"));
    click(clickUser, &event);
    assert(reads == 4 && Has("Frame received") && Has("PAUSED") && Has("2.35 ms"));
    const int writesBeforeTimingChange = valueWrites;
    renderNs = 1'000U;
    click(clickUser, &event);
    assert(reads == 5 && Has("< 0.01 ms") && valueWrites == writesBeforeTimingChange + 1);
    mode = InputMode::LegacySnapshot;
    click(clickUser, &event);
    assert(reads == 6 && Has("Frame received") && Has("640 × 480 px") && !Has("< 0.01 ms"));

    mode = InputMode::NoViewport;
    event.value = 1.0F;
    change(changeUser, &event);
    assert(reads == 7 && Has("No viewport") && !Has("640 × 480 px") && Has("LIVE"));

    // The host may still hold callbacks until it tears down a closed window.
    const auto closedWindowRequest = closeRequested;
    const auto closedWindowFrame = onFrame;
    void* const closedWindowUser = closeUser;
    closeRequested(closeUser);
    assert(closed == 1);
    now += 300'000'000;
    closedWindowFrame(closedWindowUser);
    assert(reads == 7);
    mode = InputMode::MissingService;
    menu(menuUser);
    assert(created == 2 && Has("Service unavailable"));
    closedWindowRequest(closedWindowUser);
    assert(closed == 1 && "a callback from the old window must not close its replacement");
    descriptor->shutdown(&host);
    assert(closed == 2);
    std::cout << "Render Debug smoke passed: live, stale, pause, refresh, focus, reopen, and missing-service states.\n";
}

#if defined(AE_TEST_WINDOWS_DLL)
int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::cerr << "Expected the absolute path to the staged Render Debug DLL.\n";
        return 1;
    }
    const auto library = LoadLibraryW(argv[1]);
    if (library == nullptr) {
        std::cerr << "LoadLibraryW failed: " << GetLastError() << '\n';
        return 1;
    }
    const auto entry = GetProcAddress(library, AE_NATIVE_PLUGIN_ENTRY_SYMBOL);
    if (entry == nullptr) {
        std::cerr << "Render Debug DLL does not export " << AE_NATIVE_PLUGIN_ENTRY_SYMBOL << '\n';
        FreeLibrary(library);
        return 1;
    }
    RunSmoke(std::bit_cast<AeNativePluginEntryFn>(entry));
    return FreeLibrary(library) != 0 ? 0 : 1;
}
#else
int main() {
    RunSmoke(&AeNativePluginEntry);
}
#endif
