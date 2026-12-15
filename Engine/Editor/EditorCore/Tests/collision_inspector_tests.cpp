// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <gtest/gtest.h>

#include "../Internal/shell/editor_collision_diagnostics.h"
#include "ae_collision_inspector.h"
#include "ae_prefab_overrides.h"
#include "area_component.h"
#include "character_controller_component.h"
#include "editor_collision_inspector_registration.h"
#include "editor_prefab_overrides.h"
#include "entity_manager.h"
#include "event_system.h"
#include "memory_manager.h"
#include "mesh_component.h"
#include "plugin_host_context.h"
#include "plugin_services_editor.h"
#include "scene_graph.h"
#include "transform_component.h"

namespace AE::Editor::Tests {
namespace {

using Scene::kInvalidEntity;

TEST(CollisionInspector, BothMasksMustAcceptTheOtherLayer) {
    CollisionBodySnapshot player{}, door{};
    player.layer = 1;
    player.mask = 2;
    door.layer = 2;
    door.mask = 4;
    auto pair = CompareCollisionLayers(player, door);
    EXPECT_TRUE(pair.firstAcceptsSecond);
    EXPECT_FALSE(pair.secondAcceptsFirst);
    EXPECT_FALSE(pair.Compatible());
    door.mask |= player.layer;
    EXPECT_TRUE(CompareCollisionLayers(player, door).Compatible());
    player.mask = 0;
    pair = CompareCollisionLayers(player, door);
    EXPECT_FALSE(pair.firstAcceptsSecond);
    EXPECT_TRUE(pair.secondAcceptsFirst);
    EXPECT_FALSE(pair.Compatible());
}

TEST(CollisionInspector, ResolvesPureChildButNeverAdoptsVisibleMeshAndKeepsOverlapSeparate) {
    Memory::MemoryManager memory;
    Events::EventSystem events;
    Scene::EntityManager em(memory.GetDefaultAllocator(), events);
    Scene::SceneGraph graph;
    const auto make = [&] {
        const auto entity = em.CreateEntity();
        graph.AttachTransform(em, entity, Scene::TransformComponent{});
        return entity;
    };
    const auto player = make();
    em.AddComponent<Scene::CharacterControllerComponent>(player, Scene::CharacterControllerComponent{});
    const auto model = make();
    em.AddComponent<Scene::ColliderComponent>(model, Scene::ColliderComponent{});
    em.AddComponent<Scene::MeshComponent>(model, Scene::MeshComponent{});
    graph.SetParent(em, model, player);
    graph.Update(em);
    EXPECT_EQ(ReadCollisionBody(em, graph, player, kInvalidEntity).state, CollisionShapeState::Missing);

    const auto child = make();
    Scene::ColliderComponent shape{};
    shape.shapeType = Scene::ColliderShapeType::Capsule;
    shape.radius = 0.4F;
    shape.height = 2.0F;
    em.AddComponent<Scene::ColliderComponent>(child, shape);
    graph.SetParent(em, child, player);
    graph.Update(em);
    const auto fromChild = ReadCollisionBody(em, graph, player, kInvalidEntity);
    EXPECT_EQ(fromChild.owner, child);
    EXPECT_EQ(fromChild.shape, Scene::ColliderShapeType::Capsule);
    EXPECT_FALSE(fromChild.editorPlayCapsuleAdded);

    em.AddComponent<Scene::ColliderComponent>(player, shape);
    EXPECT_EQ(ReadCollisionBody(em, graph, player, kInvalidEntity).owner, player);
    EXPECT_FALSE(ReadCollisionBody(em, graph, player, kInvalidEntity).editorPlayCapsuleAdded);
    EXPECT_TRUE(ReadCollisionBody(em, graph, player, player).editorPlayCapsuleAdded);
    em.GetComponent<Scene::ColliderComponent>(player).disabled = true;
    EXPECT_EQ(ReadCollisionBody(em, graph, player, player).state, CollisionShapeState::Disabled);

    const auto trigger = make();
    em.AddComponent<Scene::AreaComponent>(trigger, Scene::AreaComponent{});
    const auto area = ReadCollisionBody(em, graph, trigger, kInvalidEntity);
    EXPECT_TRUE(area.area);
    EXPECT_TRUE(area.areaMonitoring);
    EXPECT_EQ(area.state, CollisionShapeState::Missing);
    em.AddComponent<Scene::ColliderComponent>(trigger, Scene::ColliderComponent{});
    const auto both = ReadCollisionBody(em, graph, trigger, kInvalidEntity);
    EXPECT_TRUE(both.area);
    EXPECT_EQ(both.state, CollisionShapeState::Enabled);
}

TEST(CollisionInspector, HostCapabilityRegistrationIsExclusiveAndExpiresOnUnload) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(PluginServices::RegisterEditorPluginServices(services));
    const auto entry = services.Find(AE_SERVICE_COLLISION_INSPECTOR);
    const auto* panel = static_cast<const AeCollisionInspectorService*>(entry.table);
    ASSERT_NE(panel, nullptr);
    EXPECT_EQ(panel->header.version, AE_COLLISION_INSPECTOR_INTERFACE);
    EXPECT_EQ(entry.requiredCapability, AE_CAPABILITY_EDITOR_COLLISION_INSPECTOR);
    Plugins::PluginHostContext plugin("ae.collisiontest", {AE_CAPABILITY_EDITOR_COLLISION_INSPECTOR}, &services, nullptr);
    Plugins::PluginHostContext missing("ae.collisiontest-no-cap", {}, &services, nullptr);
    EXPECT_EQ(panel->registerInspector(missing.Host()), AE_ERR_DENIED);
    EXPECT_EQ(panel->registerInspector(plugin.Host()), AE_OK);
    EXPECT_EQ(panel->registerInspector(plugin.Host()), AE_ERR_BUSY);
    plugin.RunUnload();
    EXPECT_EQ(CollisionInspectorOwner(), nullptr);
    EXPECT_EQ(panel->registerInspector(plugin.Host()), AE_ERR_SHUTTING_DOWN);
    PluginServices::UnregisterEditorPluginServices(services);
    EXPECT_EQ(services.Find(AE_SERVICE_COLLISION_INSPECTOR).table, nullptr);
}

TEST(CollisionInspector, OnePluginContextOwnsAndClearsBothInspectorSections) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(PluginServices::RegisterEditorPluginServices(services));
    const auto* overrides = static_cast<const AePrefabOverridesService*>(
        services.Find(AE_SERVICE_PREFAB_OVERRIDES).table);
    const auto* collision = static_cast<const AeCollisionInspectorService*>(
        services.Find(AE_SERVICE_COLLISION_INSPECTOR).table);
    ASSERT_NE(overrides, nullptr);
    ASSERT_NE(collision, nullptr);
    Plugins::PluginHostContext plugin("ae.prefaboverrides",
        {AE_CAPABILITY_EDITOR_PREFAB_OVERRIDES, AE_CAPABILITY_EDITOR_COLLISION_INSPECTOR},
        &services, nullptr);
    EXPECT_EQ(overrides->registerInspector(plugin.Host(), AE_PREFAB_OVERRIDE_LIGHT_INTENSITY), AE_OK);
    EXPECT_EQ(collision->registerInspector(plugin.Host()), AE_OK);
    EXPECT_EQ(PrefabOverridesInspector().owner, &plugin);
    EXPECT_EQ(CollisionInspectorOwner(), &plugin);
    plugin.RunUnload();
    EXPECT_EQ(PrefabOverridesInspector().owner, nullptr);
    EXPECT_EQ(PrefabOverridesInspector().fields, 0U);
    EXPECT_EQ(CollisionInspectorOwner(), nullptr);
    PluginServices::UnregisterEditorPluginServices(services);
}

} // namespace
} // namespace AE::Editor::Tests
