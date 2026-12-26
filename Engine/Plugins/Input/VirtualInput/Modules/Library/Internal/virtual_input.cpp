// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "ae_plugin.hpp"
#include "ae_virtualinput.h"

namespace {
constexpr const char* kCapabilities[] = {AE_CAPABILITY_VIRTUAL_INPUT};
constexpr AeVirtualInputProfile kProfile{
    sizeof(AeVirtualInputProfile),
    "Virtual Joystick", "Virtual Button", "Touch Look Region", "Full Rect",
    "MoveHorizontal", "MoveForward", "Jump",
};

int Initialize() {
    const AeHost* host = ae::Plugin::Host();
    if (!host || !host->getService) return 1;
    const auto* service = static_cast<const AeVirtualInputService*>(host->getService(host, AE_SERVICE_VIRTUAL_INPUT));
    if (!service || service->header.version != 1U || service->header.structSize < sizeof(AeVirtualInputService) ||
        !service->registerProfile) return 1;
    return service->registerProfile(host, &kProfile) == AE_OK ? 0 : 1;
}

void Shutdown() {}
} // namespace

AE_DEFINE_PLUGIN("ae.virtualinput", "Virtual Input", 0U, 1U, 0U, kCapabilities, Initialize, Shutdown)
