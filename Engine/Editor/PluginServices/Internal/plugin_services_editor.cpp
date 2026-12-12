// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "plugin_services_editor.h"

#include "plugin_host_context.h"
#include "plugin_services_internal.h"

namespace AE::PluginServices {

namespace {
Editor::Editor* g_editor = nullptr;
std::thread::id g_uiThread{};
const void* g_levelRenderUser = nullptr;
LevelRenderSnapshotReader g_levelRenderReader = nullptr;

AeResult ReadLevelViewport(const AeHost* host, AeLevelRenderSnapshot* out) {
    const auto* context = Plugins::PluginHostContext::From(host);
    if (context == nullptr || !context->HasCapability(AE_CAPABILITY_EDITOR_RENDER_DIAGNOSTICS)) {
        return AE_ERR_DENIED;
    }
    if (std::this_thread::get_id() != BoundUiThread()) {
        return AE_ERR_WRONG_THREAD;
    }
    if (context->IsShuttingDown()) {
        return AE_ERR_SHUTTING_DOWN;
    }
    if (out == nullptr || out->structSize < sizeof(AeLevelRenderSnapshot)) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    if (g_levelRenderReader == nullptr) {
        return AE_ERR_NOT_FOUND;
    }
    AeLevelRenderSnapshot snapshot{};
    snapshot.structSize = sizeof(snapshot);
    g_levelRenderReader(g_levelRenderUser, snapshot);
    *out = snapshot;
    return AE_OK;
}

const AeRenderDiagnosticsService kRenderDiagnostics{
    {sizeof(AeRenderDiagnosticsService), 1U}, &ReadLevelViewport,
};
} // namespace

void BindEditor(Editor::Editor* editor) noexcept {
    if (editor == nullptr) {
        BindLevelRenderDiagnostics(nullptr, nullptr);
    }
    g_editor = editor;
    g_uiThread = editor != nullptr ? std::this_thread::get_id() : std::thread::id{};
}

std::thread::id BoundUiThread() noexcept {
    return g_uiThread;
}

Editor::Editor* BoundEditor() noexcept {
    return g_editor;
}

void BindLevelRenderDiagnostics(const void* user, LevelRenderSnapshotReader reader) noexcept {
    g_levelRenderUser = reader != nullptr ? user : nullptr;
    g_levelRenderReader = reader;
}

bool RegisterEditorPluginServices(Plugins::PluginServiceRegistry& registry) {
    if (!registry.Register(AE_SERVICE_ASSETS, AssetsServiceTable(), AE_CAPABILITY_EDITOR_ASSETS)) {
        return false;
    }
    if (!registry.Register(AE_SERVICE_UI, UiServiceTable(), AE_CAPABILITY_EDITOR_UI)) {
        registry.Unregister(AE_SERVICE_ASSETS);
        return false;
    }
    if (!registry.Register(AE_SERVICE_WINDOWS, WindowsServiceTable(), AE_CAPABILITY_EDITOR_WINDOWS)) {
        registry.Unregister(AE_SERVICE_UI);
        registry.Unregister(AE_SERVICE_ASSETS);
        return false;
    }
    if (!registry.Register(AE_SERVICE_VIEWPORT, ViewportServiceTable(), AE_CAPABILITY_EDITOR_VIEWPORT)) {
        registry.Unregister(AE_SERVICE_WINDOWS);
        registry.Unregister(AE_SERVICE_UI);
        registry.Unregister(AE_SERVICE_ASSETS);
        return false;
    }
    if (!registry.Register(AE_SERVICE_RENDER_DIAGNOSTICS, &kRenderDiagnostics,
                           AE_CAPABILITY_EDITOR_RENDER_DIAGNOSTICS)) {
        registry.Unregister(AE_SERVICE_VIEWPORT);
        registry.Unregister(AE_SERVICE_WINDOWS);
        registry.Unregister(AE_SERVICE_UI);
        registry.Unregister(AE_SERVICE_ASSETS);
        return false;
    }
    RegisterPluginWindowHost();
    return true;
}

void UnregisterEditorPluginServices(Plugins::PluginServiceRegistry& registry) {
    UnregisterPluginWindowHost();
    BindLevelRenderDiagnostics(nullptr, nullptr);
    registry.Unregister(AE_SERVICE_RENDER_DIAGNOSTICS);
    registry.Unregister(AE_SERVICE_VIEWPORT);
    registry.Unregister(AE_SERVICE_WINDOWS);
    registry.Unregister(AE_SERVICE_UI);
    registry.Unregister(AE_SERVICE_ASSETS);
}

} // namespace AE::PluginServices
