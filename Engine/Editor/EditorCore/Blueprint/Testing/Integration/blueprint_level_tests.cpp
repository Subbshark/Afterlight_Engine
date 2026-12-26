// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include <gtest/gtest.h>
#include <chrono>
#include <thread>

#include "Support/blueprint_test_graph.h"
#include "Support/test_scratch.h"
#include "engine_core.h"
#include "i_scene_graph.h"
#include "i_scene_serializer.h"
#include "level_blueprint_component.h"
#include "interaction_area_3d.h"
#include "player_3d.h"
#include "collider_component.h"
#include "i_input_system.h"
#include "i_timer.h"
#include "scene_root.h"
#include "name_component.h"
#include "transform_component.h"

namespace AE::Core::Tests {
namespace {

TEST(LevelBlueprintTest, DuplicateNamesDoNotRetargetAfterReparentSaveReloadOrDelete) {
    EngineConfig config{};
    config.headless = true;
    config.enableConsoleLogging = false;
    config.threadPoolWorkerCount = 2;
    config.fixedUpdateFps = 0.0;
    EngineCore engine(config);
    engine.Init();
    ASSERT_TRUE(engine.Load());
    ASSERT_TRUE(engine.SetSimulationExecutionMode(SimulationExecutionMode::Paused));

    auto& em = engine.GetServices().GetEntityManager();
    auto& scene = engine.GetServices().GetSceneGraph();
    auto& serializer = engine.GetServices().GetSceneSerializer();
    const auto root = em.CreateEntity();
    Scene::ApplySceneRootObjectDefinition(em, root, Scene::SceneRootObjectDefinition{});
    const auto make = [&](const char* name, const Scene::Entity parent, const float x) {
        const auto entity = em.CreateEntity();
        Scene::TransformComponent transform{};
        transform.localPosition.x = x;
        scene.AttachTransform(em, entity, transform);
        scene.SetParent(em, entity, parent);
        em.AddComponent<Scene::NameComponent>(entity, Scene::NameComponent{name});
        return entity;
    };
    const auto a = make("Barricade", root, 1.0F);
    const auto b = make("Barricade", root, 2.0F);
    const auto child = make("Barricade Braces", b, 3.0F);
    const auto branch = make("Subgroup", root, 0.0F);
    scene.SetParent(em, b, branch);
    const auto sentinel = make("Barricade", Scene::kInvalidEntity, 4.0F);

    ::AE::Tests::TestGraph graph("Level");
    const auto start = graph.Node("event_level_start");
    const auto destroy = graph.Node("destroy_object");
    graph.Exec(start, destroy);
    graph.Wire(graph.Node("level_object_reference", {"Barricade"}, "42"), 0, destroy, 1);
    em.AddComponent<Scene::LevelBlueprintComponent>(
        root, Scene::LevelBlueprintComponent{Asset::SerializeBlueprintAsset(graph.Graph()), {{"42", b}, {"43", root}, {"44", sentinel}}});
    EXPECT_EQ(Scene::ResolveLevelBlueprintReference(em, root, "42"), b);
    EXPECT_EQ(Scene::ResolveLevelBlueprintReference(em, root, "43"), Scene::kInvalidEntity);
    EXPECT_EQ(Scene::ResolveLevelBlueprintReference(em, root, "44"), Scene::kInvalidEntity);

    engine.TickFrame(); // Edit: no execution
    ASSERT_TRUE(em.IsAlive(b));
    const auto path = ::AE::Tests::MakeTestCaseDirectory("level-blueprint") / "Reference.aescene";
    ASSERT_TRUE(serializer.Save(em, {root}, path, Asset::AssetKind::Scene));
    const auto reopened = serializer.Load(em, path);
    ASSERT_EQ(reopened.size(), 1U);
    const auto savedRoot = reopened.front();
    const auto reopenedB = Scene::ResolveLevelBlueprintReference(em, savedRoot, "42");
    ASSERT_NE(reopenedB, Scene::kInvalidEntity);
    EXPECT_NE(reopenedB, b);
    EXPECT_FLOAT_EQ(em.GetComponent<Scene::TransformComponent>(reopenedB).localPosition.x,
                    em.GetComponent<Scene::TransformComponent>(b).localPosition.x);
    ASSERT_EQ(scene.GetChildren(em, reopenedB).size(), 1U);
    const auto reopenedChild = scene.GetChildren(em, reopenedB).front();
    ASSERT_TRUE(engine.SetSimulationExecutionMode(SimulationExecutionMode::Running));
    engine.TickFrame();
    EXPECT_TRUE(em.IsAlive(root));
    EXPECT_TRUE(em.IsAlive(savedRoot));
    EXPECT_TRUE(em.IsAlive(a));
    EXPECT_TRUE(em.IsAlive(sentinel));
    EXPECT_FALSE(em.IsAlive(b));
    EXPECT_FALSE(em.IsAlive(child));
    EXPECT_FALSE(em.IsAlive(reopenedB));
    EXPECT_FALSE(em.IsAlive(reopenedChild));
    EXPECT_EQ(Scene::ResolveLevelBlueprintReference(em, root, "42"), Scene::kInvalidEntity);

    // Resaving the world with its target deleted preserves the missing reference, not a name match.
    const auto missing = serializer.Capture(em, {root}, Asset::AssetKind::Scene);
    ASSERT_TRUE(missing);
    const auto withMissing = serializer.Restore(em, *missing);
    ASSERT_EQ(withMissing.size(), 1U);
    EXPECT_EQ(Scene::ResolveLevelBlueprintReference(em, withMissing.front(), "42"), Scene::kInvalidEntity);
    engine.TickFrame();
    EXPECT_TRUE(em.IsAlive(a));
    EXPECT_TRUE(em.IsAlive(sentinel));
}

TEST(LevelBlueprintTest, ReloadRunsOnlyTheSavedActiveSlotAndRejectsAFifthGraph) {
    EngineConfig config{};
    config.headless = true;
    config.enableConsoleLogging = false;
    config.threadPoolWorkerCount = 2;
    EngineCore engine(config);
    engine.Init();
    ASSERT_TRUE(engine.Load());
    ASSERT_TRUE(engine.SetSimulationExecutionMode(SimulationExecutionMode::Paused));
    auto& em = engine.GetServices().GetEntityManager();
    auto& scene = engine.GetServices().GetSceneGraph();
    auto& serializer = engine.GetServices().GetSceneSerializer();
    const auto root = em.CreateEntity();
    Scene::ApplySceneRootObjectDefinition(em, root, Scene::SceneRootObjectDefinition{});
    const auto makeTarget = [&] {
        const auto entity = em.CreateEntity();
        scene.AttachTransform(em, entity, Scene::TransformComponent{});
        scene.SetParent(em, entity, root);
        return entity;
    };
    const auto first = makeTarget();
    const auto second = makeTarget();
    const auto makeGraph = [](const char* ref) {
        ::AE::Tests::TestGraph graph("Level");
        const auto destroy = graph.Node("destroy_object");
        graph.Exec(graph.Node("event_level_start"), destroy);
        graph.Wire(graph.Node("level_object_reference", {"Target"}, ref), 0, destroy, 1);
        return Asset::SerializeBlueprintAsset(graph.Graph());
    };
    Scene::LevelBlueprintComponent level{makeGraph("1"), {{"1", first}, {"2", second}}};
    level.extraGraphs.push_back({makeGraph("2"), "Second", "Logic/Second.aebp"});
    level.extraGraphs.push_back({makeGraph("1"), "Third", "Logic/Third.aebp"});
    level.extraGraphs.push_back({makeGraph("1"), "Fourth", "Logic/Fourth.aebp"});
    level.activeGraph = 1;
    ASSERT_TRUE(Scene::IsLevelBlueprintComponentValid(level));
    auto tooMany = level;
    tooMany.extraGraphs.push_back({makeGraph("1"), "Fifth", "Logic/Fifth.aebp"});
    EXPECT_FALSE(Scene::IsLevelBlueprintComponentValid(tooMany));
    auto invalidActive = level;
    invalidActive.activeGraph = 4;
    EXPECT_FALSE(Scene::IsLevelBlueprintComponentValid(invalidActive));
    em.AddComponent<Scene::LevelBlueprintComponent>(root, level);
    const auto snapshot = serializer.Capture(em, {root}, Asset::AssetKind::Scene);
    ASSERT_TRUE(snapshot);
    const auto loaded = serializer.Restore(em, *snapshot);
    ASSERT_EQ(loaded.size(), 1U);
    const auto savedRoot = loaded.front();
    const auto& saved = em.GetComponent<Scene::LevelBlueprintComponent>(savedRoot);
    ASSERT_EQ(saved.GraphCount(), 4U);
    EXPECT_EQ(saved.activeGraph, 1U);
    EXPECT_EQ(saved.Name(1), "Second");
    EXPECT_EQ(saved.ContentPath(1), "Logic/Second.aebp");
    const auto savedFirst = Scene::ResolveLevelBlueprintReference(em, savedRoot, "1");
    const auto savedSecond = Scene::ResolveLevelBlueprintReference(em, savedRoot, "2");
    ASSERT_NE(savedFirst, Scene::kInvalidEntity);
    ASSERT_NE(savedSecond, Scene::kInvalidEntity);
    ASSERT_TRUE(engine.SetSimulationExecutionMode(SimulationExecutionMode::Running));
    engine.TickFrame();
    EXPECT_TRUE(em.IsAlive(first));
    EXPECT_FALSE(em.IsAlive(second));
    EXPECT_TRUE(em.IsAlive(savedFirst));
    EXPECT_FALSE(em.IsAlive(savedSecond));
}

TEST(LevelBlueprintTest, ExactSwitchKeepsStateAcrossFramesAndTimersFollowPlayLifecycle) {
    using namespace std::chrono_literals;
    EngineConfig config{};
    config.headless = true;
    config.enableConsoleLogging = false;
    config.threadPoolWorkerCount = 2;
    config.fixedUpdateFps = 0.0;
    EngineCore engine(config);
    engine.Init();
    ASSERT_TRUE(engine.Load());
    auto& em = engine.GetServices().GetEntityManager();
    auto& scene = engine.GetServices().GetSceneGraph();
    auto& input = engine.GetServices().GetInputSystem();
    ASSERT_TRUE(input.RemapAction("Interact", {Input::KeyBinding(Input::KeyCode::F)}, {}));
    const auto root = em.CreateEntity();
    Scene::ApplySceneRootObjectDefinition(em, root, Scene::SceneRootObjectDefinition{});
    const auto make = [&](const char* name, const float x) {
        const auto entity = em.CreateEntity();
        Scene::TransformComponent tr{};
        tr.localPosition.x = x;
        scene.AttachTransform(em, entity, tr);
        scene.SetParent(em, entity, root);
        em.AddComponent<Scene::NameComponent>(entity, Scene::NameComponent{name});
        return entity;
    };
    const auto player = em.CreateEntity();
    Scene::ApplyPlayer3DObjectDefinition(em, player, Scene::Player3DObjectDefinition{});
    if (!em.HasComponent<Scene::ColliderComponent>(player)) em.AddComponent<Scene::ColliderComponent>(player);
    const auto wrongSwitch = make("Switch", 0.3F);
    const auto rightSwitch = make("Switch", 30.0F);
    em.AddComponent<Scene::InteractionArea3DComponent>(wrongSwitch);
    em.AddComponent<Scene::InteractionArea3DComponent>(rightSwitch);
    const auto barricade = make("Barricade", 4.0F);
    const auto canceledTarget = make("Barricade", 5.0F);

    ::AE::Tests::TestGraph graph("Level");
    graph.Var("Armed", Asset::BlueprintPinType::Bool, "false");
    graph.Chain({graph.Node("event_level_start"), graph.Node("set_timer", {"", "Cancel", "0.01", "false"}),
                 graph.Node("clear_timer", {"", "Cancel"})});
    graph.Chain({graph.Node("event_level_interact", {"Switch"}, "10"), graph.Node("do_once"),
                 graph.SetVariable("Armed", "true"), graph.Node("set_timer", {"", "Open", "0.25", "false"})});
    const auto branch = graph.Node("branch");
    const auto remove = graph.Node("destroy_object");
    graph.Chain({graph.Node("event_timer", {"Open"}), branch, remove});
    graph.Wire(graph.Node("get_variable", {}, "Armed"), 0, branch, 1);
    graph.Wire(graph.Node("level_object_reference", {"Barricade"}, "11"), 0, remove, 1);
    const auto cancel = graph.Node("destroy_object");
    graph.Exec(graph.Node("event_timer", {"Cancel"}), cancel);
    graph.Wire(graph.Node("level_object_reference", {"Barricade"}, "12"), 0, cancel, 1);
    em.AddComponent<Scene::LevelBlueprintComponent>(
        root, Scene::LevelBlueprintComponent{Asset::SerializeBlueprintAsset(graph.Graph()),
                                              {{"10", rightSwitch}, {"11", barricade}, {"12", canceledTarget}}});

    const auto key = [&](const Input::KeyCode code, const bool down) {
        input.SetKeyState(code, down);
        engine.TickFrame();
    };
    // Level timers use simulation time, not wall-clock time. The engine clamps each
    // frame's delta (e.g. a scheduled-out CI process or slow mobile frame). Wait for
    // the same accumulated frame time the game sees; the wall clock is a watchdog
    // only. While paused, the frame clock still advances, but game timers must not.
    const auto waitTicks = [&](const std::chrono::milliseconds span,
                               const std::chrono::milliseconds step = 5ms) {
        const double required = std::chrono::duration<double>(span).count();
        const auto watchdog = std::chrono::steady_clock::now() + 10s;
        double advanced = 0.0;
        do {
            std::this_thread::sleep_for(step);
            engine.TickFrame();
            advanced += engine.GetFrameStats().deltaTimeSeconds;
        } while (advanced < required && std::chrono::steady_clock::now() < watchdog);
        return advanced >= required;
    };
    ASSERT_TRUE(engine.SetTransientSimulationSessionActive(true));
    engine.TickFrame();
    ASSERT_EQ(Scene::ResolvePossessedPlayer(em), player);
    ASSERT_EQ(Scene::FindFocusedInteractionArea(em), wrongSwitch);
    key(Input::KeyCode::F, true); // same name, but wrong switch and intended switch out of range
    key(Input::KeyCode::F, false);
    ASSERT_TRUE(waitTicks(300ms));
    EXPECT_TRUE(em.IsAlive(barricade));
    EXPECT_TRUE(em.IsAlive(canceledTarget));

    Scene::TransformComponent close{};
    close.localPosition.x = 0.1F;
    scene.SetLocalTransform(em, rightSwitch, close);
    engine.TickFrame();
    ASSERT_EQ(Scene::FindFocusedInteractionArea(em), rightSwitch);
    key(Input::KeyCode::E, true); // legacy key must not bypass the project remap
    key(Input::KeyCode::E, false);
    ASSERT_TRUE(waitTicks(300ms));
    ASSERT_TRUE(em.IsAlive(barricade));

    key(Input::KeyCode::F, true);
    ASSERT_TRUE(em.IsAlive(barricade));
    ASSERT_TRUE(engine.SetSimulationExecutionMode(SimulationExecutionMode::Paused));
    ASSERT_TRUE(waitTicks(320ms));
    EXPECT_TRUE(em.IsAlive(barricade));
    ASSERT_TRUE(engine.SetSimulationExecutionMode(SimulationExecutionMode::Running));
    engine.TickFrame();
    EXPECT_TRUE(em.IsAlive(barricade));

    // Stop/restart must discard the pending timer and Do Once state even if the root survives.
    ASSERT_TRUE(engine.SetSimulationExecutionMode(SimulationExecutionMode::Paused));
    ASSERT_TRUE(engine.SetTransientSimulationSessionActive(false));
    ASSERT_TRUE(engine.SetTransientSimulationSessionActive(true));
    ASSERT_TRUE(engine.SetSimulationExecutionMode(SimulationExecutionMode::Running));
    ASSERT_TRUE(waitTicks(300ms)); // F stayed held: neither old timer nor a replayed input may destroy it
    ASSERT_TRUE(em.IsAlive(barricade));
    key(Input::KeyCode::F, false);
    key(Input::KeyCode::F, true);
    ASSERT_TRUE(em.IsAlive(barricade));
    // Force a reproducible clamped-frame scenario: 20 ms sleeps with a 10 ms
    // maximum simulation delta. A 330 ms wall-clock wait would advance only
    // about 170 ms of game time, less than the authored 250 ms timer.
    engine.GetServices().GetTimer().SetMaxDeltaTime(0.01);
    ASSERT_TRUE(waitTicks(100ms, 20ms));
    EXPECT_TRUE(em.IsAlive(barricade)) << "The level timer fired before 250 ms of game time";
    ASSERT_TRUE(waitTicks(230ms, 20ms));
    EXPECT_FALSE(em.IsAlive(barricade));
    EXPECT_TRUE(em.IsAlive(canceledTarget));
}

} // namespace
} // namespace AE::Core::Tests
