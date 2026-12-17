// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_level_panel.h"
#include "editor.h"
#include "editor_level_panel.h"
#include "engine_services.h"
#include "play_input_snapshot.h"
#include "plugin_host_context.h"
#include "plugin_services_editor.h"
#include "plugin_services_internal.h"
#include "prism/Tabs.h"

#if defined(__ANDROID__)
#include "android_glfw.h"
#endif

#include <algorithm>
#include <memory>
#include <thread>
#include <unordered_set>

namespace AE::PluginServices {
namespace {

using Context = Plugins::PluginHostContext;
using Frame = Editor::LevelPanelFrame;

struct Reader {
    const Context* owner = nullptr;
    const Frame* frame = nullptr;
    bool read = false;
    bool armed = false;

#if defined(__ANDROID__)
    PlayContacts contacts;
    static auto& Subscribers() {
        static std::unordered_set<Reader*> subscribers;
        return subscribers;
    }
    void Subscribe(const prism::Rect r) {
        if (contacts.left != r.x || contacts.top != r.y || contacts.width != r.w || contacts.height != r.h) {
            contacts = {};
            contacts.left = r.x;
            contacts.top = r.y;
            contacts.width = r.w;
            contacts.height = r.h;
        }
        if (Subscribers().insert(this).second && Subscribers().size() == 1U) {
            Window::SetAndroidGlfwContactObserver([](const auto& before, const auto& after, bool cancelled) {
                for (auto* reader : Subscribers()) reader->contacts.Observe(before, after, cancelled);
            });
        }
    }
#endif

    void Reset() {
        armed = false;
#if defined(__ANDROID__)
        if (Subscribers().erase(this) && Subscribers().empty()) Window::SetAndroidGlfwContactObserver(nullptr);
        contacts = {};
#endif
    }
    ~Reader() { Reset(); }
};

Reader* current = nullptr;
std::unordered_set<Context*> registered;

AeResult Check(const Context* context, const char* capability) {
    if (!context || !context->HasCapability(capability)) return AE_ERR_DENIED;
    if (std::this_thread::get_id() != BoundUiThread()) return AE_ERR_WRONG_THREAD;
    return context->IsShuttingDown() ? AE_ERR_SHUTTING_DOWN : AE_OK;
}

AeResult Read(const AeHost* host, AePlayInputSnapshot* out) {
    auto* context = Context::From(host);
    if (const auto result = Check(context, AE_CAPABILITY_EDITOR_PLAY_INPUT); result != AE_OK) return result;
    if (!out || out->structSize < sizeof(*out)) return AE_ERR_INVALID_ARGUMENT;
    *out = {};
    out->structSize = sizeof(*out);
    if (!current || current->owner != context || !current->frame || !BoundEditor()) return AE_ERR_DENIED;
    if (current->read) return AE_ERR_BUSY;
    current->read = true;
    const auto& frame = *current->frame;
    if (frame.input != Frame::Input::Live) {
        out->state = frame.input == Frame::Input::Waiting ? AE_PLAY_WAITING : AE_PLAY_BLOCKED;
        current->Reset();
        return AE_OK;
    }
    out->state = AE_PLAY_LIVE;
    out->viewportWidth = frame.viewportPixels.w;
    out->viewportHeight = frame.viewportPixels.h;
#if defined(__ANDROID__)
    // AndroidWindowManager doesn't attach gameplay keyboard/gamepad systems.
    current->Subscribe(frame.viewportPixels);
    current->contacts.Read(*out);
#else
    auto& services = BoundEditor()->GetActiveServices();
    const auto& input = services.GetInputSystem();
    // Do not import keys held across activation, text focus or an interruption.
    // Wait for a neutral frame, without recording any codes.
    if (!current->armed) {
        for (int i = 1; i < static_cast<int>(Input::KeyCode::Count); ++i) {
            if (input.IsKeyDown(static_cast<Input::KeyCode>(i))) {
                out->state = AE_PLAY_BLOCKED;
                return AE_OK;
            }
        }
        current->armed = true;
    }
    ReadPlayControls(input, services.GetGamepadInputSystem(), *out);
#endif
    return AE_OK;
}

void Remove(const Context* owner) {
    auto& panels = Editor::LevelPanels();
    const auto found = std::ranges::find_if(panels, [owner](const auto& p) { return p->owner == owner; });
    if (found == panels.end()) return;
    const auto panel = *found;
    panels.erase(found);
    panel->owner = nullptr;
    if (current && current->owner == owner) {
        current->Reset();
        current->frame = nullptr;
    }
    if (auto* tabs = dynamic_cast<prism::TabView*>(panel->body->parent())) {
        tabs->takeTab(tabs->indexOf(panel->body.get()));
        if (tabs->onTabsChanged) tabs->onTabsChanged();
    }
}

AeResult Close(const AeHost* host) {
    auto* context = Context::From(host);
    if (const auto result = Check(context, AE_CAPABILITY_EDITOR_LEVEL_PANEL); result != AE_OK) return result;
    Remove(context);
    return AE_OK;
}

AeResult Show(const AeHost* host, const AeLevelPanelDesc* desc) {
    auto* context = Context::From(host);
    if (const auto result = Check(context, AE_CAPABILITY_EDITOR_LEVEL_PANEL); result != AE_OK) return result;
    if (!desc || desc->structSize < sizeof(*desc) || !desc->title || !*desc->title || !desc->onFrame) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    const auto body = OwnedWidget(host, desc->body);
    if (!body) return AE_ERR_INVALID_ARGUMENT;
    auto& panels = Editor::LevelPanels();
    for (const auto& panel : panels) {
        if (panel->owner == context) {
            if (panel->body != body) return AE_ERR_BUSY;
            panel->reveal = true;
            return AE_OK;
        }
    }
    if (body->parent() || panels.size() >= 16U) return AE_ERR_BUSY;
    if (registered.insert(context).second) {
        context->OnUnload([context] {
            Remove(context);
            registered.erase(context);
        });
    }
    auto panel = std::make_shared<Editor::LevelPanel>();
    panel->owner = context;
    panel->title = desc->title;
    panel->body = body;
    auto reader = std::make_shared<Reader>();
    reader->owner = context;
    panel->frame = [reader, invoke = desc->onFrame, user = desc->user](const Frame& frame, Editor::LevelPanel& tab) {
        AeLevelPanelFrame output{};
        output.structSize = sizeof(output);
        output.visible = tab.shown;
        reader->read = false;
        reader->frame = tab.shown ? &frame : nullptr;
        current = reader.get();
        invoke(user, &output);
        current = nullptr;
        reader->frame = nullptr;
        if (!reader->read || !tab.owner) reader->Reset();
        if (!tab.owner || !tab.shown || frame.input != Frame::Input::Live) return;
        for (std::uint32_t i = 0; i < output.markerCount && i < AE_LEVEL_MARKER_LIMIT; ++i) {
            const auto m = output.markers[i];
            if (m.x >= 0 && m.y >= 0 && m.x < 1 && m.y < 1) tab.markers.push_back({m.x, m.y});
        }
    };
    panels.push_back(std::move(panel));
    return AE_OK;
}

const AeLevelPanelService kPanels{{sizeof(AeLevelPanelService), 1U}, Show, Close};
const AePlayInputService kInput{{sizeof(AePlayInputService), 1U}, Read};

} // namespace

bool RegisterLevelPanelServices(Plugins::PluginServiceRegistry& registry) {
    if (!registry.Register(AE_SERVICE_LEVEL_PANEL, &kPanels, AE_CAPABILITY_EDITOR_LEVEL_PANEL)) return false;
    if (!registry.Register(AE_SERVICE_PLAY_INPUT, &kInput, AE_CAPABILITY_EDITOR_PLAY_INPUT)) {
        registry.Unregister(AE_SERVICE_LEVEL_PANEL);
        return false;
    }
    return true;
}

void ClearLevelPanels() {
    while (!Editor::LevelPanels().empty()) {
        Remove(static_cast<const Context*>(Editor::LevelPanels().back()->owner));
    }
}

void UnregisterLevelPanelServices(Plugins::PluginServiceRegistry& registry) {
    ClearLevelPanels();
    registry.Unregister(AE_SERVICE_PLAY_INPUT);
    registry.Unregister(AE_SERVICE_LEVEL_PANEL);
}

} // namespace AE::PluginServices
