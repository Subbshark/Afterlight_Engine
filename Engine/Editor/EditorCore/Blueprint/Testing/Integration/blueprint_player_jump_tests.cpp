// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include <cstdint>
#include <gtest/gtest.h>

#include "Support/blueprint_test_graph.h"
#include "Support/test_scratch.h"
#include "blueprint_instance.h"
#include "blueprint_graph_lowering.h"
#include "blueprint_nodes.h"
#include "character_controller_component.h"
#include "engine_core.h"
#include "gameplay_input.h"
#include "i_file_system.h"
#include "i_gamepad_input_system.h"
#include "i_input_system.h"
#include "pawn.h"
#include "player_3d.h"
#include "script_component.h"

namespace AE::Core::Tests {
namespace {

TEST(BlueprintPlayerJumpTest, NamedEdgeGoesOnceToThePossessedGraphOrFallsBack) {
    using ::AE::Tests::TestGraph;
    EngineConfig config{};
    config.headless = true;
    config.fixedUpdateFps = 0.0; // inspect the routed intent before physics consumes it
    config.threadPoolWorkerCount = 2;
    config.enableConsoleLogging = false;
    EngineCore engine(config);
    engine.Init();
    ASSERT_TRUE(engine.Load());
    auto& services = engine.GetServices();
    auto& em = services.GetEntityManager();
    auto& input = services.GetInputSystem();
    auto& files = services.GetFileSystem();
    auto& gamepad = services.GetGamepadInputSystem();
    files.MountDirectory("", ::AE::Tests::MakeTestCaseDirectory("jump"), 0);

    TestGraph graph("Player3D");
    graph.Var("presses", Asset::BlueprintPinType::Int, "0");
    const auto event = graph.Node("event_player_jump");
    const auto count = graph.AddToVariable("presses", 1);
    graph.Exec(event, count.set);
    ASSERT_TRUE(files.WriteFile("counter.acpp", graph.Bytes()));
    graph.Exec(count.set, graph.Node("character_jump"));
    ASSERT_TRUE(files.WriteFile("jump.acpp", graph.Bytes()));
    const auto extra = graph.Node("event_player_jump");
    graph.Exec(extra, graph.Node("character_jump"));
    ASSERT_TRUE(files.WriteFile("invalid.acpp", graph.Bytes()));
    TestGraph unwired("Player3D");
    unwired.Node("event_player_jump");
    ASSERT_TRUE(files.WriteFile("unwired.acpp", unwired.Bytes()));

    const auto addPlayer = [&](const bool possessed, const char* script) {
        const auto entity = em.CreateEntity();
        Scene::ApplyPlayer3DObjectDefinition(em, entity, Scene::Player3DObjectDefinition{});
        em.GetComponent<Scene::PlayerComponent>(entity).possessOnPlay = possessed;
        // The Player3D definition supplies a Script slot; fill it instead of adding it twice.
        em.GetComponent<Scene::ScriptComponent>(entity).scriptAssetPath = script;
        return entity;
    };
    const auto owner = addPlayer(true, "counter.acpp");
    const auto other = addPlayer(false, "jump.acpp");

    input.UnregisterAction(Gameplay::kJumpAction);
    input.RegisterAction(Input::InputAction{std::string{Gameplay::kJumpAction}, Input::InputActionType::Button,
                                          {Input::KeyBinding(Input::KeyCode::Enter),
                                           Input::GamepadButtonBinding(0U, Input::GamepadButton::South)}, {}});
    input.SetKeyState(Input::KeyCode::Space, true);
    engine.TickFrame(); // raw Space fallback must not fire a remapped custom graph
    auto* instance = engine.FindBlueprintInstance(owner);
    auto* otherInstance = engine.FindBlueprintInstance(other);
    ASSERT_NE(instance, nullptr);
    ASSERT_NE(otherInstance, nullptr);
    ASSERT_TRUE(instance->HasEvent(Asset::kPlayerJumpEvent));
    EXPECT_EQ(instance->GetField("presses"), Blueprint::Value{std::int64_t{0}});
    EXPECT_FALSE(em.GetComponent<Scene::PawnComponent>(owner).input.jumpPressed);

    input.SetKeyState(Input::KeyCode::Space, false);
    input.SetKeyState(Input::KeyCode::Enter, true);
    engine.TickFrame();
    EXPECT_EQ(instance->GetField("presses"), Blueprint::Value{std::int64_t{1}});
    EXPECT_EQ(otherInstance->GetField("presses"), Blueprint::Value{std::int64_t{0}});
    EXPECT_FALSE(em.GetComponent<Scene::PawnComponent>(owner).input.jumpPressed);
    EXPECT_FALSE(em.GetComponent<Scene::CharacterControllerComponent>(owner).scriptJump);
    engine.TickFrame(); // held
    EXPECT_EQ(instance->GetField("presses"), Blueprint::Value{std::int64_t{1}});

    input.SetKeyState(Input::KeyCode::Enter, false);
    engine.TickFrame();
    em.GetComponent<Scene::ScriptComponent>(owner).scriptAssetPath = "jump.acpp";
    gamepad.SetConnected(0U, true);
    gamepad.SetButtonState(0U, Input::GamepadButton::South, true);
    engine.TickFrame();
    instance = engine.FindBlueprintInstance(owner);
    ASSERT_NE(instance, nullptr);
    EXPECT_EQ(instance->GetField("presses"), Blueprint::Value{std::int64_t{1}});
    EXPECT_FALSE(em.GetComponent<Scene::PawnComponent>(owner).input.jumpPressed);
    EXPECT_TRUE(em.GetComponent<Scene::CharacterControllerComponent>(owner).scriptJump);
    // No physics step took it, and holding the action does not create another event.
    engine.TickFrame();
    EXPECT_EQ(instance->GetField("presses"), Blueprint::Value{std::int64_t{1}});
    EXPECT_TRUE(em.GetComponent<Scene::CharacterControllerComponent>(owner).scriptJump);

    gamepad.SetButtonState(0U, Input::GamepadButton::South, false);
    engine.TickFrame();
    em.GetComponent<Scene::ScriptComponent>(owner).scriptAssetPath = "unwired.acpp";
    engine.TickFrame();
    instance = engine.FindBlueprintInstance(owner);
    ASSERT_NE(instance, nullptr);
    EXPECT_FALSE(instance->HasEvent(Asset::kPlayerJumpEvent));
    input.SetKeyState(Input::KeyCode::Enter, true);
    engine.TickFrame();
    EXPECT_TRUE(em.GetComponent<Scene::PawnComponent>(owner).input.jumpPressed);

    input.SetKeyState(Input::KeyCode::Enter, false);
    em.GetComponent<Scene::ScriptComponent>(owner).scriptAssetPath = "invalid.acpp";
    engine.TickFrame();
    input.SetKeyState(Input::KeyCode::Enter, true);
    engine.TickFrame();
    EXPECT_TRUE(em.GetComponent<Scene::PawnComponent>(owner).input.jumpPressed);
    engine.Shutdown();
}

TEST(BlueprintPlayerJumpTest, ActionAndKeyEdgesAreIndependentAndDoNotReplay) {
    using ::AE::Tests::TestGraph;
    EngineConfig config{};
    config.headless = true;
    config.fixedUpdateFps = 0.0;
    config.threadPoolWorkerCount = 2;
    config.enableConsoleLogging = false;
    EngineCore engine(config);
    engine.Init();
    ASSERT_TRUE(engine.Load());
    auto& services = engine.GetServices();
    auto& em = services.GetEntityManager();
    auto& input = services.GetInputSystem();
    auto& files = services.GetFileSystem();
    auto& gamepad = services.GetGamepadInputSystem();
    files.MountDirectory("", ::AE::Tests::MakeTestCaseDirectory("input-event"), 0);

    TestGraph graph("Player3D");
    const auto counter = [&](const char* type, const char* key, const char* counterName) {
        graph.Var(counterName, Asset::BlueprintPinType::Int, "0");
        graph.Exec(graph.Node(type, {key}), graph.AddToVariable(counterName, 1).set);
    };
    counter("input_on_key_pressed", "E", "keyPressed");
    counter("input_on_key_pressed", "E", "secondKeyHandler");
    counter("input_on_key_pressed", "K", "otherKey");
    counter("input_on_key_released", "E", "keyReleased");
    counter("input_on_action_pressed", "Sprint", "actionPressed");
    counter("input_on_action_released", "Sprint", "actionReleased");
    ASSERT_TRUE(files.WriteFile("inputs.acpp", graph.Bytes()));
    const auto addPlayer = [&](const bool possessed) {
        const auto entity = em.CreateEntity();
        Scene::ApplyPlayer3DObjectDefinition(em, entity, Scene::Player3DObjectDefinition{});
        em.GetComponent<Scene::PlayerComponent>(entity).possessOnPlay = possessed;
        em.GetComponent<Scene::ScriptComponent>(entity).scriptAssetPath = "inputs.acpp";
        return entity;
    };
    const auto player = addPlayer(true);
    const auto other = addPlayer(false);
    input.RegisterAction(Input::InputAction{"Sprint", Input::InputActionType::Button,
        {Input::KeyBinding(Input::KeyCode::LeftShift)}, {}});
    input.SetKeyState(Input::KeyCode::E, true);
    engine.TickFrame();
    auto* instance = engine.FindBlueprintInstance(player);
    auto* otherInstance = engine.FindBlueprintInstance(other);
    ASSERT_NE(instance, nullptr);
    ASSERT_NE(otherInstance, nullptr);
    const auto n = [](const std::int64_t v) { return Blueprint::Value{v}; };
    EXPECT_EQ(instance->GetField("keyPressed"), n(1));
    EXPECT_EQ(instance->GetField("secondKeyHandler"), n(1)); // no duplicate delivery for the same key/event
    EXPECT_EQ(instance->GetField("otherKey"), n(0));
    EXPECT_EQ(instance->GetField("actionPressed"), n(0));
    EXPECT_EQ(otherInstance->GetField("keyPressed"), n(0));
    engine.TickFrame();
    EXPECT_EQ(instance->GetField("keyPressed"), n(1));
    input.SetKeyState(Input::KeyCode::E, false);
    input.SetKeyState(Input::KeyCode::LeftShift, true);
    engine.TickFrame();
    EXPECT_EQ(instance->GetField("keyReleased"), n(1));
    EXPECT_EQ(instance->GetField("actionPressed"), n(1));
    EXPECT_EQ(instance->GetField("actionReleased"), n(0));
    input.SetKeyState(Input::KeyCode::LeftShift, false);
    engine.TickFrame();
    EXPECT_EQ(instance->GetField("actionReleased"), n(1));

    ASSERT_TRUE(input.RemapAction("Sprint",
        {Input::KeyBinding(Input::KeyCode::Q), Input::GamepadButtonBinding(0U, Input::GamepadButton::South)}, {}));
    input.SetKeyState(Input::KeyCode::LeftShift, true);
    input.SetKeyState(Input::KeyCode::K, true);
    engine.TickFrame();
    EXPECT_EQ(instance->GetField("otherKey"), n(1));
    EXPECT_EQ(instance->GetField("actionPressed"), n(1));
    gamepad.SetConnected(0U, true);
    gamepad.SetButtonState(0U, Input::GamepadButton::South, true);
    engine.TickFrame();
    EXPECT_EQ(instance->GetField("actionPressed"), n(2));
    EXPECT_EQ(instance->GetField("keyPressed"), n(1));
    gamepad.SetButtonState(0U, Input::GamepadButton::South, false);
    engine.TickFrame();
    EXPECT_EQ(instance->GetField("actionReleased"), n(2));

    ASSERT_TRUE(engine.SetSimulationExecutionMode(SimulationExecutionMode::Paused));
    input.SetKeyState(Input::KeyCode::E, true);
    input.SetKeyState(Input::KeyCode::Q, true);
    engine.TickFrame();
    ASSERT_TRUE(engine.SetSimulationExecutionMode(SimulationExecutionMode::Running));
    engine.TickFrame();
    EXPECT_EQ(instance->GetField("keyPressed"), n(1));
    EXPECT_EQ(instance->GetField("actionPressed"), n(2));
    input.SetKeyState(Input::KeyCode::E, false);
    input.SetKeyState(Input::KeyCode::Q, false);
    engine.TickFrame();
    EXPECT_EQ(instance->GetField("keyReleased"), n(2));
    EXPECT_EQ(instance->GetField("actionReleased"), n(3));
    EXPECT_EQ(otherInstance->GetField("actionReleased"), n(0));
}

TEST(BlueprintPlayerJumpTest, InputEventOnlySubscribesToConnectedLiteralSelections) {
    using ::AE::Tests::TestGraph;
    TestGraph graph("Player3D");
    graph.Node("input_on_key_released", {"Q"}); // unconnected
    const auto invalid = graph.Node("input_on_key_pressed", {"not_a_key"});
    graph.Exec(invalid, graph.Node("print"));
    const auto dynamic = graph.Node("input_on_action_pressed", {"Sprint"});
    graph.Wire(graph.Node("event_custom"), 1U, dynamic, 0U);
    graph.Exec(dynamic, graph.Node("print"));
    graph.Exec(graph.Node("input_on_action_released", {"Sprint"}), graph.Node("print"));
    const auto lowered = Asset::LowerBlueprintGraph(graph.Graph(), "Player", "Player3D");
    ASSERT_EQ(lowered.problems.size(), 2U);
    ASSERT_EQ(lowered.inputSubscriptions.size(), 1U);
    EXPECT_EQ(lowered.inputSubscriptions.front().spec.event, "action_released");
    EXPECT_EQ(lowered.inputSubscriptions.front().selector, "Sprint");
}

} // namespace
} // namespace AE::Core::Tests
