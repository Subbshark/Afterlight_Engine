// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_outliner_search.h"

#include <cassert>
#include <string_view>

extern "C" const AePluginDescriptor* AeNativePluginEntry();

namespace {
AeOutlinerMatch match = nullptr;
AeOutlinerSearchService service{
    {sizeof(AeOutlinerSearchService), 1},
    [](const AeHost*, const char* title, const char* placeholder, const char* help, AeOutlinerMatch callback) {
        assert(std::string_view(title) == "Scene Finder" && *placeholder && *help);
        match = callback;
        return AE_OK;
    }
};
} // namespace

int main() {
    const auto* plugin = AeNativePluginEntry();
    assert(plugin->abiVersion == AE_PLUGIN_ABI_VERSION);
    assert(std::string_view(plugin->pluginId) == "ae.scenefinder");
    assert(plugin->capabilityCount == 1);
    assert(std::string_view(plugin->capabilityIds[0]) == AE_CAPABILITY_EDITOR_OUTLINER_SEARCH);
    AeHost host{};
    assert(plugin->initialize(nullptr) == AE_ERR_UNSUPPORTED);
    assert(plugin->initialize(&host) == AE_ERR_UNSUPPORTED);
    host.structSize = sizeof(host);
    host.abiVersion = AE_PLUGIN_ABI_VERSION;
    assert(plugin->initialize(&host) == AE_ERR_UNSUPPORTED);
    host.getService = [](const AeHost*, const char* id) -> const void* {
        assert(std::string_view(id) == AE_SERVICE_OUTLINER_SEARCH);
        return &service;
    };
    host.abiVersion = AE_PLUGIN_ABI_VERSION + 1;
    assert(plugin->initialize(&host) == AE_ERR_UNSUPPORTED);
    host.abiVersion = AE_PLUGIN_ABI_VERSION;
    service.header.structSize = sizeof(AeServiceHeader);
    assert(plugin->initialize(&host) == AE_ERR_UNSUPPORTED && !match);
    service.header.structSize = sizeof(service);
    assert(plugin->initialize(&host) == AE_OK && match);
    const char* components[] = {"Light", "LightComponent", "Transform"};
    auto lamp = [&](const char* query) { return match(query, "Work Lamp", "Object", "", components, 3); };
    assert(lamp("lAMp") && lamp("lightS") && lamp("TyPe:LIGHTcomponent"));
    assert(lamp("  WORK  type:light  ") && lamp("transform lamp"));
    assert(!lamp("type:lamp") && !lamp("lamp crate") && !lamp("type:") && !lamp(" \t"));
    assert(!match("type:light", "Light post", "Mesh", "BoxMesh3D", nullptr, 0));
    assert(match("type:box", "Light post", "Mesh", "BoxMesh3D", nullptr, 0));
    assert(match("TYPE:mesh", "Post", "Mesh", "", nullptr, 0));
    plugin->shutdown(&host);
}
