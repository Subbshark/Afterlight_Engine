// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "ae_plugin.hpp"
#include "ae_renderdiagnostics.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

namespace {

const char* const kCapabilities[] = {
    AE_CAPABILITY_EDITOR_UI,
    AE_CAPABILITY_EDITOR_WINDOWS,
    AE_CAPABILITY_EDITOR_RENDER_DIAGNOSTICS,
};

constexpr std::uint64_t kRefreshIntervalNs = 250'000'000U;
ae::Window g_window;

struct Readout final {
    std::string status;
    std::string statusColor;
    std::string hint;
    std::string backend;
    std::string backendRequest;
    std::string profile;
    std::string profileRequest;
    std::string target;
    std::string cpuRender;
    std::string detail;
    bool operator==(const Readout&) const = default;
};

template <std::size_t N>
std::string DisplayText(const char (&text)[N]) {
    const auto* end = std::find(text, text + N, '\0');
    return end == text ? "Unknown" : std::string(text, end);
}

std::string DisplayRenderTime(const AeLevelRenderSnapshot& snapshot) {
    if (snapshot.hasFrame == 0U || snapshot.structSize < sizeof(snapshot) || snapshot.cpuRenderNs == 0U) {
        return "Unavailable";
    }
    const double milliseconds = static_cast<double>(snapshot.cpuRenderNs) / 1'000'000.0;
    if (milliseconds < 0.01) {
        return "< 0.01 ms";
    }
    char text[32]{};
    const auto result = std::to_chars(text, text + sizeof(text), milliseconds, std::chars_format::fixed, 2);
    return result.ec == std::errc{} ? std::string(text, result.ptr) + " ms" : "Unavailable";
}

const AeRenderDiagnosticsService* FindDiagnostics(const AeHost* host) {
    if (host == nullptr || host->getService == nullptr) {
        return nullptr;
    }
    const auto* service = static_cast<const AeRenderDiagnosticsService*>(
        host->getService(host, AE_SERVICE_RENDER_DIAGNOSTICS));
    return service != nullptr && service->header.version >= 1U &&
                   service->header.structSize >= sizeof(AeRenderDiagnosticsService) &&
                   service->readLevelViewport != nullptr
               ? service : nullptr;
}

Readout ReadViewport(const AeRenderDiagnosticsService* service) {
    if (service == nullptr) {
        return {"Service unavailable", "error", "Update the editor and plugin together.",
                "Unavailable", "", "Unavailable", "", "Unavailable", "Unavailable", "This editor does not expose render diagnostics."};
    }

    AeLevelRenderSnapshot snapshot{};
    snapshot.structSize = sizeof(snapshot);
    const AeResult result = service->readLevelViewport(ae::Plugin::Host(), &snapshot);
    if (result == AE_ERR_NOT_FOUND) {
        return {"No viewport", "dim", "Open a level to start sampling.",
                "Unavailable", "", "Unavailable", "", "Unavailable", "Unavailable", "The Level Viewport is not attached."};
    }
    if (result != AE_OK) {
        return {"Read unavailable", "error", "No renderer data was returned.",
                "Unavailable", "", "Unavailable", "", "Unavailable", "Unavailable", "Try refreshing after the editor finishes loading."};
    }

    const bool hasFrame = snapshot.hasFrame != 0U;
    return {
        hasFrame ? "Frame received" : "Waiting for a frame",
        hasFrame ? "accent" : "dim",
        hasFrame ? "Level Viewport is producing frames." : "Bring the Level Viewport into view.",
        DisplayText(snapshot.activeBackend),
        "Requested: " + DisplayText(snapshot.requestedBackend),
        DisplayText(snapshot.effectiveProfile),
        "Requested: " + DisplayText(snapshot.requestedProfile),
        hasFrame ? std::to_string(snapshot.width) + " × " + std::to_string(snapshot.height) + " px" : "Unavailable",
        DisplayRenderTime(snapshot),
        snapshot.profileFallbackReason[0] != '\0'
            ? "Profile fallback: " + DisplayText(snapshot.profileFallbackReason)
            : "Target size is for the composited viewport, not the internal 3D resolution.",
    };
}

ae::Widget Caption(const std::string& text) {
    ae::Widget label = ae::Label(text);
    label.Font("small").Color("dim");
    return label;
}

struct Metric final {
    ae::Widget value = ae::Label("Unavailable");
    ae::Widget caption = Caption("");

    ae::Widget MakeCard(const std::string& title) {
        ae::Widget card = ae::Panel();
        card.Padding(13.0);
        ae::Widget body = ae::VBox(5.0);
        value.Font("semibold");
        body.Add(Caption(title)).Add(value).Add(caption);
        card.Add(body);
        return card;
    }
};

struct PanelState final {
    const AeRenderDiagnosticsService* service = FindDiagnostics(ae::Plugin::Host());
    bool live = true;
    std::uint64_t lastSample = 0U;
    Readout shown;
    Metric backend;
    Metric profile;
    Metric target;
    Metric cpuRender;
    ae::Widget status = ae::Label("");
    ae::Widget hint = Caption("");
    ae::Widget detail = Caption("");
    ae::Widget mode = Caption("LIVE");

    void Sample(const bool force) {
        const AeHost* host = ae::Plugin::Host();
        const std::uint64_t now = host->monotonicTimeNs != nullptr ? host->monotonicTimeNs(host) : 0U;
        if (!force && (!live || now == 0U || (now >= lastSample && now - lastSample < kRefreshIntervalNs))) {
            return;
        }
        lastSample = now;
        Readout next = ReadViewport(service);
        if (next == shown) {
            return;
        }
        const auto update = [](ae::Widget& label, const std::string& before, const std::string& after) {
            if (before != after) {
                label.Text(after);
            }
        };
        update(status, shown.status, next.status);
        if (shown.statusColor != next.statusColor) {
            status.Color(next.statusColor);
        }
        update(hint, shown.hint, next.hint);
        update(backend.value, shown.backend, next.backend);
        update(backend.caption, shown.backendRequest, next.backendRequest);
        update(profile.value, shown.profile, next.profile);
        update(profile.caption, shown.profileRequest, next.profileRequest);
        update(target.value, shown.target, next.target);
        update(cpuRender.value, shown.cpuRender, next.cpuRender);
        update(detail, shown.detail, next.detail);
        shown = std::move(next);
    }
};

std::shared_ptr<PanelState> g_panel;

void ClosePanel() {
    std::exchange(g_window, ae::Window{}).Close();
    g_panel.reset();
}

void OpenPanel() {
    if (g_window) {
        g_window.Focus();
        return;
    }

    auto state = std::make_shared<PanelState>();
    ae::Widget content = ae::VBox(14.0);
    content.Padding(18.0);

    ae::Widget header = ae::HBox(12.0);
    ae::Widget title = ae::VBox(3.0);
    ae::Widget heading = ae::Label("Level Viewport");
    heading.Font("title");
    title.Add(heading).Add(Caption("Renderer diagnostics  /  Read-only"));
    state->mode.Font("semibold").Color("accent");
    header.Add(title, ae::Slot{}.Stretch(1.0F));
    header.Add(state->mode, ae::Slot::Aligned(AE_ALIGN_END, AE_ALIGN_CENTER));
    content.Add(header);

    ae::Widget statusCard = ae::Panel();
    ae::Widget stateText = ae::VBox(4.0);
    statusCard.Padding(12.0);
    state->status.Font("semibold");
    stateText.Add(state->status).Add(state->hint);
    statusCard.Add(stateText);
    content.Add(statusCard);

    ae::Widget metrics = ae::HBox(8.0);
    metrics.Add(state->backend.MakeCard("ACTIVE BACKEND"), ae::Slot{}.Stretch(1.0F));
    metrics.Add(state->profile.MakeCard("EFFECTIVE PROFILE"), ae::Slot{}.Stretch(1.0F));
    state->target.caption.Text("Composited pixels");
    metrics.Add(state->target.MakeCard("VIEWPORT TARGET"), ae::Slot{}.Stretch(1.0F));
    state->cpuRender.caption.Text("Last frame · not GPU");
    state->cpuRender.value.Tooltip("Elapsed wall time inside the Level Viewport render call. May include driver waits; not GPU execution or total frame time.");
    metrics.Add(state->cpuRender.MakeCard("CPU RENDER"), ae::Slot{}.Stretch(1.0F));
    content.Add(metrics).Add(state->detail);

    ae::Widget actions = ae::HBox(10.0);
    ae::Widget live = ae::CheckBox("Auto-refresh", true);
    live.Tooltip("Sample the viewport four times per second while the panel is open.");
    ae::Widget refresh = ae::Button("Refresh now");
    refresh.FixedWidth(112.0).Tooltip("Sample once, even when auto-refresh is paused.");
    // Weak references avoid cycles between the window state and widgets with callbacks.
    const std::weak_ptr<PanelState> weak = state;
    live.OnChanged([weak](const ae::Event& event) {
        if (const auto panel = weak.lock()) {
            panel->live = event.value != 0.0F;
            panel->mode.Text(panel->live ? "LIVE" : "PAUSED").Color(panel->live ? "accent" : "dim");
            if (panel->live) {
                panel->Sample(true);
            }
        }
    });
    refresh.OnClick([weak] {
        if (const auto panel = weak.lock()) {
            panel->Sample(true);
        }
    });
    actions.Add(live, ae::Slot{}.Stretch(1.0F)).Add(refresh, ae::Slot::Aligned(AE_ALIGN_END, AE_ALIGN_CENTER));
    content.Add(ae::Separator()).Add(actions);

    ae::Widget scroll = ae::Scroll();
    scroll.Add(content);
    ae::WindowSpec spec;
    spec.title = "Render Debug Panel";
    spec.width = 680;
    spec.height = 368;
    spec.body = scroll;
    spec.onFrame = [weak] {
        if (const auto panel = weak.lock()) {
            panel->Sample(false);
        }
    };
    spec.onCloseRequested = [weak] {
        if (const auto panel = weak.lock(); panel && panel == g_panel) {
            ClosePanel();
        }
    };
    state->Sample(true);
    g_window = ae::Window::Open(std::move(spec));
    if (g_window) {
        g_panel = std::move(state);
    }
}

int Initialize() {
    if (ae::Plugin::Windows() == nullptr || ae::Plugin::Ui() == nullptr) {
        return 0;
    }
    return ae::AddMenuItem("Window/Render Debug", OpenPanel) ? 0 : 1;
}

} // namespace

AE_DEFINE_PLUGIN("ae.renderdebug", "Render Debug Panel", 0U, 3U, 0U, kCapabilities, Initialize, ClosePanel)
