// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "plugin_runtime_internal.h"

#include <algorithm>
#include <optional>

#include "plugin_host_context.h"
#include "plugin_services_runtime.h"

namespace AE::PluginRuntime {
namespace {

std::optional<AeVirtualInputProfile> g_profile;
const Plugins::PluginHostContext* g_owner = nullptr;
std::uint64_t g_revision = 0;

template <std::size_t N>
bool Valid(const char (&text)[N]) noexcept {
    return text[0] != '\0' && std::ranges::find(text, '\0') != text + N;
}

AeResult Register(const AeHost* host, const AeVirtualInputProfile* profile) {
    auto* context = Plugins::PluginHostContext::From(host);
    if (!context || !context->HasCapability(AE_CAPABILITY_VIRTUAL_INPUT)) return AE_ERR_DENIED;
    if (context->IsShuttingDown()) return AE_ERR_SHUTTING_DOWN;
    if (!profile || profile->structSize < sizeof(AeVirtualInputProfile) ||
        !Valid(profile->joystickLabel) || !Valid(profile->buttonLabel) ||
        !Valid(profile->lookLabel) || !Valid(profile->fillLabel) || !Valid(profile->horizontalAction) ||
        !Valid(profile->verticalAction) || !Valid(profile->buttonAction)) return AE_ERR_INVALID_ARGUMENT;
    if (g_owner) return AE_ERR_BUSY;
    context->OnUnload([context] {
        if (g_owner == context) {
            g_profile.reset();
            g_owner = nullptr;
            ++g_revision;
        }
    });
    g_profile = *profile;
    g_owner = context;
    ++g_revision;
    return AE_OK;
}

const AeVirtualInputService kTable{{sizeof(AeVirtualInputService), 1U}, &Register};

} // namespace

const AeVirtualInputService* VirtualInputServiceTable() noexcept { return &kTable; }
const AeVirtualInputProfile* ActiveVirtualInputProfile() noexcept { return g_profile ? &*g_profile : nullptr; }
std::uint64_t VirtualInputProfileRevision() noexcept { return g_revision; }

} // namespace AE::PluginRuntime
