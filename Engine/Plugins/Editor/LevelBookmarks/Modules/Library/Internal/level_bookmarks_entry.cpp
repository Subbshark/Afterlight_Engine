// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_plugin.hpp"
#include "bookmark_store.h"

#include <cstdio>
#include <memory>
#include <string_view>

namespace {
using namespace Bookmarks;
constexpr const char* kCapabilities[]{AE_CAPABILITY_EDITOR_UI, AE_CAPABILITY_EDITOR_WINDOWS, AE_CAPABILITY_EDITOR_LEVEL_CAMERA};
ae::Window g_window;

const AeLevelCameraService* Service() {
    const auto* host = ae::Plugin::Host();
    if (!host || !host->getService) return nullptr;
    const auto* svc = static_cast<const AeLevelCameraService*>(host->getService(host, AE_SERVICE_LEVEL_CAMERA));
    return svc && svc->header.version == AE_LEVEL_CAMERA_INTERFACE && svc->header.structSize >= sizeof(*svc) &&
           svc->capture && svc->restore ? svc : nullptr;
}

enum class Mode { Create, Rename, Delete };
struct Panel final : std::enable_shared_from_this<Panel> {
    const AeLevelCameraService* service = Service();
    AeLevelCamera camera{};
    Store store;
    std::vector<int> visible;
    int selected = -1;
    Mode mode = Mode::Create;
    std::string draft, query;
    bool updating = false;
    AeResult access = AE_ERR_FAILED;
    std::chrono::steady_clock::time_point nextPoll{};

    ae::Widget level = ae::Label("");
    ae::Widget status = ae::Label("");
    ae::Widget name = ae::TextInput("", "Name this view");
    ae::Widget save = ae::Button("Save View");
    ae::Widget search = ae::TextInput("", "Search bookmarks");
    ae::Widget clear = ae::Button("Clear");
    ae::Widget count = ae::Label("");
    ae::Widget empty = ae::Label("");
    ae::Widget restore = ae::Button("Restore");
    ae::Widget rename = ae::Button("Rename");
    ae::Widget remove = ae::Button("Delete");
    ae::Widget cancel = ae::Button("Cancel");
    ae::Widget confirm = ae::Button("Confirm Delete");
    ae::Table table;

    void Message(const std::string& text, bool error = false) {
        status.Text(text).Tooltip(text).Color(error ? "error" : "text");
    }
    void Controls() {
        const bool ready = access == AE_OK && store.ready;
        const bool browsing = mode == Mode::Create;
        const bool deleting = mode == Mode::Delete;
        name.Enabled(ready && !deleting).Placeholder(mode == Mode::Rename ? "New name" : "Name this view");
        save.Text(mode == Mode::Rename ? "Apply" : "Save View").Enabled(ready && !deleting);
        search.Enabled(ready && browsing);
        clear.Enabled(ready && browsing && !query.empty());
        table.Enabled(ready && browsing);
        for (auto* b : {&restore, &rename, &remove}) b->Visible(browsing).Enabled(ready && selected >= 0);
        cancel.Visible(!browsing);
        confirm.Visible(deleting).Enabled(ready && deleting);
    }
    void Filter() {
        updating = true;
        visible.clear();
        const auto term = Fold(Trim(query));
        for (int i = 0; i < static_cast<int>(store.views.size()); ++i)
            if (Fold(store.views[i].name).find(term) != std::string::npos) visible.push_back(i);
        table.Selected(-1);
        table.Rows(static_cast<int>(visible.size())).Refresh();
        auto it = std::ranges::find(visible, selected);
        if (it == visible.end()) it = visible.begin();
        selected = it == visible.end() ? -1 : *it;
        if (selected >= 0) table.Selected(static_cast<int>(it - visible.begin()));
        count.Text(std::to_string(visible.size()) + " of " + std::to_string(store.views.size()));
        table.Visible(!visible.empty());
        empty.Visible(visible.empty() && store.ready).Text(store.views.empty() ?
            "Frame a shot, give it a name and save it here." : "No matches. Try another name or clear the search.");
        updating = false;
        Controls();
    }
    void ClearSearch() {
        query.clear();
        search.Text("");
        Filter();
    }
    void ResetEdit() {
        mode = Mode::Create;
        draft.clear();
        name.Text("");
    }
    // Actions always take a fresh snapshot. A change of document cancels any pending edit.
    bool Refresh(bool force = false) {
        AeLevelCamera current{};
        current.structSize = sizeof(current);
        const auto result = service->capture(ae::Plugin::Host(), &current);
        // A snap or Camera3D fly-out can span several polls. Keep the draft and filter
        // until we can check the Level identity again, but block every action meanwhile.
        if (result == AE_ERR_BUSY) {
            if (access != result) {
                access = result;
                Message("Return to an idle Level viewport in Edit mode.");
                Controls();
            }
            return false;
        }
        const bool changed = std::string_view(camera.level) != current.level ||
            std::string_view(camera.project) != current.project || std::string_view(camera.userData) != current.userData;
        camera = current;
        if (access == AE_ERR_BUSY && !changed && result == AE_OK && store.ready) {
            access = result;
            Controls();
            if (mode == Mode::Delete && selected >= 0) Message("Delete “" + store.views[selected].name + "”?", true);
            else Message("Ready.");
            return false;
        }
        if (force || changed || access != result) {
            access = result;
            ResetEdit();
            selected = -1;
            store = {};
            if (result == AE_OK) {
                const std::string path = camera.level;
                level.Text(path.substr(path.find_last_of('/') + 1)).Tooltip(path);
                if (store.Load(camera)) Message(store.views.empty() ? "Only the editor camera is saved." :
                                               "Double-click a view or press Enter to restore.");
                else Message("Cannot read bookmarks. Check preferences and reopen.", true);
            } else {
                level.Text("No active view").Tooltip("");
                if (result == AE_ERR_NOT_FOUND) Message("Open or save a Level first.");
                else Message("Cannot access the camera or user data directory.", true);
            }
            ClearSearch();
            return false;
        }
        return access == AE_OK && store.ready;
    }
    void Poll() {
        const auto now = std::chrono::steady_clock::now();
        if (now < nextPoll) return;
        nextPoll = now + std::chrono::milliseconds(200);
        Refresh();
    }
    void Begin(Mode action) {
        if (!Refresh() || selected < 0 || mode != Mode::Create) return;
        mode = action;
        const auto& view = store.views[selected];
        if (mode == Mode::Rename) {
            draft = view.name;
            name.Text(draft);
            Message("Edit the name above and press Enter.");
        } else {
            Message("Delete “" + view.name + "”?", true);
        }
        Controls();
    }
    void Submit(bool deletion = false) {
        if (!Refresh() || deletion != (mode == Mode::Delete)) return;
        auto next = store.views;
        int pick = selected;
        const auto title = Trim(draft);
        if (mode != Mode::Create && selected < 0) return;
        if (deletion) {
            next.erase(next.begin() + selected);
            pick = -1;
        } else {
            if (!ValidName(title)) return Message("Use a name of 1–80 bytes without control characters.", true);
            if (Duplicate(next, title, mode == Mode::Rename ? selected : -1))
                return Message("That name is already in use.", true);
            if (mode == Mode::Rename) next[selected].name = title;
            else {
                if (next.size() >= kMaxViews) return Message("64 views saved. Delete a view to make room.", true);
                pick = static_cast<int>(next.size());
                next.push_back({title, camera.pose});
            }
        }
        if (!store.Save(camera, std::move(next)))
            return Message("Not saved. Check permissions or reopen to reload.", true);
        selected = pick;
        Message(deletion ? "Bookmark deleted." : mode == Mode::Rename ? "Bookmark renamed." : "View saved on this device.");
        ResetEdit();
        if (deletion) Filter();
        else ClearSearch();
    }
    void Restore() {
        if (!Refresh() || mode != Mode::Create || selected < 0) return;
        const auto& view = store.views[selected];
        auto target = camera;
        target.pose = view.pose;
        if (service->restore(ae::Plugin::Host(), &target) == AE_OK) Message("Restored “" + view.name + "”.");
        else Message("View unavailable. Check the active Level.", true);
    }
    bool Pick(int row) {
        if (updating || mode != Mode::Create || row < 0 || row >= static_cast<int>(visible.size())) return false;
        selected = visible[row];
        Controls();
        return true;
    }
    std::string Cell(int row, int column) const {
        if (row < 0 || row >= static_cast<int>(visible.size())) return {};
        const auto& view = store.views[visible[row]];
        if (column == 0) return view.name;
        if (column == 1) return view.pose.orthographic ? "Orthographic" : "Perspective";
        char value[32];
        std::snprintf(value, sizeof(value), "%.2f", view.pose.distance);
        return value;
    }
    ae::Widget Build() {
        const auto weak = weak_from_this();
        auto body = ae::VBox(10).Padding(16);
        auto header = ae::HBox(8);
        header.Add(level.Font("title"), ae::Slot::Fill()).Add(ae::Label("Personal views").Color("dim"));
        body.Add(header);
        auto edit = ae::HBox(8);
        name.OnChanged([weak](const ae::Event& e) { if (auto p = weak.lock()) p->draft = e.text; })
            .OnActivate([weak](const ae::Event&) { if (auto p = weak.lock()) p->Submit(); });
        save.Style(1).FixedWidth(100).OnClick([weak] { if (auto p = weak.lock()) p->Submit(); });
        edit.Add(name, ae::Slot::Fill()).Add(save);
        body.Add(edit).Add(ae::Separator());
        auto tools = ae::HBox(8);
        search.OnChanged([weak](const ae::Event& e) {
            if (auto p = weak.lock(); p && p->query != e.text) { p->query = e.text; p->Filter(); }
        }).OnActivate([weak](const ae::Event&) { if (auto p = weak.lock()) p->Restore(); });
        clear.OnClick([weak] { if (auto p = weak.lock()) p->ClearSearch(); });
        tools.Add(search, ae::Slot::Fill()).Add(clear).Add(count.Color("dim"));
        body.Add(tools);
        table.Columns({{"name", "Bookmark", 202, 90}, {"projection", "Projection", 124, 85},
                       {"distance", "Distance", 84, 58}}).Sortable(false).Cells([weak](int row, int col) {
            if (auto p = weak.lock()) return p->Cell(row, col);
            return std::string{};
        }).OnSelect([weak] {
            if (auto p = weak.lock(); p && !p->updating && p->mode == Mode::Create) {
                const auto rows = p->table.Selection();
                if (rows.empty()) { p->selected = -1; p->Controls(); }
                else p->Pick(rows.front());
            }
        }).OnActivate([weak](const ae::Event& e) { if (auto p = weak.lock(); p && p->Pick(e.row)) p->Restore(); });
        body.Add(table, ae::Slot::Fill()).Add(empty.Color("dim"), ae::Slot::Fill());
        body.Add(status.Font("small"));
        auto actions = ae::HBox(8);
        restore.Style(1).OnClick([weak] { if (auto p = weak.lock()) p->Restore(); });
        rename.OnClick([weak] { if (auto p = weak.lock()) p->Begin(Mode::Rename); });
        remove.OnClick([weak] { if (auto p = weak.lock()) p->Begin(Mode::Delete); });
        cancel.OnClick([weak] {
            if (auto p = weak.lock()) { p->ResetEdit(); p->Controls(); p->Message("Cancelled."); }
        });
        confirm.OnClick([weak] { if (auto p = weak.lock()) p->Submit(true); });
        actions.Add(restore, ae::Slot::Fill()).Add(rename).Add(remove).Add(cancel).Add(confirm);
        body.Add(actions);
        Refresh(true);
        return body;
    }
};

std::shared_ptr<Panel> g_panel;
void Close() {
    auto window = std::exchange(g_window, {});
    g_panel.reset();
    window.Close();
}
void Open() {
    if (g_window) { g_window.Focus(); return; }
    auto panel = std::make_shared<Panel>();
    const std::weak_ptr<Panel> weak = panel;
    ae::WindowSpec spec;
    spec.title = "Level Bookmarks";
    spec.width = 476;
    spec.height = 436;
    spec.body = panel->Build();
    spec.onFrame = [weak] { if (auto p = weak.lock()) p->Poll(); };
    spec.onCloseRequested = [weak] { if (weak.lock() == g_panel) Close(); };
    g_window = ae::Window::Open(std::move(spec));
    if (g_window) g_panel = std::move(panel);
}
int Initialize() {
    if (!ae::Plugin::Windows() || !ae::Plugin::Ui() || !Service()) return 0;
    return ae::AddMenuItem("Tools/Level Bookmarks", Open) ? 0 : 1;
}
} // namespace
AE_DEFINE_PLUGIN("ae.levelbookmarks", "Level Bookmarks", 1U, 0U, 0U, kCapabilities, Initialize, Close)
