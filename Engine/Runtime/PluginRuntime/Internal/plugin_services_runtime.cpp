// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "plugin_services_runtime.h"

#include "plugin_runtime_internal.h"

namespace AE::PluginRuntime {

bool RegisterRuntimePluginServices(Plugins::PluginServiceRegistry& registry) {
    if (!registry.Register(AE_SERVICE_GRAPH, GraphServiceTable(), AE_CAPABILITY_RUNTIME_GRAPH)) {
        return false;
    }
    if (!registry.Register(AE_SERVICE_ANIMATION, AnimationServiceTable(), AE_CAPABILITY_RUNTIME_ANIMATION)) {
        registry.Unregister(AE_SERVICE_GRAPH);
        return false;
    }
    if (!registry.Register(AE_SERVICE_PROJECT, ProjectServiceTable(), AE_CAPABILITY_PROJECT_READ)) {
        registry.Unregister(AE_SERVICE_ANIMATION);
        registry.Unregister(AE_SERVICE_GRAPH);
        return false;
    }
    if (!registry.Register(AE_SERVICE_PHYSICS, PhysicsServiceTable(), AE_CAPABILITY_PHYSICS_QUERY)) {
        registry.Unregister(AE_SERVICE_PROJECT);
        registry.Unregister(AE_SERVICE_ANIMATION);
        registry.Unregister(AE_SERVICE_GRAPH);
        return false;
    }
    if (!registry.Register(AE_SERVICE_CHARACTER, CharacterServiceTable(), AE_CAPABILITY_CHARACTER_CONTROL)) {
        registry.Unregister(AE_SERVICE_PHYSICS);
        registry.Unregister(AE_SERVICE_PROJECT);
        registry.Unregister(AE_SERVICE_ANIMATION);
        registry.Unregister(AE_SERVICE_GRAPH);
        return false;
    }
    if (!registry.Register(AE_SERVICE_UPDATE, UpdateServiceTable(), AE_CAPABILITY_RUNTIME_UPDATE)) {
        registry.Unregister(AE_SERVICE_CHARACTER);
        registry.Unregister(AE_SERVICE_PHYSICS);
        registry.Unregister(AE_SERVICE_PROJECT);
        registry.Unregister(AE_SERVICE_ANIMATION);
        registry.Unregister(AE_SERVICE_GRAPH);
        return false;
    }
    if (!registry.Register(AE_SERVICE_COMMANDS, CommandsServiceTable(), AE_CAPABILITY_RUNTIME_COMMANDS)) {
        registry.Unregister(AE_SERVICE_UPDATE);
        registry.Unregister(AE_SERVICE_CHARACTER);
        registry.Unregister(AE_SERVICE_PHYSICS);
        registry.Unregister(AE_SERVICE_PROJECT);
        registry.Unregister(AE_SERVICE_ANIMATION);
        registry.Unregister(AE_SERVICE_GRAPH);
        return false;
    }
    if (!registry.Register(AE_SERVICE_RAGDOLL, RagdollServiceTable(), AE_CAPABILITY_RAGDOLL_CONTROL)) {
        registry.Unregister(AE_SERVICE_COMMANDS);
        registry.Unregister(AE_SERVICE_UPDATE);
        registry.Unregister(AE_SERVICE_CHARACTER);
        registry.Unregister(AE_SERVICE_PHYSICS);
        registry.Unregister(AE_SERVICE_PROJECT);
        registry.Unregister(AE_SERVICE_ANIMATION);
        registry.Unregister(AE_SERVICE_GRAPH);
        return false;
    }
    if (!registry.Register(AE_SERVICE_VIRTUAL_INPUT, VirtualInputServiceTable(), AE_CAPABILITY_VIRTUAL_INPUT)) {
        registry.Unregister(AE_SERVICE_RAGDOLL);
        registry.Unregister(AE_SERVICE_COMMANDS);
        registry.Unregister(AE_SERVICE_UPDATE);
        registry.Unregister(AE_SERVICE_CHARACTER);
        registry.Unregister(AE_SERVICE_PHYSICS);
        registry.Unregister(AE_SERVICE_PROJECT);
        registry.Unregister(AE_SERVICE_ANIMATION);
        registry.Unregister(AE_SERVICE_GRAPH);
        return false;
    }
    return true;
}

void UnregisterRuntimePluginServices(Plugins::PluginServiceRegistry& registry) {
    registry.Unregister(AE_SERVICE_VIRTUAL_INPUT);
    registry.Unregister(AE_SERVICE_RAGDOLL);
    registry.Unregister(AE_SERVICE_COMMANDS);
    registry.Unregister(AE_SERVICE_UPDATE);
    registry.Unregister(AE_SERVICE_CHARACTER);
    registry.Unregister(AE_SERVICE_PHYSICS);
    registry.Unregister(AE_SERVICE_PROJECT);
    registry.Unregister(AE_SERVICE_ANIMATION);
    registry.Unregister(AE_SERVICE_GRAPH);
}

} // namespace AE::PluginRuntime
