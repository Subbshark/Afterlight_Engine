// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_plugin.hpp"
#include "input_lab_monitor.h"

#include <memory>

namespace {

const char* const kCapabilities[] = {
    AE_CAPABILITY_EDITOR_UI, AE_CAPABILITY_EDITOR_WINDOWS, AE_CAPABILITY_EDITOR_LEVEL_PANEL,
    AE_CAPABILITY_EDITOR_PLAY_INPUT,
};

template<class T>
const T* Service(const char* id) {
    const auto* host = ae::Plugin::Host();
    const auto* table = host && host->getService ? static_cast<const T*>(host->getService(host, id)) : nullptr;
    return table && table->header.version >= 1U && table->header.structSize >= sizeof(T) ? table : nullptr;
}

struct Panel {
    const AePlayInputService* input = Service<AePlayInputService>(AE_SERVICE_PLAY_INPUT);
    ae::Widget body = ae::VBox(4.0);
    ae::Widget capture = ae::CheckBox("Capture Play");
    ae::Widget markers = ae::CheckBox("Markers");
    ae::Widget history = ae::CheckBox("Recent only");
    ae::Widget status = ae::Label("");
    ae::Table table;
    InputLab::Monitor monitor;
    std::vector<InputLab::Row> rows;
    std::string message;
    bool closing = false;
    bool wasLive = false;

    Panel() {
        auto bar = ae::HBox(6.0);
        capture.Tooltip("Read gameplay controls only while this tab and Play are active. No text is collected.");
        markers.Tooltip("Draw viewport contact rings during Play. Claimed contacts belong to the editor controller.");
        auto clear = ae::Button("Clear");
        clear.OnClick([this] { monitor.recent.clear(); monitor.dropped = 0; });
        auto close = ae::ToolButton("close", "Close Input Lab");
        close.OnClick([this] { closing = true; });
        bar.Add(capture).Add(markers).Add(history, ae::Slot::Fill()).Add(clear).Add(close);
        body.Padding(6.0).Add(bar);
        status.Font("small").Color("dim");
        body.Add(status);
        table.Columns({{"source", "Source", 112, 62}, {"code", "Control / action", 220, 94},
                       {"value", "Reading", 450, 104}}).Sortable(false);
        table.Cells([this](int row, int column) -> std::string {
            if (row < 0 || static_cast<std::size_t>(row) >= rows.size() || column < 0 || column >= 3) return {};
            return rows[row][column];
        });
        body.Add(table, ae::Slot::Fill());
        capture.Enabled(input && input->read);
        markers.Enabled(false);
        Idle();
    }

    void Display(const std::string& text, std::vector<InputLab::Row> next, bool live = false) {
        if (message != text) {
            message = text;
            status.Text(text).Color(live ? "success" : "dim");
        }
        if (rows != next) {
            const bool resize = rows.size() != next.size();
            rows = std::move(next);
            if (resize) table.Rows(static_cast<int>(rows.size()));
            table.Refresh();
        }
    }

    void Idle() {
        wasLive = false;
        markers.Enabled(false);
        monitor = {};
        if (!input || !input->read) {
            Display("Play input diagnostics are unavailable in this editor.", {});
            return;
        }
        Display("Capture is off. Enable Capture Play, then press Play.",
                {{"Controls", "Keyboard / pad", "Gameplay codes and device axes"},
                 {"Mapped", "Actions", "After contexts and consumption"},
                 {"Touch", "Viewport", "Contact IDs and positions when available"}});
    }

    void Frame(AeLevelPanelFrame& frame) {
        if (!frame.visible || !capture.IsChecked() || !input || !input->read) {
            if (!frame.visible) capture.Checked(false);
            Idle();
            return;
        }
        AePlayInputSnapshot sample{};
        sample.structSize = sizeof(sample);
        if (input->read(ae::Plugin::Host(), &sample) != AE_OK ||
            sample.controlCount > AE_PLAY_CONTROL_LIMIT || sample.actionCount > AE_PLAY_ACTION_LIMIT ||
            sample.contactCount > AE_PLAY_CONTACT_LIMIT || sample.touchEventCount > AE_PLAY_TOUCH_EVENT_LIMIT) {
            capture.Checked(false);
            monitor = {};
            Display("Play input is unavailable.", {});
            return;
        }
        if (sample.state != AE_PLAY_LIVE) {
            monitor.last.clear();
            if (sample.state == AE_PLAY_WAITING && wasLive) {
                capture.Checked(false);
                Idle();
                return;
            }
            std::vector<InputLab::Row> next;
            monitor.AppendRecent(next);
            Display(sample.state == AE_PLAY_WAITING ? "Armed. Start Play to inspect the Level viewport." :
                    "Suspended. Focus the Play viewport and release held keys.", std::move(next));
            return;
        }
        wasLive = true;
        markers.Enabled(sample.touchAvailable != 0);
        auto next = monitor.Live(sample, markers.IsChecked(), frame);
        if (history.IsChecked()) next.clear();
        monitor.AppendRecent(next);
        Display(sample.touchAvailable ? "Live    /    Viewport pixels    /    Claimed means editor control" :
                "Live    /    Pad axes show raw -> filtered    /    Mapped actions exclude gameplay fallbacks",
                std::move(next), true);
    }
};

std::unique_ptr<Panel> panel;
const AeLevelPanelService* docks = nullptr;

void Close() {
    if (panel && docks) docks->close(ae::Plugin::Host());
    panel.reset();
}

void Update(void*, AeLevelPanelFrame* frame) {
    if (panel && panel->closing) Close();
    else if (panel && frame && frame->structSize >= sizeof(*frame)) panel->Frame(*frame);
}

void Open() {
    if (!panel) panel = std::make_unique<Panel>();
    const AeLevelPanelDesc desc{sizeof(desc), "Input Lab", panel->body.Id(), Update, nullptr};
    if (docks->show(ae::Plugin::Host(), &desc) != AE_OK) panel.reset();
}

int Initialize() {
    docks = Service<AeLevelPanelService>(AE_SERVICE_LEVEL_PANEL);
    if (!ae::Plugin::Ui() || !ae::Plugin::Windows() || !docks || !docks->show || !docks->close) return 0;
    return ae::AddMenuItem("Tools/Input Lab", Open) ? 0 : 1;
}

} // namespace

AE_DEFINE_PLUGIN("ae.inputlab", "Input Lab", 0U, 1U, 0U, kCapabilities, Initialize, Close)
