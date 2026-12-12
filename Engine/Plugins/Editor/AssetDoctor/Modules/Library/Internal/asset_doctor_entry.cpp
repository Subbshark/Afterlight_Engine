// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "ae_asset_doctor.h"
#include "ae_plugin.hpp"

#include <algorithm>
#include <cstdint>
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
        service->scanSavedLevel == nullptr || service->selectIssueObject == nullptr) {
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
    default: return "Asset could not be verified";
    }
}

struct Panel final : std::enable_shared_from_this<Panel> {
    const AeAssetDoctorService* service = Service();
    ae::Widget summary = ae::Label("Ready to scan");
    ae::Widget detail = Caption("Scans the active saved level. Unsaved edits are not included.");
    ae::Widget feedback = Caption("");
    ae::Widget results = ae::VBox(8.0);

    void Scan() {
        results.Clear();
        feedback.Text("");
        if (service == nullptr) {
            summary.Text("Service unavailable").Color("error");
            detail.Text("Use the editor build that includes Asset Doctor.");
            return;
        }
        std::vector<AeAssetDoctorIssue> issues(AE_ASSET_DOCTOR_MAX_ROWS);
        AeAssetDoctorSummary info{};
        info.structSize = sizeof(info);
        const auto result = service->scanSavedLevel(ae::Plugin::Host(), &info, issues.data(),
                                                     static_cast<std::uint32_t>(issues.size()));
        if (result != AE_OK) {
            summary.Text(result == AE_ERR_BUSY ? "Switch to the Level Editor in Edit mode" : "Scan failed").Color("error");
            detail.Text("No files were changed.");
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
        default:
            summary.Text("Unsupported or invalid saved level").Color("error");
            detail.Text("No results were reported.");
            return;
        }

        const std::string level = info.levelName;
        const std::string scanned = std::to_string(info.referenceCount) + " supported references checked";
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
        } else if (info.issueCount > info.writtenRows) {
            feedback.Text("Showing the first " + std::to_string(info.writtenRows) + " issues.");
        }

        const std::weak_ptr<Panel> weak = weak_from_this();
        const auto count = std::min(info.writtenRows, static_cast<std::uint32_t>(issues.size()));
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& issue = issues[i];
            auto card = ae::Panel();
            card.Padding(10.0);
            auto row = ae::HBox(10.0);
            auto text = ae::VBox(3.0);
            const std::string name = issue.objectName[0] != '\0' ? issue.objectName : "Unnamed object";
            auto heading = ae::Label(name + "  /  " + issue.slot);
            heading.Font("semibold");
            const auto path = std::string(issue.assetPath);
            auto diagnostic = Caption(Reason(issue.reason) + "  ·  ID " + std::to_string(issue.assetGuid));
            if (!path.empty()) {
                diagnostic.Tooltip(path);
            }
            text.Add(heading).Add(diagnostic);
            row.Add(text, ae::Slot{}.Stretch(1.0F));
            if (info.unsavedEdits == 0U && issue.objectName[0] != '\0') {
                auto select = ae::Button("Select object");
                select.FixedWidth(120.0).OnClick([weak, scanId = info.scanId, i] {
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
    }
};

std::shared_ptr<Panel> g_panel;

void ClosePanel() {
    auto window = std::exchange(g_window, ae::Window{});
    g_panel.reset();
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
    auto scan = ae::Button("Scan Current Level");
    scan.FixedWidth(160.0).OnClick([weak] {
        if (const auto panel = weak.lock()) {
            panel->Scan();
        }
    });
    header.Add(scan, ae::Slot::Aligned(AE_ALIGN_END, AE_ALIGN_CENTER));
    body.Add(header);

    auto scanCard = ae::Panel();
    scanCard.Padding(12.0);
    auto info = ae::VBox(4.0);
    panel->summary.Font("semibold");
    info.Add(panel->summary).Add(panel->detail).Add(panel->feedback);
    scanCard.Add(info);
    body.Add(scanCard).Add(panel->results);

    auto scroll = ae::Scroll();
    scroll.Add(body);
    ae::WindowSpec spec;
    spec.title = "Asset Doctor";
    spec.width = 700;
    spec.height = 440;
    spec.body = scroll;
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

AE_DEFINE_PLUGIN("ae.assetdoctor", "Asset Doctor", 0U, 1U, 0U, kCapabilities, Initialize, ClosePanel)
