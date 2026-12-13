// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "ae_asset_doctor.h"
#include "ae_plugin.hpp"
#include "asset_doctor_triage.h"

#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <span>
#include <string_view>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

const char* const kCapabilities[] = {AE_CAPABILITY_EDITOR_UI, AE_CAPABILITY_EDITOR_WINDOWS,
                                    AE_CAPABILITY_EDITOR_ASSET_DOCTOR};
ae::Window g_window;

const AeAssetDoctorService* Service() {
    const auto* host = ae::Plugin::Host();
    if (host == nullptr || host->getService == nullptr) {
        return nullptr;
    }
    const auto* service = static_cast<const AeAssetDoctorService*>(host->getService(host, AE_SERVICE_ASSET_DOCTOR));
    if (service == nullptr || service->header.version < 1U || service->header.structSize < sizeof(*service) ||
        service->beginScan == nullptr || service->pollScan == nullptr || service->cancelScan == nullptr ||
        service->selectIssueObject == nullptr) {
        return nullptr;
    }
    return service;
}

ae::Widget Caption(const std::string& content) {
    auto widget = ae::Label(content);
    widget.Font("small").Color("dim");
    return widget;
}

std::string Reason(const std::uint32_t code) {
    switch (code) {
    case AE_ASSET_DOCTOR_UNREGISTERED: return "Asset GUID is not registered";
    case AE_ASSET_DOCTOR_MISSING_FILE: return "Registered file is missing";
    case AE_ASSET_DOCTOR_UNREADABLE_FILE: return "Registered file path could not be verified";
    case AE_ASSET_DOCTOR_UNINSPECTED_MATERIAL: return "Material texture slots could not be inspected";
    default: return "Asset could not be verified";
    }
}

std::string NextStep(const AeAssetDoctorIssue& issue) {
    const bool texture = issue.textureSlot[0] != '\0';
    switch (issue.reason) {
    case AE_ASSET_DOCTOR_UNREGISTERED:
        return texture ? "Reassign the texture in the material, or reimport the original asset."
                       : "Reassign the asset in the Inspector, or reimport the original asset.";
    case AE_ASSET_DOCTOR_MISSING_FILE:
        return "Restore the file at its registered path, or reassign the asset.";
    case AE_ASSET_DOCTOR_UNREADABLE_FILE:
        return "Check that the registered path points to an accessible file.";
    case AE_ASSET_DOCTOR_UNINSPECTED_MATERIAL:
        return "Open the material to check its texture slots.";
    default:
        return "Check the asset reference in the Level Editor.";
    }
}

std::string FileName(std::string_view path) {
    const auto separator = path.find_last_of("/\\");
    return std::string(separator == std::string_view::npos ? path : path.substr(separator + 1U));
}

struct Panel final : std::enable_shared_from_this<Panel> {
    const AeAssetDoctorService* service = Service();
    ae::Widget summary = ae::Label("Ready to scan");
    ae::Widget detail = Caption("Scans the active saved level. Unsaved edits are not included.");
    ae::Widget feedback = Caption("");
    ae::Widget listHost = ae::VBox(0.0);
    ae::Widget filters = ae::HBox(8.0);
    ae::Widget search = ae::TextInput("", "Find object, asset, slot, or ID");
    ae::Widget kind = ae::Segmented({"All", "Direct", "Material textures"}, 0);
    ae::Widget clear = ae::Button("Clear");
    ae::Widget listing = Caption("Run a scan to see findings");
    ae::Widget previous = ae::Button("Previous");
    ae::Widget next = ae::Button("Next");

    AeAssetDoctorSummary report{};
    AssetDoctorTriage::Filter currentFilter = AssetDoctorTriage::Filter::All;
    std::size_t page = 0U;
    std::string query;
    std::vector<std::string> keys;
    std::vector<std::uint32_t> matches;

    ae::Widget scan = ae::Button("Scan Current Level");
    ae::Widget cancel = ae::Button("Cancel");
    std::uint64_t pending = 0U;
    std::vector<AeAssetDoctorIssue> issues = std::vector<AeAssetDoctorIssue>(AE_ASSET_DOCTOR_MAX_ROWS);

    void SetRunning(bool running) {
        scan.Enabled(!running);
        cancel.Visible(running);
    }

    void Cancel() {
        if (pending != 0U) {
            service->cancelScan(ae::Plugin::Host(), std::exchange(pending, 0U));
            SetRunning(false);
            summary.Text("Scan canceled").Color("dim");
            detail.Text("No files were changed.");
        }
    }

    void Scan() {
        report = {};
        keys.clear();
        matches.clear();
        page = 0U;
        listHost.Clear();
        filters.Visible(false);
        previous.Enabled(false);
        next.Enabled(false);
        listing.Text("No active report");
        feedback.Text("");
        if (service == nullptr) {
            summary.Text("Service unavailable").Color("error");
            detail.Text("Use the editor build that includes Asset Doctor.");
            return;
        }
        const auto result = service->beginScan(ae::Plugin::Host(), &pending);
        if (result != AE_OK) {
            summary.Text(result == AE_ERR_BUSY ? "Cannot start a scan yet" : "Scan failed").Color("error");
            detail.Text(result == AE_ERR_BUSY ? "Use Edit mode in the Level Editor, or retry after a canceled scan stops."
                                              : "No files were changed.");
            return;
        }
        SetRunning(true);
        summary.Text("Scanning saved level…").Color("accent");
        detail.Text("Checking level references and textures in assigned materials.");
    }

    void Poll() {
        if (pending == 0U) {
            return;
        }
        AeAssetDoctorSummary info{};
        info.structSize = sizeof(info);
        const auto result = service->pollScan(ae::Plugin::Host(), pending, &info, issues.data(),
                                             static_cast<std::uint32_t>(issues.size()));
        if (result == AE_ERR_BUSY) {
            return;
        }
        pending = 0U;
        SetRunning(false);
        if (result != AE_OK) {
            summary.Text(result == AE_ERR_NOT_FOUND ? "Level changed during scan" : "Scan failed").Color("error");
            detail.Text("Scan again to get a current report. No files were changed.");
            return;
        }
        switch (info.state) {
        case AE_ASSET_DOCTOR_NO_SAVED_LEVEL:
            summary.Text("No saved level").Color("dim");
            detail.Text("Save or open a level, then scan again.");
            return;
        case AE_ASSET_DOCTOR_UNREADABLE_LEVEL:
            summary.Text("Could not read the saved level").Color("error");
            detail.Text("Check that the file is available, then scan again.");
            return;
        case AE_ASSET_DOCTOR_LEVEL_TOO_LARGE:
            summary.Text("Saved level exceeds the 16 MiB scan limit").Color("error");
            detail.Text("No results were reported.");
            return;
        case AE_ASSET_DOCTOR_SCANNED:
            break;
        case AE_ASSET_DOCTOR_SCAN_FAILED:
            summary.Text("Could not finish the scan").Color("error");
            detail.Text("No files were changed. Try scanning again.");
            return;
        default:
            summary.Text("Unsupported or invalid saved level").Color("error");
            detail.Text("No results were reported.");
            return;
        }

        const std::string level = info.levelName;
        const std::string scanned = "Direct: " + std::to_string(info.referenceCount) + "  /  Materials: " +
                                    std::to_string(info.materialCount) + "  /  Textures: " +
                                    std::to_string(info.textureReferenceCount);
        if (info.referenceCount == 0U) {
            summary.Text("No supported references to check").Color("dim");
        } else if (info.issueCount == 0U) {
            summary.Text("No broken references found").Color("accent");
        } else {
            summary.Text(std::to_string(info.issueCount) + (info.issueCount == 1U ? " issue found" : " issues found")).Color("error");
        }
        detail.Text(level + "  /  " + scanned);
        if (info.unsavedEdits != 0U) {
            feedback.Text("Saved version only. Save or revert your edits, then rescan to select an object.");
        }
        report = info;
        const auto count = std::min(info.writtenRows, static_cast<std::uint32_t>(issues.size()));
        keys.reserve(count);
        for (std::uint32_t i = 0U; i < count; ++i) {
            keys.push_back(AssetDoctorTriage::SearchKey(issues[i]));
        }
        filters.Visible(!keys.empty());
        Refilter();
    }

    void Refilter() {
        page = 0U;
        matches = AssetDoctorTriage::MatchRows(std::span(issues).first(keys.size()), keys, currentFilter, query);
        RenderResults();
    }

    void ClearFilters() {
        query.clear();
        currentFilter = AssetDoctorTriage::Filter::All;
        search.Text("");
        kind.Selected(0);
        Refilter();
    }

    void RenderResults() {
        using AssetDoctorTriage::FindPage;
        listHost.Clear();
        const auto slice = FindPage(matches.size(), page);
        page = slice.number;
        previous.Enabled(page > 0U);
        next.Enabled(slice.end < matches.size());
        const bool limited = report.issueCount > keys.size();
        if (matches.empty()) {
            const std::string message = keys.empty() ? "No findings" : "No findings match your filters";
            listing.Text(message + (limited ? " in the retained rows" : ""));
            if (!keys.empty()) {
                listHost.Add(Caption("Try another search or clear the filters."));
            }
            return;
        }
        std::string range = std::to_string(slice.first + 1U) + "–" + std::to_string(slice.end) + " of " +
                            std::to_string(matches.size()) + " matching";
        if (limited) {
            range += "  /  First " + std::to_string(keys.size()) + " of " + std::to_string(report.issueCount) + " findings";
        }
        listing.Text(range);

        auto results = ae::VBox(7.0);

        const std::weak_ptr<Panel> weak = weak_from_this();
        for (std::size_t pos = slice.first; pos < slice.end; ++pos) {
            const auto i = matches[pos];
            const auto& issue = issues[i];
            auto card = ae::Panel();
            card.Padding(10.0);
            auto row = ae::HBox(10.0);
            auto text = ae::VBox(3.0);
            const std::string name = issue.objectName[0] != '\0' ? issue.objectName : "Unnamed object";
            auto heading = ae::Label(name + "  /  " + issue.slot);
            heading.Font("semibold");
            const auto path = std::string(issue.assetPath);
            const std::string location = path.empty() ? "ID " + std::to_string(issue.assetGuid) : FileName(path);
            auto diagnostic = Caption(Reason(issue.reason) + "  /  " + location);
            diagnostic.Tooltip((path.empty() ? std::string{} : path + "\n") + NextStep(issue));
            text.Add(heading);
            if (issue.textureSlot[0] != '\0') {
                auto chain = Caption(std::string(issue.materialName) + "  /  " + issue.textureSlot);
                chain.Tooltip(issue.materialPath);
                text.Add(chain);
            }
            text.Add(diagnostic);
            row.Add(text, ae::Slot{}.Stretch(1.0F));
            if (report.unsavedEdits == 0U && issue.objectName[0] != '\0') {
                auto select = ae::Button("Select object");
                select.FixedWidth(120.0).OnClick([weak, scanId = report.scanId, i] {
                    if (const auto panel = weak.lock()) {
                        switch (panel->service->selectIssueObject(ae::Plugin::Host(), scanId, i)) {
                        case AE_OK: panel->feedback.Text("Selected in the Level Editor."); break;
                        case AE_ERR_BUSY: panel->feedback.Text("Level changed. Save or revert edits and scan again."); break;
                        default: panel->feedback.Text("No unique matching object. Reopen or rescan the saved level."); break;
                        }
                    }
                });
                row.Add(select, ae::Slot::Aligned(AE_ALIGN_END, AE_ALIGN_CENTER));
            }
            card.Add(row);
            results.Add(card);
        }
        listHost.Add(ae::Scroll().Add(results), ae::Slot::Fill());
    }
};

std::shared_ptr<Panel> g_panel;

void ClosePanel() {
    auto window = std::exchange(g_window, ae::Window{});
    if (auto panel = std::exchange(g_panel, {})) {
        panel->Cancel();
    }
    window.Close();
}

void OpenPanel() {
    if (g_window) {
        g_window.Focus();
        return;
    }

    const auto panel = std::make_shared<Panel>();
    const std::weak_ptr<Panel> weak = panel;
    auto body = ae::VBox(12.0);
    body.Padding(18.0);

    auto header = ae::HBox(12.0);
    auto title = ae::VBox(3.0);
    auto name = ae::Label("Asset Doctor");
    name.Font("title");
    title.Add(name).Add(Caption("Saved level inspection  /  Read-only"));
    header.Add(title, ae::Slot{}.Stretch(1.0F));
    panel->scan.FixedWidth(160.0).OnClick([weak] {
        if (const auto panel = weak.lock()) {
            panel->Scan();
        }
    });
    panel->cancel.FixedWidth(76.0).Visible(false).OnClick([weak] {
        if (const auto panel = weak.lock()) {
            panel->Cancel();
        }
    });
    header.Add(panel->cancel, ae::Slot::Aligned(AE_ALIGN_END, AE_ALIGN_CENTER));
    header.Add(panel->scan, ae::Slot::Aligned(AE_ALIGN_END, AE_ALIGN_CENTER));
    body.Add(header);

    auto scanCard = ae::Panel();
    scanCard.Padding(12.0);
    auto info = ae::VBox(4.0);
    panel->summary.Font("semibold");
    info.Add(panel->summary).Add(panel->detail).Add(panel->feedback);
    scanCard.Add(info);
    body.Add(scanCard);
    panel->search.OnChanged([weak](const ae::Event& event) {
        if (const auto panel = weak.lock(); panel && panel->query != event.text) {
            panel->query = event.text;
            panel->Refilter();
        }
    });
    panel->kind.FixedWidth(250.0).OnChanged([weak](const ae::Event& event) {
        if (const auto panel = weak.lock(); panel && event.row >= 0 && event.row <= 2) {
            panel->currentFilter = static_cast<AssetDoctorTriage::Filter>(event.row);
            panel->Refilter();
        }
    });
    panel->clear.FixedWidth(60.0).OnClick([weak] {
        if (const auto panel = weak.lock()) {
            panel->ClearFilters();
        }
    });
    panel->filters.Add(panel->search, ae::Slot::Fill()).Add(panel->kind).Add(panel->clear).Visible(false);
    body.Add(panel->filters);
    body.Add(panel->listHost, ae::Slot::Fill());
    auto footer = ae::HBox(8.0);
    panel->previous.FixedWidth(84.0).Enabled(false).OnClick([weak] {
        if (const auto panel = weak.lock(); panel && panel->page > 0U) {
            --panel->page;
            panel->RenderResults();
        }
    });
    panel->next.FixedWidth(70.0).Enabled(false).OnClick([weak] {
        if (const auto panel = weak.lock()) {
            ++panel->page;
            panel->RenderResults();
        }
    });
    footer.Add(panel->listing, ae::Slot::Fill()).Add(panel->previous).Add(panel->next);
    body.Add(ae::Separator()).Add(footer);
    ae::WindowSpec spec;
    spec.title = "Asset Doctor";
    spec.width = 790;
    spec.height = 530;
    spec.body = body;
    spec.onFrame = [weak] {
        if (const auto panel = weak.lock()) {
            panel->Poll();
        }
    };
    spec.onCloseRequested = [weak] {
        if (const auto panel = weak.lock(); panel && panel == g_panel) {
            ClosePanel();
        }
    };
    g_window = ae::Window::Open(std::move(spec));
    if (g_window) {
        g_panel = panel;
    }
}

int Initialize() {
    if (ae::Plugin::Windows() == nullptr || ae::Plugin::Ui() == nullptr) {
        return 0;
    }
    return ae::AddMenuItem("Tools/Asset Doctor", OpenPanel) ? 0 : 1;
}

} // namespace

AE_DEFINE_PLUGIN("ae.assetdoctor", "Asset Doctor", 0U, 3U, 0U, kCapabilities, Initialize, ClosePanel)
