// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_level_assets.h"
#include "ae_windows.h"

#include <cassert>
#include <cstring>
#include <cstdint>
#include <map>
#include <string>
#include <utility>

extern "C" const AePluginDescriptor* AeNativePluginEntry();

namespace {
struct WidgetState {
    std::string text, items;
    bool enabled = true;
    std::map<AeEventKind, std::pair<AeUiCallback, void*>> callbacks;
};
std::map<AeWidget, WidgetState> widgets;
AeWidget sequence = 0;
void (*menu)(void*) = nullptr;
void* menuUser = nullptr;
AeWindowDesc current{};
std::uint32_t begins = 0, polls = 0, cancels = 0, selected = UINT32_MAX;
bool ready = false, support = true;

const void* Services(const AeHost*, const char* id) {
    static const auto ui = [] {
        AeUiService s{};
        s.header = {sizeof(s), 3U};
        s.create = [](const AeHost*, AeWidgetKind) { widgets[++sequence] = {}; return sequence; };
        s.release = [](const AeHost*, AeWidget) {};
        s.add = [](const AeHost*, AeWidget, AeWidget, const AeSlot*) -> AeResult { return AE_OK; };
        s.clear = [](const AeHost*, AeWidget) -> AeResult { return AE_OK; };
        s.setText = [](const AeHost*, AeWidget id, AeTextProp prop, const char* text) -> AeResult {
            if (prop == AE_TEXT_VALUE) widgets[id].text = text;
            if (prop == AE_TEXT_ITEMS) widgets[id].items = text;
            return AE_OK;
        };
        s.setNumber = [](const AeHost*, AeWidget id, AeNumberProp prop, double value) -> AeResult {
            if (prop == AE_NUM_ENABLED) widgets[id].enabled = value != 0.0;
            return AE_OK;
        };
        s.setCallback = [](const AeHost*, AeWidget id, AeEventKind kind, AeUiCallback fn, void* user) -> AeResult {
            widgets[id].callbacks[kind] = {fn, user};
            return AE_OK;
        };
        s.addDestroyHandler = [](const AeHost*, AeWidget, void (*)(void*), void*) -> AeResult { return AE_OK; };
        return s;
    }();
    static const auto windows = [] {
        AeWindowsService s{};
        s.header = {sizeof(s), 1U};
        s.createWindow = [](const AeHost*, const AeWindowDesc* d) -> AeWindow {
            assert(std::string(d->title) == "Scene Budget" && d->body != 0U);
            current = *d;
            return 1U;
        };
        s.closeWindow = [](const AeHost*, AeWindow) -> AeResult { return AE_OK; };
        s.focusWindow = [](const AeHost*, AeWindow) -> AeResult { return AE_OK; };
        s.addMenuItem = [](const AeHost*, const char* path, const char*, const char*,
                            void (*action)(void*), void* user) -> AeResult {
            assert(std::string(path) == "Tools/Scene Budget");
            menu = action;
            menuUser = user;
            return AE_OK;
        };
        return s;
    }();
    static const AeLevelAssetsService assets{
        {sizeof(assets), 1U},
        [](const AeHost*, std::uint64_t* id) -> AeResult { *id = ++begins; return AE_OK; },
        [](const AeHost*, std::uint64_t id, AeLevelAssetReport* r, AeLevelAssetRow* rows,
           std::uint32_t capacity) -> AeResult {
            ++polls;
            assert(id == begins && r->structSize == sizeof(*r));
            if (!ready) return AE_ERR_BUSY;
            r->state = AE_ASSET_DOCTOR_SCANNED;
            r->scanId = id;
            r->uniqueAssets = 1U;
            assert(capacity <= 1U);
            r->writtenRows = capacity;
            std::strcpy(r->levelName, "Warehouse");
            if (capacity) {
                rows[0] = {};
                rows[0].guid = 17U;
                rows[0].storedBytes = 4096U;
                rows[0].triangles = 35000U;
                rows[0].references = 3U;
                rows[0].kind = AE_ASSET_KIND_MESH;
                rows[0].flags = AE_LEVEL_ASSETS_HAS_METRICS | AE_LEVEL_ASSETS_CAN_SELECT;
                std::strcpy(rows[0].name, "Crate A");
                std::strcpy(rows[0].path, "mesh/crate.asset");
            }
            return AE_OK;
        },
        [](const AeHost*, std::uint64_t id) -> AeResult { assert(id == begins); ++cancels; return AE_OK; },
        [](const AeHost*, std::uint64_t id, std::uint32_t row) -> AeResult {
            assert(id == begins); selected = row; return AE_OK;
        },
    };
    if (std::strcmp(id, AE_SERVICE_UI) == 0) return &ui;
    if (std::strcmp(id, AE_SERVICE_WINDOWS) == 0) return &windows;
    if (std::strcmp(id, AE_SERVICE_LEVEL_ASSETS) == 0 && support) return &assets;
    return nullptr;
}

WidgetState& Find(const std::string& text) {
    for (auto it = widgets.rbegin(); it != widgets.rend(); ++it) {
        if (it->second.text == text || it->second.items == text) return it->second;
    }
    assert(false && "Widget not found");
    return widgets[0];
}

void Trigger(const std::string& text, const AeEventKind kind = AE_EVENT_CLICK, const int row = 0) {
    const auto [fn, user] = Find(text).callbacks.at(kind);
    AeUiEvent event{};
    event.structSize = sizeof(event);
    event.row = row;
    fn(user, &event);
}

} // namespace

int main() {
    AeHost host{};
    host.structSize = sizeof(host);
    host.abiVersion = AE_PLUGIN_ABI_VERSION;
    host.getService = Services;
    const auto* plugin = AeNativePluginEntry();
    assert(std::string(plugin->pluginId) == "ae.scenebudget");
    assert(plugin->initialize(&host) == 0 && menu);
    menu(menuUser);
    Trigger("Scan Current Level");
    assert(begins == 1U && !Find("Scan Current Level").enabled);
    current.onFrame(current.user);
    assert(polls == 1U);
    ready = true;
    current.onFrame(current.user);
    assert(polls == 3U && Find("Scan Current Level").enabled);
    Find("Warehouse  /  1 unique assets  /  1 above review threshold");
    Find("Mesh  /  crate.asset");
    Trigger("Select");
    assert(selected == 0U);
    Trigger("Compatibility\nMobile\nForward+", AE_EVENT_CHANGED, 2);
    Find("Warehouse  /  1 unique assets  /  0 above review threshold");
    assert(begins == 1U && polls == 3U); // Presets do not trigger asset reads.
    Trigger("All assets\nMeshes\nTextures\nOver budget", AE_EVENT_CHANGED, 3);
    Find("No assets match this filter");
    Trigger("Scan Current Level");
    assert(cancels == 1U && begins == 2U);
    Trigger("Cancel");
    assert(cancels == 2U);
    const auto prior = current;
    prior.onCloseRequested(prior.user);
    support = false;
    menu(menuUser);
    assert(!Find("Scan Current Level").enabled);
    prior.onFrame(prior.user);
    assert(polls == 3U);
    plugin->shutdown(&host);
}
