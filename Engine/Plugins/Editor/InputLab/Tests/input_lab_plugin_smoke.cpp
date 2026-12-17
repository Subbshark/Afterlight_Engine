// Copyright (c) 2026 Westward Studio. All Rights Reserved.
// A service-table fixture for the actual native plugin entry and its Tools command.
#include "ae_level_panel.h"
#include "ae_play_input.h"
#include "ae_windows.h"

#include <cassert>
#include <cstring>
#include <map>
#include <string>
#include <utility>

extern "C" const AePluginDescriptor* AeNativePluginEntry();

namespace {
struct Widget {
    std::string name;
    bool checked = false;
    AeUiCallback click = nullptr;
    void* data = nullptr;
};
std::map<AeWidget, Widget> widgets;
AeWidget sequence = 0;
void (*menu)(void*) = nullptr;
void* menuData = nullptr;
AeLevelPanelDesc tab{};
bool enabled = true;
int reads = 0, closes = 0;
int mode = AE_PLAY_WAITING;

Widget& Find(const std::string& name) {
    for (auto it = widgets.rbegin(); it != widgets.rend(); ++it) {
        auto& widget = it->second;
        if (widget.name == name) return widget;
    }
    std::abort();
}

const void* Services(const AeHost*, const char* id) {
    static const auto ui = [] {
        AeUiService api{};
        api.header = {sizeof(api), 3U};
        api.create = [](const AeHost*, AeWidgetKind) { widgets[++sequence] = {}; return sequence; };
        api.release = [](const AeHost*, AeWidget) {};
        api.add = [](const AeHost*, AeWidget, AeWidget, const AeSlot*) -> AeResult { return AE_OK; };
        api.setText = [](const AeHost*, AeWidget w, AeTextProp prop, const char* value) -> AeResult {
            if (prop == AE_TEXT_VALUE || prop == AE_TEXT_ICON) widgets[w].name = value;
            return AE_OK;
        };
        api.setNumber = [](const AeHost*, AeWidget w, AeNumberProp p, double value) -> AeResult {
            if (p == AE_NUM_CHECKED) widgets[w].checked = value != 0;
            return AE_OK;
        };
        api.getNumber = [](const AeHost*, AeWidget w, AeNumberProp, double* out) -> AeResult {
            *out = widgets.at(w).checked;
            return AE_OK;
        };
        api.setCallback = [](const AeHost*, AeWidget w, AeEventKind, AeUiCallback fn, void* data) -> AeResult {
            widgets[w].click = fn;
            widgets[w].data = data;
            return AE_OK;
        };
        api.addDestroyHandler = [](const AeHost*, AeWidget, void (*)(void*), void*) -> AeResult { return AE_OK; };
        api.tableSetColumns = [](const AeHost*, AeWidget, const AeUiColumn*, uint32_t) -> AeResult { return AE_OK; };
        api.tableSetCellText = [](const AeHost*, AeWidget, AeUiCellTextFn, void*) -> AeResult { return AE_OK; };
        api.tableRefresh = [](const AeHost*, AeWidget) -> AeResult { return AE_OK; };
        return api;
    }();
    static const auto windows = [] {
        AeWindowsService api{};
        api.header = {sizeof(api), 1U};
        api.addMenuItem = [](const AeHost*, const char* path, const char*, const char*,
                             void (*fn)(void*), void* data) -> AeResult {
            assert(std::string(path) == "Tools/Input Lab");
            menu = fn;
            menuData = data;
            return AE_OK;
        };
        return api;
    }();
    static const AeLevelPanelService panels{
        {sizeof(panels), 1U},
        [](const AeHost*, const AeLevelPanelDesc* desc) -> AeResult {
            assert(desc->body && desc->onFrame && std::string(desc->title) == "Input Lab");
            assert(!tab.body || tab.body == desc->body);
            tab = *desc;
            return AE_OK;
        },
        [](const AeHost*) -> AeResult { ++closes; tab = {}; return AE_OK; }
    };
    static const AePlayInputService input{
        {sizeof(input), 1U},
        [](const AeHost*, AePlayInputSnapshot* out) -> AeResult {
            ++reads;
            assert(out->structSize == sizeof(*out));
            out->state = mode;
            out->viewportWidth = out->viewportHeight = 400;
            out->touchAvailable = out->contactCount = 1;
            out->contacts[0] = {1, 0, 100, 200};
            return AE_OK;
        }
    };
    if (!std::strcmp(id, AE_SERVICE_UI)) return &ui;
    if (!std::strcmp(id, AE_SERVICE_WINDOWS)) return &windows;
    if (!std::strcmp(id, AE_SERVICE_LEVEL_PANEL)) return &panels;
    if (!std::strcmp(id, AE_SERVICE_PLAY_INPUT) && enabled) return &input;
    return nullptr;
}

AeLevelPanelFrame Frame(bool visible = true) {
    AeLevelPanelFrame f{};
    f.structSize = sizeof(f);
    f.visible = visible;
    if (tab.onFrame) tab.onFrame(tab.user, &f);
    return f;
}
} // namespace

int main() {
    AeHost host{};
    host.structSize = sizeof(host);
    host.abiVersion = AE_PLUGIN_ABI_VERSION;
    host.getService = Services;
    const auto* plugin = AeNativePluginEntry();
    assert(std::string(plugin->pluginId) == "ae.inputlab");
    assert(plugin->initialize(&host) == 0 && menu && !reads && !tab.body);
    menu(menuData);
    menu(menuData);
    Frame();
    assert(!reads);
    Find("Capture Play").checked = true;
    Find("Markers").checked = true;
    assert(!Frame().markerCount && reads == 1);
    mode = AE_PLAY_BLOCKED;
    assert(!Frame().markerCount && reads == 2);
    mode = AE_PLAY_LIVE;
    auto frame = Frame();
    assert(frame.markerCount == 1 && frame.markers[0].x == 0.25F && frame.markers[0].y == 0.5F);
    Find("Markers").checked = false;
    assert(!Frame().markerCount);
    Frame(false);
    Frame();
    assert(!Find("Capture Play").checked && reads == 4);
    Find("Capture Play").checked = true;
    Frame();
    mode = AE_PLAY_WAITING;
    Frame();
    assert(!Find("Capture Play").checked);
    const int prior = reads;
    auto close = Find("close");
    AeUiEvent event{};
    event.kind = AE_EVENT_CLICK;
    close.click(close.data, &event);
    Frame();
    Frame();
    assert(!tab.body && closes == 1 && reads == prior);
    enabled = false;
    menu(menuData);
    Frame();
    Find("Play input diagnostics are unavailable in this editor.");
    assert(reads == prior);
    plugin->shutdown(&host);
    assert(closes == 2 && !tab.body);
}
