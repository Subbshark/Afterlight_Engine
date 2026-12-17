// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "plugin_services_editor.h"

#include "ae_asset_doctor.h"
#include "ae_collision_inspector.h"
#include "editor_collision_inspector_registration.h"
#include "ae_level_assets.h"
#include "ae_level_diff.h"
#include "ae_outliner_search.h"
#include "ae_prefab_overrides.h"
#include "editor_prefab_overrides.h"
#include "editor_outliner_search.h"

#include <cstddef>
#include <cstring>
#include <utility>

#include "plugin_host_context.h"
#include "plugin_services_internal.h"

namespace AE::PluginServices {

bool RegisterLevelPanelServices(Plugins::PluginServiceRegistry& registry);
void UnregisterLevelPanelServices(Plugins::PluginServiceRegistry& registry);
void ClearLevelPanels();
const AeAssetDoctorService* AssetDoctorServiceTable() noexcept;
const AeLevelAssetsService* LevelAssetsServiceTable() noexcept;
void ResetAssetDoctorScan() noexcept;
const AeLevelDiffService* LevelDiffServiceTable() noexcept;
void ResetLevelDiff() noexcept;
const AeLevelCameraService* LevelCameraServiceTable() noexcept;

namespace {
Editor::Editor* g_editor = nullptr;
std::filesystem::path g_projectRoot;
std::thread::id g_uiThread{};
const void* g_levelRenderUser = nullptr;
LevelRenderSnapshotReader g_levelRenderReader = nullptr;

std::thread::id g_registrationThread{};

AeResult RegisterMatcher(const AeHost* host, const char* title, const char* placeholder,
                         const char* help, AeOutlinerMatch matches) {
    auto* context = Plugins::PluginHostContext::From(host);
    if (!context || !context->HasCapability(AE_CAPABILITY_EDITOR_OUTLINER_SEARCH)) {
        return AE_ERR_DENIED;
    }
    if (std::this_thread::get_id() != g_registrationThread) {
        return AE_ERR_WRONG_THREAD;
    }
    if (context->IsShuttingDown()) {
        return AE_ERR_SHUTTING_DOWN;
    }
    if (!title || !*title || !placeholder || !help || !matches) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    auto& provider = Editor::OutlinerSearch();
    if (provider.owner) {
        return AE_ERR_BUSY;
    }
    context->OnUnload([context] {
        if (Editor::OutlinerSearch().owner == context) {
            Editor::OutlinerSearch() = {};
        }
    });
    provider = {context, title, placeholder, help, matches};
    return AE_OK;
}

const AeOutlinerSearchService kOutlinerSearch{{sizeof(AeOutlinerSearchService), 1U}, RegisterMatcher};

AeResult RegisterPrefabInspector(const AeHost* host, const uint32_t fields) {
    auto* context = Plugins::PluginHostContext::From(host);
    if (!context || !context->HasCapability(AE_CAPABILITY_EDITOR_PREFAB_OVERRIDES)) {
        return AE_ERR_DENIED;
    }
    if (std::this_thread::get_id() != g_registrationThread) {
        return AE_ERR_WRONG_THREAD;
    }
    constexpr uint32_t supported = AE_PREFAB_OVERRIDE_LIGHT_INTENSITY | AE_PREFAB_OVERRIDE_LIGHT_COLOR;
    if (fields == 0U || (fields & ~supported) != 0U) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    if (Editor::PrefabOverridesInspector().owner) {
        return AE_ERR_BUSY;
    }
    if (!context->OnUnload([context] {
            if (Editor::PrefabOverridesInspector().owner == context) {
                Editor::PrefabOverridesInspector() = {};
            }
        })) {
        return AE_ERR_SHUTTING_DOWN;
    }
    Editor::PrefabOverridesInspector() = {context, fields};
    return AE_OK;
}

const AePrefabOverridesService kPrefabOverrides{
    {sizeof(AePrefabOverridesService), AE_PREFAB_OVERRIDES_INTERFACE}, RegisterPrefabInspector,
};

AeResult RegisterCollisionInspector(const AeHost* host) {
    auto* context = Plugins::PluginHostContext::From(host);
    if (!context || !context->HasCapability(AE_CAPABILITY_EDITOR_COLLISION_INSPECTOR)) return AE_ERR_DENIED;
    if (std::this_thread::get_id() != g_registrationThread) return AE_ERR_WRONG_THREAD;
    if (context->IsShuttingDown()) return AE_ERR_SHUTTING_DOWN;
    auto& owner = Editor::CollisionInspectorOwner();
    if (owner) return AE_ERR_BUSY;
    if (!context->OnUnload([context] {
            if (Editor::CollisionInspectorOwner() == context) Editor::CollisionInspectorOwner() = nullptr;
        })) return AE_ERR_SHUTTING_DOWN;
    owner = context;
    return AE_OK;
}

const AeCollisionInspectorService kCollisionInspector{
    {sizeof(AeCollisionInspectorService), AE_COLLISION_INSPECTOR_INTERFACE}, RegisterCollisionInspector,
};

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
    constexpr auto baseSize = offsetof(AeLevelRenderSnapshot, cpuRenderNs);
    static_assert(baseSize == 272U); // Original v1 snapshot size, including on 32-bit callers.
    if (out == nullptr || out->structSize < baseSize) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    if (g_levelRenderReader == nullptr) {
        return AE_ERR_NOT_FOUND;
    }
    AeLevelRenderSnapshot snapshot{};
    const auto written = out->structSize >= sizeof(snapshot) ? sizeof(snapshot) : baseSize;
    snapshot.structSize = static_cast<uint32_t>(written);
    g_levelRenderReader(g_levelRenderUser, snapshot);
    std::memcpy(out, &snapshot, written);
    return AE_OK;
}

const AeRenderDiagnosticsService kRenderDiagnostics{
    {sizeof(AeRenderDiagnosticsService), 1U}, &ReadLevelViewport,
};
} // namespace

void BindEditor(Editor::Editor* editor, std::filesystem::path projectRoot) noexcept {
    BindLevelCamera(nullptr, nullptr);
    if (g_editor != editor) ClearLevelPanels();
    if (editor == nullptr) {
        BindLevelRenderDiagnostics(nullptr, nullptr);
    }
    ResetAssetDoctorScan();
    ResetLevelDiff();
    g_editor = editor;
    g_projectRoot = editor != nullptr ? std::move(projectRoot) : std::filesystem::path{};
    g_uiThread = editor != nullptr ? std::this_thread::get_id() : std::thread::id{};
}

std::thread::id BoundUiThread() noexcept {
    return g_uiThread;
}

Editor::Editor* BoundEditor() noexcept {
    return g_editor;
}

const std::filesystem::path& BoundProjectRoot() noexcept {
    return g_projectRoot;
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
    if (!registry.Register(AE_SERVICE_ASSET_DOCTOR, AssetDoctorServiceTable(), AE_CAPABILITY_EDITOR_ASSET_DOCTOR)) {
        registry.Unregister(AE_SERVICE_RENDER_DIAGNOSTICS);
        registry.Unregister(AE_SERVICE_VIEWPORT);
        registry.Unregister(AE_SERVICE_WINDOWS);
        registry.Unregister(AE_SERVICE_UI);
        registry.Unregister(AE_SERVICE_ASSETS);
        return false;
    }
    if (!registry.Register(AE_SERVICE_LEVEL_DIFF, LevelDiffServiceTable(), AE_CAPABILITY_EDITOR_LEVEL_DIFF)) {
        registry.Unregister(AE_SERVICE_ASSET_DOCTOR);
        registry.Unregister(AE_SERVICE_RENDER_DIAGNOSTICS);
        registry.Unregister(AE_SERVICE_VIEWPORT);
        registry.Unregister(AE_SERVICE_WINDOWS);
        registry.Unregister(AE_SERVICE_UI);
        registry.Unregister(AE_SERVICE_ASSETS);
        return false;
    }
    if (!registry.Register(AE_SERVICE_LEVEL_CAMERA, LevelCameraServiceTable(), AE_CAPABILITY_EDITOR_LEVEL_CAMERA)) {
        registry.Unregister(AE_SERVICE_LEVEL_DIFF);
        registry.Unregister(AE_SERVICE_ASSET_DOCTOR);
        registry.Unregister(AE_SERVICE_RENDER_DIAGNOSTICS);
        registry.Unregister(AE_SERVICE_VIEWPORT);
        registry.Unregister(AE_SERVICE_WINDOWS);
        registry.Unregister(AE_SERVICE_UI);
        registry.Unregister(AE_SERVICE_ASSETS);
        return false;
    }
    if (!registry.Register(AE_SERVICE_OUTLINER_SEARCH, &kOutlinerSearch, AE_CAPABILITY_EDITOR_OUTLINER_SEARCH)) {
        registry.Unregister(AE_SERVICE_LEVEL_CAMERA);
        registry.Unregister(AE_SERVICE_LEVEL_DIFF);
        registry.Unregister(AE_SERVICE_ASSET_DOCTOR);
        registry.Unregister(AE_SERVICE_RENDER_DIAGNOSTICS);
        registry.Unregister(AE_SERVICE_VIEWPORT);
        registry.Unregister(AE_SERVICE_WINDOWS);
        registry.Unregister(AE_SERVICE_UI);
        registry.Unregister(AE_SERVICE_ASSETS);
        return false;
    }
    const bool levelAssetsRegistered = registry.Register(AE_SERVICE_LEVEL_ASSETS, LevelAssetsServiceTable(),
                                                          AE_CAPABILITY_EDITOR_LEVEL_ASSETS);
    const bool levelPanelsRegistered = levelAssetsRegistered && RegisterLevelPanelServices(registry);
    const bool prefabRegistered = levelPanelsRegistered &&
        registry.Register(AE_SERVICE_PREFAB_OVERRIDES, &kPrefabOverrides, AE_CAPABILITY_EDITOR_PREFAB_OVERRIDES);
    if (!prefabRegistered ||
        !registry.Register(AE_SERVICE_COLLISION_INSPECTOR, &kCollisionInspector,
                           AE_CAPABILITY_EDITOR_COLLISION_INSPECTOR)) {
        if (prefabRegistered) registry.Unregister(AE_SERVICE_PREFAB_OVERRIDES);
        if (levelPanelsRegistered) UnregisterLevelPanelServices(registry);
        if (levelAssetsRegistered) registry.Unregister(AE_SERVICE_LEVEL_ASSETS);
        registry.Unregister(AE_SERVICE_OUTLINER_SEARCH);
        registry.Unregister(AE_SERVICE_LEVEL_CAMERA);
        registry.Unregister(AE_SERVICE_LEVEL_DIFF);
        registry.Unregister(AE_SERVICE_ASSET_DOCTOR);
        registry.Unregister(AE_SERVICE_RENDER_DIAGNOSTICS);
        registry.Unregister(AE_SERVICE_VIEWPORT);
        registry.Unregister(AE_SERVICE_WINDOWS);
        registry.Unregister(AE_SERVICE_UI);
        registry.Unregister(AE_SERVICE_ASSETS);
        return false;
    }
    g_registrationThread = std::this_thread::get_id();
    RegisterPluginWindowHost();
    return true;
}

void UnregisterEditorPluginServices(Plugins::PluginServiceRegistry& registry) {
    UnregisterLevelPanelServices(registry);
    UnregisterPluginWindowHost();
    g_registrationThread = {};
    Editor::PrefabOverridesInspector() = {};
    registry.Unregister(AE_SERVICE_PREFAB_OVERRIDES);
    Editor::CollisionInspectorOwner() = nullptr;
    registry.Unregister(AE_SERVICE_COLLISION_INSPECTOR);
    Editor::OutlinerSearch() = {};
    registry.Unregister(AE_SERVICE_OUTLINER_SEARCH);
    registry.Unregister(AE_SERVICE_LEVEL_ASSETS);
    BindLevelCamera(nullptr, nullptr);
    registry.Unregister(AE_SERVICE_LEVEL_CAMERA);
    registry.Unregister(AE_SERVICE_LEVEL_DIFF);
    ResetAssetDoctorScan();
    ResetLevelDiff();
    registry.Unregister(AE_SERVICE_ASSET_DOCTOR);
    BindLevelRenderDiagnostics(nullptr, nullptr);
    registry.Unregister(AE_SERVICE_RENDER_DIAGNOSTICS);
    registry.Unregister(AE_SERVICE_VIEWPORT);
    registry.Unregister(AE_SERVICE_WINDOWS);
    registry.Unregister(AE_SERVICE_UI);
    registry.Unregister(AE_SERVICE_ASSETS);
}

} // namespace AE::PluginServices
