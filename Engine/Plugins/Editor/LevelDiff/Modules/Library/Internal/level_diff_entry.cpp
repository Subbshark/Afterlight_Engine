// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_level_diff.h"
#include "ae_plugin.hpp"
#include "level_diff_review.h"

#include <chrono>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace {
constexpr const char* kCapabilities[]{AE_CAPABILITY_EDITOR_UI, AE_CAPABILITY_EDITOR_WINDOWS, AE_CAPABILITY_EDITOR_LEVEL_DIFF};
ae::Window g_window;

const AeLevelDiffService* Service() {
    const auto* host = ae::Plugin::Host();
    if (!host || !host->getService) return nullptr;
    const auto* svc = static_cast<const AeLevelDiffService*>(host->getService(host, AE_SERVICE_LEVEL_DIFF));
    return svc && svc->header.structSize >= sizeof(*svc) && svc->header.version == AE_LEVEL_DIFF_INTERFACE &&
        svc->capture && svc->choose && svc->compare && svc->cancel && svc->state && svc->row && svc->field && svc->select
        ? svc : nullptr;
}
ae::Widget Caption(const std::string& text) {
    auto label = ae::Label(text);
    label.Font("small").Color("dim");
    return label;
}
const char* Kind(std::uint32_t kind) {
    switch (kind) {
    case AE_LEVEL_DIFF_ADDED: return "Added";
    case AE_LEVEL_DIFF_REMOVED: return "Removed";
    case AE_LEVEL_DIFF_CHANGED: return "Changed";
    default: return "Unmatched";
    }
}
std::string DisplayProperty(std::string_view path) {
    std::string label;
    for (std::size_t start = 0; start < path.size();) {
        const auto end = path.find(" / ", start);
        auto token = path.substr(start, end == std::string_view::npos ? end : end - start);
        if (start == 0U && token.ends_with("Component")) token.remove_suffix(9);
        if (start) label += " / ";
        for (std::size_t i = 0; i < token.size(); ++i) {
            const auto ch = token[i];
            if (i && ch >= 'A' && ch <= 'Z' && token[i - 1] >= 'a' && token[i - 1] <= 'z') label += ' ';
            label += i == 0U && ch >= 'a' && ch <= 'z' ? static_cast<char>(ch - 'a' + 'A') : ch;
        }
        if (end == std::string_view::npos) break;
        start = end + 3;
    }
    return label;
}
struct Panel final : std::enable_shared_from_this<Panel> {
    const AeLevelDiffService* service = Service();
    ae::Widget capture = ae::Button("Capture Baseline");
    ae::Widget choose = ae::Button("Open Baseline...");
    ae::Widget compare = ae::Button("Compare");
    ae::Widget cancel = ae::Button("Cancel");
    ae::Widget baseline = Caption("Baseline: none");
    ae::Widget current = Caption("Current: last saved Level");
    ae::Widget status = ae::Label("Capture a baseline or open an older saved Level.");
    ae::Widget summary = Caption("");
    ae::Widget search = ae::TextInput("", "Search names, components, or change types");
    ae::Widget clear = ae::Button("Clear");
    ae::Widget tools = ae::HBox(8);
    ae::Widget review = ae::HBox(12);
    ae::Widget empty = Caption("Capture the saved Level as a baseline, or open an older copy.");
    ae::Widget valueReader = ae::VBox(3);
    ae::Widget valueContent = ae::VBox(3);
    ae::Widget filter = ae::Combo({"All changes", "Added", "Removed", "Changed", "Unmatched"});
    ae::Widget leftCaption = Caption("Objects");
    ae::Widget rightTitle = ae::Label("Before / After");
    ae::Widget rightCaption = Caption("Choose an object to inspect its changes.");
    ae::Widget select = ae::Button("Select in Level");
    ae::Widget feedback = Caption("");
    ae::Table objects;
    ae::Table details;
    AeLevelDiffState state{};
    std::vector<AeLevelDiffRow> rows;
    std::vector<std::string> keys;
    std::vector<std::uint32_t> visible;
    std::vector<AeLevelDiffField> changes;
    std::optional<std::uint32_t> selected;
    std::string query;
    int category = 0;
    bool rebuilding = false;
    bool updatingFilters = false;
    std::chrono::steady_clock::time_point nextPoll{};

    void Action(AeResult (*call)(const AeHost*)) {
        feedback.Text("");
        const auto result = call(ae::Plugin::Host());
        if (result != AE_OK) {
            feedback.Text(result == AE_ERR_BUSY ? "Wait for the current read, or return to Edit mode." :
                          result == AE_ERR_NOT_FOUND ? "Save a Level and set a baseline first." : "Could not complete that action.");
        }
        nextPoll = {};
        Poll();
    }
    void Poll() {
        const auto now = std::chrono::steady_clock::now();
        if (!service || now < nextPoll) return;
        nextPoll = now + std::chrono::milliseconds(130);
        AeLevelDiffState latest{};
        latest.structSize = sizeof(latest);
        if (service->state(ae::Plugin::Host(), &latest) != AE_OK) return;
        const bool updateRows = latest.revision != state.revision || latest.phase != state.phase;
        if (!updateRows && latest.dirty == state.dirty && latest.stale == state.stale &&
            latest.canRead == state.canRead && std::string_view(latest.message) == state.message) return;
        state = latest;
        const bool loading = state.phase == AE_LEVEL_DIFF_LOADING;
        const bool done = state.phase == AE_LEVEL_DIFF_DONE;
        capture.Enabled(state.canRead && !loading);
        choose.Enabled(state.canRead && !loading);
        compare.Enabled(state.canRead && state.baseline[0] && !loading);
        cancel.Visible(loading);
        baseline.Text(state.baseline[0] ? std::string("Baseline: ") + state.baseline : "Baseline: none");
        current.Text(std::string("Current: ") + (state.current[0] ? state.current : "Level not active") +
                     (state.dirty ? "  |  Unsaved edits excluded" : "  |  Last saved only"));
        status.Color(state.stale ? "accent" : state.phase == AE_LEVEL_DIFF_ERROR ? "error" : "text");
        tools.Visible(done && state.rows != 0);
        review.Visible(done && state.rows != 0);
        empty.Visible(!done || state.rows == 0);
        if (done) empty.Text("The saved versions match. Save a new edit and compare again.");
        else if (loading) empty.Text("Preparing saved Level data in the background.");
        else if (!state.canRead) empty.Text("Open and save a Level in Edit mode to start.");
        else if (state.baseline[0]) empty.Text("Compare when your current saved version is ready.");
        else empty.Text("Tip: capture a baseline before changing the Level.");
        if (state.stale) status.Text("A newer save is on disk. Compare again before selecting.");
        else if (state.message[0]) status.Text(state.message);
        else if (done) status.Text(state.rows ? "Saved changes ready to review." : "No differences found.");
        else if (state.baseline[0]) status.Text("Baseline ready. Save changes to the Level, then Compare.");
        else status.Text("Capture a baseline or open an older saved Level.");
        const auto total = state.added + state.removed + state.changed + state.unmatched;
        std::string counts;
        if (done) {
            counts = std::to_string(state.added) + " added   /   " + std::to_string(state.removed) +
                " removed   /   " + std::to_string(state.changed) + " changed   /   " +
                std::to_string(state.unmatched) + " unmatched";
            if (state.rows < total) counts += "   |   Showing first " + std::to_string(state.rows);
        } else {
            counts = "Saved files only. Rename pairs are not guessed.";
        }
        summary.Text(counts);
        if (updateRows) {
            rows.clear();
            keys.clear();
            for (std::uint32_t i = 0; i < state.rows; ++i) {
                AeLevelDiffRow row{};
                row.structSize = sizeof(row);
                if (service->row(ae::Plugin::Host(), state.revision, i, &row) != AE_OK) break;
                auto name = std::string(row.name);
                std::ranges::replace(name, '_', ' ');
                keys.push_back(LevelDiffReview::Fold(std::string(row.name) + " " + name + " " + row.components +
                    " " + DisplayProperty(row.components) + " " + Kind(row.kind)));
                rows.push_back(row);
            }
            Filter(true);
        } else {
            UpdateSelect();
        }
    }
    void Filter(bool newReport = false) {
        const auto previous = newReport ? std::nullopt : selected;
        rebuilding = true;
        visible.clear();
        const auto terms = LevelDiffReview::Terms(query);
        for (std::uint32_t i = 0; i < rows.size(); ++i) {
            if ((category == 0 || static_cast<std::uint32_t>(category) == rows[i].kind) &&
                LevelDiffReview::Matches(keys[i], terms)) visible.push_back(i);
        }
        objects.Selected(-1);
        objects.Rows(static_cast<int>(visible.size())).Refresh();
        auto pick = visible.end();
        if (previous) pick = std::ranges::find(visible, *previous);
        if (pick == visible.end() && visible.size() == 1U) pick = visible.begin();
        if (newReport && pick == visible.end() && !visible.empty()) {
            pick = std::ranges::find_if(visible, [&](auto i) { return rows[i].kind == AE_LEVEL_DIFF_CHANGED; });
            if (pick == visible.end()) pick = visible.begin();
        }
        const auto next = pick == visible.end() ? std::nullopt : std::optional(*pick);
        if (next) objects.Selected(static_cast<int>(pick - visible.begin()));
        rebuilding = false;
        clear.Enabled(!query.empty() || category != 0);
        leftCaption.Text(visible.empty() && !rows.empty() ? "No matching objects" :
                         "Objects  |  " + std::to_string(visible.size()) + " of " + std::to_string(rows.size()));
        if (!next || next != selected || newReport) Show(next);
    }
    void ClearFilters() {
        updatingFilters = true;
        query.clear();
        category = 0;
        search.Text("");
        filter.Selected(0);
        updatingFilters = false;
        Filter();
    }
    void Pick() {
        if (rebuilding) return;
        const auto indexes = objects.Selection();
        if (indexes.size() != 1 || indexes.front() < 0 || static_cast<std::size_t>(indexes.front()) >= visible.size()) {
            Show(std::nullopt);
            return;
        }
        const auto object = visible[static_cast<std::size_t>(indexes.front())];
        if (selected != object) Show(object);
    }
    void Show(std::optional<std::uint32_t> object) {
        selected = object;
        changes.clear();
        feedback.Text("");
        if (object) {
            const auto& row = rows[*object];
            rightTitle.Text(row.name).Tooltip(row.name);
            std::string note = Kind(row.kind);
            if (row.kind == AE_LEVEL_DIFF_UNMATCHED) note += "  |  No reliable one-to-one match";
            if (row.omitted) note += "  |  Detail limit reached";
            note += "  |  " + std::to_string(row.fields) + (row.fields == 1 ? " detail" : " details");
            rightCaption.Text(note);
            for (std::uint32_t i = 0; i < row.fields; ++i) {
                AeLevelDiffField field{};
                field.structSize = sizeof(field);
                if (service->field(ae::Plugin::Host(), state.revision, *object, i, &field) == AE_OK) changes.push_back(field);
            }
        } else {
            rightTitle.Text("Before / After").Tooltip("");
            rightCaption.Text(visible.empty() && !rows.empty() ? "No results for these filters." :
                              "Choose an object to inspect its changes.");
        }
        details.Selected(-1);
        details.Rows(static_cast<int>(changes.size())).Refresh();
        InspectField();
        UpdateSelect();
    }
    void InspectField() {
        valueContent.Clear();
        const auto indexes = details.Selection();
        if (indexes.size() != 1 || indexes.front() < 0 ||
            static_cast<std::size_t>(indexes.front()) >= changes.size()) {
            valueReader.Visible(false);
            return;
        }
        const auto& field = changes[static_cast<std::size_t>(indexes.front())];
        const auto property = DisplayProperty(field.property);
        valueContent.Add(ae::Label(property).Font("semibold").Tooltip(property));
        auto values = ae::HBox(12);
        const auto column = [](const char* title, const std::string& value) {
            auto box = ae::VBox(2);
            box.Add(Caption(title));
            for (const auto& line : LevelDiffReview::PreviewLines(value, 32)) {
                box.Add(ae::Label(line).Tooltip(value));
            }
            return box;
        };
        values.Add(column("Before", field.before), ae::Slot::Fill())
              .Add(column("After", field.after), ae::Slot::Fill());
        valueContent.Add(values);
        valueReader.Visible(true);
    }
    void UpdateSelect() {
        const bool possible = selected && rows[*selected].canSelect;
        select.Visible(possible).Enabled(possible && !state.dirty && !state.stale);
        select.Tooltip(state.dirty ? "Save or discard unsaved edits before selecting." :
                       state.stale ? "Compare the current saved version again first." :
                       "Select the matching live object without changing the Level.");
    }
    void Select() {
        if (!selected) return;
        const auto result = service->select(ae::Plugin::Host(), state.revision, *selected);
        feedback.Text(result == AE_OK ? "Selected in Level Editor." : result == AE_ERR_BUSY ?
                      "Save edits or compare the latest saved Level first." : "No unique live object could be verified.");
    }
    ae::Widget Build() {
        const auto weak = weak_from_this();
        auto body = ae::VBox(10).Padding(16);
        auto header = ae::HBox(8);
        auto title = ae::VBox(3);
        title.Add(ae::Label("Level Diff").Font("title")).Add(Caption("Saved Level comparison  /  Read-only"));
        header.Add(title, ae::Slot::Fill());
        capture.FixedWidth(130).OnClick([weak] { if (auto p = weak.lock()) p->Action(p->service->capture); });
        choose.FixedWidth(130).OnClick([weak] { if (auto p = weak.lock()) p->Action(p->service->choose); });
        compare.FixedWidth(95).Style(1).OnClick([weak] { if (auto p = weak.lock()) p->Action(p->service->compare); });
        cancel.FixedWidth(72).Visible(false).OnClick([weak] { if (auto p = weak.lock()) p->Action(p->service->cancel); });
        header.Add(capture).Add(choose).Add(compare).Add(cancel);
        body.Add(header);
        auto context = ae::Panel().Padding(10);
        auto labels = ae::VBox(4);
        labels.Add(baseline).Add(current).Add(status.Font("semibold")).Add(summary);
        body.Add(context.Add(labels));
        search.OnChanged([weak](const ae::Event& event) {
            if (auto p = weak.lock(); p && !p->updatingFilters && p->query != event.text) { p->query = event.text; p->Filter(); }
        });
        filter.FixedWidth(150).OnChanged([weak](const ae::Event& event) {
            if (auto p = weak.lock(); p && !p->updatingFilters && event.row >= 0 && event.row <= 4) { p->category = event.row; p->Filter(); }
        });
        clear.FixedWidth(66).Enabled(false).Tooltip("Clear search text and the change filter.")
            .OnClick([weak] { if (auto p = weak.lock()) p->ClearFilters(); });
        tools.Add(search, ae::Slot::Fill()).Add(filter).Add(clear).Visible(false);
        body.Add(tools).Add(empty);
        objects.Columns({{"name", "Object", 180, 90}, {"kind", "Change", 94, 65}}).Sortable(false)
            .Cells([weak](int row, int col) -> std::string {
                const auto p = weak.lock();
                if (!p || row < 0 || static_cast<std::size_t>(row) >= p->visible.size()) return {};
                const auto& object = p->rows[p->visible[static_cast<std::size_t>(row)]];
                return col == 0 ? object.name : Kind(object.kind);
            }).OnSelect([weak] { if (const auto p = weak.lock()) p->Pick(); });
        details.Columns({{"property", "Component / Property", 202, 90}, {"before", "Before", 174, 66},
                         {"after", "After", 174, 66}}).Sortable(false)
            .Cells([weak](int row, int col) -> std::string {
                const auto p = weak.lock();
                if (!p || row < 0 || static_cast<std::size_t>(row) >= p->changes.size()) return {};
                const auto& field = p->changes[static_cast<std::size_t>(row)];
                return col == 0 ? DisplayProperty(field.property) : col == 1 ? field.before : field.after;
            }).OnSelect([weak] { if (auto p = weak.lock()) p->InspectField(); });
        auto left = ae::VBox(5);
        left.FixedWidth(292).Add(leftCaption).Add(objects, ae::Slot::Fill());
        auto right = ae::VBox(5);
        right.Add(rightTitle.Font("semibold")).Add(rightCaption).Add(details, ae::Slot::Fill());
        valueReader.Visible(false).FixedHeight(108).Add(ae::Separator());
        valueReader.Add(ae::Scroll().Add(valueContent), ae::Slot::Fill());
        right.Add(valueReader);
        review.Add(left).Add(right, ae::Slot::Fill()).Visible(false);
        body.Add(review, ae::Slot::Fill());
        auto footer = ae::HBox(8);
        footer.Add(feedback, ae::Slot::Fill());
        select.FixedWidth(145).Visible(false).OnClick([weak] { if (const auto p = weak.lock()) p->Select(); });
        footer.Add(select);
        body.Add(ae::Separator()).Add(footer);
        capture.Enabled(false); compare.Enabled(false); choose.Enabled(false);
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
    if (!panel->service) return;
    const std::weak_ptr<Panel> weak = panel;
    ae::WindowSpec spec;
    spec.title = "Level Diff";
    spec.width = 940;
    spec.height = 568;
    spec.body = panel->Build();
    spec.onFrame = [weak] { if (const auto p = weak.lock()) p->Poll(); };
    spec.onCloseRequested = [weak] { if (weak.lock() == g_panel) Close(); };
    g_window = ae::Window::Open(std::move(spec));
    if (g_window) g_panel = std::move(panel);
}
int Initialize() {
    if (!ae::Plugin::Windows() || !ae::Plugin::Ui() || !Service()) return 0;
    return ae::AddMenuItem(AE_LEVEL_DIFF_MENU, Open) ? 0 : 1;
}
} // namespace
AE_DEFINE_PLUGIN("ae.leveldiff", "Level Diff", 0U, 2U, 0U, kCapabilities, Initialize, Close)
