// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "ae_plugin.hpp"
#include "ae_renderdiagnostics.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

namespace {

const char* const kCapabilities[] = {
    AE_CAPABILITY_EDITOR_UI,
    AE_CAPABILITY_EDITOR_WINDOWS,
    AE_CAPABILITY_EDITOR_RENDER_DIAGNOSTICS,
};

ae::Window g_window;

struct Labels final {
    ae::Widget status = ae::Label("Level Viewport");
    ae::Widget backend = ae::Label("");
    ae::Widget profile = ae::Label("");
    ae::Widget size = ae::Label("");
    ae::Widget reason = ae::Label("");
};

template <std::size_t N>
std::string DisplayText(const char (&text)[N]) {
    const auto* end = std::find(text, text + N, '\0');
    return end == text ? "Unknown" : std::string(text, end);
}

void Refresh(Labels& labels) {
    const auto* host = ae::Plugin::Host();
    const auto* service = static_cast<const AeRenderDiagnosticsService*>(
        host->getService(host, AE_SERVICE_RENDER_DIAGNOSTICS));
    AeLevelRenderSnapshot snapshot{};
    snapshot.structSize = sizeof(snapshot);
    if (service == nullptr || service->header.version < 1U ||
        service->header.structSize < sizeof(AeRenderDiagnosticsService) || service->readLevelViewport == nullptr) {
        labels.status.Text("Renderer diagnostics unavailable in this editor build.");
    } else if (const AeResult result = service->readLevelViewport(host, &snapshot); result == AE_OK) {
        labels.status.Text(snapshot.hasFrame != 0U ? "Level Viewport: Frame received" : "Level Viewport: No frame yet");
        labels.backend.Text("Backend: " + DisplayText(snapshot.requestedBackend) + " requested / " +
                            DisplayText(snapshot.activeBackend) + " active");
        labels.profile.Text("Profile: " + DisplayText(snapshot.requestedProfile) + " requested / " +
                            DisplayText(snapshot.effectiveProfile) + " effective");
        labels.size.Text(snapshot.hasFrame != 0U
                             ? "Viewport target: " + std::to_string(snapshot.width) + " x " +
                                   std::to_string(snapshot.height) + " px"
                             : "Viewport target: unavailable");
        labels.reason.Text(snapshot.profileFallbackReason[0] != '\0'
                               ? "Profile fallback: " + DisplayText(snapshot.profileFallbackReason)
                               : "");
        return;
    } else {
        labels.status.Text(result == AE_ERR_NOT_FOUND ? "Level Viewport: No frame yet" : "Renderer diagnostics unavailable.");
    }
    labels.backend.Text("");
    labels.profile.Text("");
    labels.size.Text("");
    labels.reason.Text("");
}

void ClosePanel() {
    std::exchange(g_window, ae::Window{}).Close();
}

void OpenPanel() {
    if (g_window) {
        g_window.Focus();
        return;
    }
    Labels labels;
    ae::Widget content = ae::VBox(8.0);
    content.Add(labels.status).Add(labels.backend).Add(labels.profile).Add(labels.size).Add(labels.reason);
    Refresh(labels);
    ae::Widget refresh = ae::Button("Refresh");
    refresh.OnClick([labels]() mutable { Refresh(labels); });
    content.Add(refresh);

    ae::WindowSpec spec;
    spec.title = "Render Debug Panel";
    spec.width = 580;
    spec.height = 300;
    spec.body = content;
    spec.onCloseRequested = ClosePanel;
    g_window = ae::Window::Open(std::move(spec));
}

int Initialize() {
    // A game process has no editor service. The plugin does nothing there.
    if (ae::Plugin::Windows() == nullptr || ae::Plugin::Ui() == nullptr) {
        return 0;
    }
    return ae::AddMenuItem("Window/Render Debug", OpenPanel) ? 0 : 1;
}

} // namespace

AE_DEFINE_PLUGIN("ae.renderdebug", "Render Debug Panel", 0U, 1U, 0U, kCapabilities, Initialize, ClosePanel)
