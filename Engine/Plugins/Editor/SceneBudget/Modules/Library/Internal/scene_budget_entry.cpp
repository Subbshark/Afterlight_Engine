// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_level_assets.h"
#include "ae_plugin.hpp"
#include "scene_budget_rating.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

const char* const kCapabilities[] = {
    AE_CAPABILITY_EDITOR_UI, AE_CAPABILITY_EDITOR_WINDOWS, AE_CAPABILITY_EDITOR_LEVEL_ASSETS,
};
constexpr std::size_t kPageSize = 12;
ae::Window window;

const AeLevelAssetsService* LevelAssets() {
    const auto* host = ae::Plugin::Host();
    const auto* service = host && host->getService
        ? static_cast<const AeLevelAssetsService*>(host->getService(host, AE_SERVICE_LEVEL_ASSETS)) : nullptr;
    if (!service || service->header.version < 1U || service->header.structSize < sizeof(*service) ||
        !service->begin || !service->poll || !service->cancel || !service->selectOwner) return nullptr;
    return service;
}

ae::Widget Caption(const std::string& text) {
    auto label = ae::Label(text);
    label.Font("small").Color("dim");
    return label;
}

std::string Name(std::string_view p) {
    const auto separator = p.find_last_of("/\\");
    return std::string(separator == p.npos ? p : p.substr(separator + 1));
}

std::string Count(std::uint64_t n) {
    std::string value = std::to_string(n);
    for (std::size_t i = value.size(); i > 3; i -= 3) value.insert(i - 3, ",");
    return value;
}

std::string StoredSize(std::uint64_t bytes) {
    if (bytes == 0U) return "size unavailable";
    char size[48]{};
    if (bytes < 1024ULL * 1024ULL) {
        std::snprintf(size, sizeof(size), "%.1f KiB stored", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(size, sizeof(size), "%.1f MiB stored", static_cast<double>(bytes) / (1024.0 * 1024.0));
    }
    return size;
}

struct Panel final : std::enable_shared_from_this<Panel> {
    const AeLevelAssetsService* service = LevelAssets();
    ae::Widget scan = ae::Button("Scan Current Level");
    ae::Widget cancel = ae::Button("Cancel");
    ae::Widget status = ae::Label("Ready to scan the saved Level");
    ae::Widget coverage = Caption("Read-only. Unsaved edits are excluded.");
    ae::Widget preset = ae::Combo({"Compatibility", "Mobile", "Forward+"}, 1);
    ae::Widget filter = ae::Combo({"All assets", "Meshes", "Textures", "Over budget"}, 0);
    ae::Widget thresholds = Caption("");
    ae::Widget list = ae::VBox(0.0);
    ae::Widget feedback = Caption("");
    ae::Widget listing = Caption("No report");
    ae::Widget prev = ae::Button("Previous");
    ae::Widget next = ae::Button("Next");
    std::uint64_t pending = 0U, activeScan = 0U;
    std::vector<AeLevelAssetRow> storage;
    AeLevelAssetReport report{};
    std::size_t profile = 1, page = 0;
    SceneBudget::Filter selection = SceneBudget::Filter::All;

    void RefreshThresholds() {
        const auto& p = SceneBudget::profiles[profile];
        thresholds.Text(std::string(p.name) + " review: " + Count(p.trianglesPerAsset) +
                        " placed tris per mesh asset  /  " + std::to_string(p.textureEdge) + " px texture edge");
    }
    void SetWorking(bool working) {
        scan.Enabled(!working && service != nullptr);
        cancel.Visible(working);
    }
    void Cancel(bool closing = false) {
        if (service && pending) service->cancel(ae::Plugin::Host(), std::exchange(pending, 0U));
        if (service && activeScan) service->cancel(ae::Plugin::Host(), std::exchange(activeScan, 0U));
        if (closing) return;
        SetWorking(false);
        status.Text("Scan canceled").Color("dim");
        coverage.Text("No files were changed.");
    }
    void Scan() {
        if (!service || pending) return;
        if (activeScan) service->cancel(ae::Plugin::Host(), std::exchange(activeScan, 0U));
        report = {};
        page = 0U;
        list.Clear();
        feedback.Text("");
        listing.Text("No report");
        prev.Enabled(false);
        next.Enabled(false);
        std::uint64_t id = 0;
        const AeResult start = service->begin(ae::Plugin::Host(), &id);
        if (start != AE_OK || id == 0U) {
            status.Text("Could not start scan").Color("error");
            coverage.Text("Open a saved Level in Edit mode, or wait for the other scan to finish.");
            return;
        }
        pending = id;
        SetWorking(true);
        status.Text("Scanning saved Level…").Color("accent");
        coverage.Text("Reading asset headers, not loading meshes or texture pixels.");
    }
    void Poll() {
        if (!pending) return;
        AeLevelAssetReport data{};
        data.structSize = sizeof(data);
        auto result = service->poll(ae::Plugin::Host(), pending, &data, nullptr, 0U);
        if (result == AE_ERR_BUSY) return;
        if (result == AE_OK && data.state == AE_ASSET_DOCTOR_SCANNED && data.scanId == pending) {
            storage.resize(std::min(data.uniqueAssets, AE_LEVEL_ASSETS_MAX_ROWS));
            if (!storage.empty()) {
                result = service->poll(ae::Plugin::Host(), pending, &data, storage.data(),
                                       static_cast<std::uint32_t>(storage.size()));
                if (result == AE_ERR_BUSY) return;
            }
        }
        const auto completed = std::exchange(pending, 0U);
        SetWorking(false);
        if (result != AE_OK || data.state != AE_ASSET_DOCTOR_SCANNED || data.scanId != completed) {
            service->cancel(ae::Plugin::Host(), completed);
            status.Text(result == AE_ERR_NOT_FOUND ? "Level changed during scan" : "Level could not be inspected").Color("error");
            coverage.Text(data.state == AE_ASSET_DOCTOR_LEVEL_TOO_LARGE ? "The saved Level exceeds the 16 MiB limit." :
                          "Open or save a supported Level and scan again. No files were changed.");
            return;
        }
        activeScan = completed;
        report = data;
        storage.resize(std::min<std::size_t>(data.writtenRows, storage.size()));
        Render();
    }
    void Render() {
        RefreshThresholds();
        if (!activeScan) return;
        const auto& p = SceneBudget::profiles[profile];
        std::size_t over = 0, unknown = 0;
        for (const auto& a : storage) {
            if (!SceneBudget::Known(a)) ++unknown;
            else if (SceneBudget::Score(a, p) > 1.0) ++over;
        }
        status.Text(std::string(report.levelName) + "  /  " + Count(report.uniqueAssets) + " unique assets  /  " +
                    Count(over) + " above review threshold").Color(over ? "warning" : "text");
        std::string context = "Saved version only  /  " + Count(unknown) + " metrics unavailable";
        if (report.uninspectedMaterials) context += "  /  " + Count(report.uninspectedMaterials) + " material slots not inspected";
        if (report.uniqueAssets > storage.size()) context += "  /  Results limited";
        if (report.unsavedEdits) context += "  /  Save to select objects";
        coverage.Text(context);
        const auto ids = SceneBudget::Rank(storage, p, selection);
        const auto pages = ids.empty() ? 1U : (ids.size() + kPageSize - 1U) / kPageSize;
        page = std::min(page, pages - 1U);
        const auto first = page * kPageSize;
        const auto last = std::min(ids.size(), first + kPageSize);
        prev.Enabled(page > 0U);
        next.Enabled(page + 1U < pages);
        listing.Text(ids.empty() ? "No assets match this filter" :
                     Count(first + 1U) + "–" + Count(last) + " of " + Count(ids.size()));
        list.Clear();
        auto results = ae::VBox(6.0);
        const std::weak_ptr<Panel> weak = weak_from_this();
        for (auto pos = first; pos < last; ++pos) {
            const auto rowIndex = ids[pos];
            const auto& a = storage[rowIndex];
            const bool mesh = a.kind == AE_ASSET_KIND_MESH;
            const bool known = SceneBudget::Known(a);
            const bool warning = SceneBudget::Score(a, p) > 1.0;
            auto card = ae::Panel();
            card.Padding(8.0);
            auto line = ae::HBox(6.0);
            auto text = ae::VBox(3.0);
            const std::string title = a.path[0] ? Name(a.path) : "Asset " + std::to_string(a.guid);
            auto headline = ae::Label(std::string(mesh ? "Mesh  /  " : "Texture  /  ") + title);
            headline.Font("semibold").Tooltip(a.path);
            text.Add(headline);
            const std::string measured = !known ? "Metrics unavailable"
                : mesh ? Count(SceneBudget::TrianglesInLevel(a)) + " placed tris (" + Count(a.triangles) + " per mesh)"
                       : Count(a.width) + " × " + Count(a.height) + " px";
            auto stats = Caption(measured + "  /  " + StoredSize(a.storedBytes) +
                                 "  /  " + Count(a.references) + (mesh ? " uses" : " bindings"));
            if (warning) stats.Color("warning");
            text.Add(stats);
            if (a.name[0]) text.Add(Caption(std::string("Referring object: ") + a.name));
            line.Add(text, ae::Slot::Fill());
            if (a.flags & AE_LEVEL_ASSETS_CAN_SELECT) {
                auto select = ae::Button("Select");
                select.Tooltip("Select the verified referring object in the Level Editor.").OnClick(
                    [weak, id = activeScan, rowIndex] {
                        if (const auto p = weak.lock(); p && p->activeScan == id) {
                            const auto result = p->service->selectOwner(ae::Plugin::Host(), id,
                                                                         static_cast<std::uint32_t>(rowIndex));
                            p->feedback.Text(result == AE_OK ? "Object selected." :
                                "Object changed or is ambiguous. Save and rescan, or find it by name in the Outliner.");
                        }
                    });
                line.Add(select, ae::Slot::Aligned(AE_ALIGN_END, AE_ALIGN_CENTER));
            }
            card.Add(line);
            results.Add(card);
        }
        if (ids.empty()) results.Add(Caption("Try All assets or another budget preset."));
        list.Add(ae::Scroll().Add(results), ae::Slot::Fill());
    }
};

std::shared_ptr<Panel> panel;

void Close() {
    auto closing = std::exchange(window, ae::Window{});
    if (auto p = std::exchange(panel, {})) p->Cancel(true);
    closing.Close();
}

void Open() {
    if (window) { window.Focus(); return; }
    auto p = std::make_shared<Panel>();
    const std::weak_ptr<Panel> weak = p;
    auto body = ae::VBox(9.0);
    body.Padding(12.0);
    auto title = ae::Label("Scene Budget");
    title.Font("title");
    body.Add(title).Add(Caption("Saved Level estimates, not measured FPS, draw calls, or GPU memory."));
    auto scanRow = ae::HBox(6.0);
    p->scan.OnClick([weak] { if (const auto p = weak.lock()) p->Scan(); });
    p->cancel.Visible(false).OnClick([weak] { if (const auto p = weak.lock()) p->Cancel(); });
    scanRow.Add(p->scan).Add(p->cancel);
    body.Add(scanRow).Add(p->status).Add(p->coverage);
    auto options = ae::HBox(6.0);
    p->preset.OnChanged([weak](const ae::Event& e) {
        if (const auto p = weak.lock(); p && e.row >= 0 && static_cast<std::size_t>(e.row) < SceneBudget::profiles.size()) {
            p->profile = static_cast<std::size_t>(e.row);
            p->page = 0;
            p->Render();
        }
    });
    p->filter.OnChanged([weak](const ae::Event& e) {
        if (const auto p = weak.lock(); p && e.row >= 0 && e.row <= 3) {
            p->selection = static_cast<SceneBudget::Filter>(e.row);
            p->page = 0;
            p->Render();
        }
    });
    options.Add(p->preset, ae::Slot::Fill()).Add(p->filter, ae::Slot::Fill());
    p->RefreshThresholds();
    body.Add(options).Add(p->thresholds).Add(p->list, ae::Slot::Fill()).Add(p->feedback);
    auto footer = ae::HBox(6.0);
    p->prev.Enabled(false).OnClick([weak] {
        if (const auto p = weak.lock(); p && p->page) { --p->page; p->Render(); }
    });
    p->next.Enabled(false).OnClick([weak] {
        if (const auto p = weak.lock()) { ++p->page; p->Render(); }
    });
    footer.Add(p->listing, ae::Slot::Fill()).Add(p->prev).Add(p->next);
    body.Add(footer);
    if (!p->service) {
        p->SetWorking(false);
        p->status.Text("This editor does not provide saved Level inspection.").Color("error");
    }
    ae::WindowSpec spec;
    spec.title = "Scene Budget";
    spec.width = 700;
    spec.height = 530;
    spec.body = body;
    spec.onFrame = [weak] { if (const auto p = weak.lock()) p->Poll(); };
    spec.onCloseRequested = [weak] { if (const auto p = weak.lock(); p && p == panel) Close(); };
    window = ae::Window::Open(std::move(spec));
    if (window) panel = std::move(p);
}

int Initialize() {
    if (!ae::Plugin::Ui() || !ae::Plugin::Windows()) return 0;
    return ae::AddMenuItem("Tools/Scene Budget", Open) ? 0 : 1;
}

} // namespace

AE_DEFINE_PLUGIN("ae.scenebudget", "Scene Budget", 0U, 1U, 0U, kCapabilities, Initialize, Close)
