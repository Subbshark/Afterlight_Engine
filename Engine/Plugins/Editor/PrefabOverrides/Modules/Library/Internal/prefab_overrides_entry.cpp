// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_collision_inspector.h"
#include "ae_prefab_overrides.h"

#include <cstddef>

namespace {

int32_t Initialize(const AeHost* host) {
    constexpr auto end = offsetof(AeHost, getService) + sizeof(AeHost::getService);
    if (!host || host->structSize < end || host->abiVersion != AE_PLUGIN_ABI_VERSION || !host->getService) {
        return AE_ERR_UNSUPPORTED;
    }
    const auto* service = static_cast<const AePrefabOverridesService*>(host->getService(host, AE_SERVICE_PREFAB_OVERRIDES));
    if (!service || service->header.structSize < sizeof(*service) ||
        service->header.version < AE_PREFAB_OVERRIDES_INTERFACE || !service->registerInspector) {
        return AE_ERR_UNSUPPORTED;
    }
    const auto* collision = static_cast<const AeCollisionInspectorService*>(
        host->getService(host, AE_SERVICE_COLLISION_INSPECTOR));
    if (!collision || collision->header.structSize < sizeof(*collision) ||
        collision->header.version < AE_COLLISION_INSPECTOR_INTERFACE || !collision->registerInspector) {
        return AE_ERR_UNSUPPORTED;
    }
    const auto result = service->registerInspector(host, AE_PREFAB_OVERRIDE_LIGHT_INTENSITY | AE_PREFAB_OVERRIDE_LIGHT_COLOR);
    return result == AE_OK ? collision->registerInspector(host) : result;
}

constexpr const char* kCapabilities[] = {AE_CAPABILITY_EDITOR_PREFAB_OVERRIDES, AE_CAPABILITY_EDITOR_COLLISION_INSPECTOR};
const AePluginDescriptor kDescriptor{
    AE_PLUGIN_ABI_VERSION, sizeof(AePluginDescriptor), "ae.prefaboverrides", "Prefab Overrides",
    1, 0, 0, 0, AE_ENGINE_PROTOCOL_VERSION, kCapabilities, 2, Initialize, [](const AeHost*) {}
};

} // namespace

extern "C" AE_PLUGIN_EXPORT const AePluginDescriptor* AeNativePluginEntry() {
    return &kDescriptor;
}
