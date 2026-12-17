// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_level_panel.h"
#include "ae_play_input.h"
#include "editor.h"
#include "editor_level_panel.h"
#include "engine_core.h"
#include "plugin_host_context.h"
#include "plugin_services_editor.h"
#include "Support/test_scratch.h"

#include <filesystem>
#include <thread>

#include <gtest/gtest.h>

namespace AE::PluginServices::Tests {
namespace {
TEST(PluginLevelPanel, OwnershipVisibilityFocusResumptionAndUnload) {
    const auto scratch = ::AE::Tests::MakeTestCaseDirectory("level_panel");
    Core::EngineConfig config{};
    config.headless = true;
    config.projectContentRoot = scratch / "Content";
    std::filesystem::create_directories(config.projectContentRoot);
    config.assetDatabaseFilePath = scratch / "project.aeassetdb";
    config.logFilePath = scratch / "editor.log";
    config.settingsFilePath = scratch / "settings.json";
    config.projectSettingsFilePath = scratch / "project_settings.json";
    config.inputMapFilePath = scratch / "input_map.json";
    config.saveDirectoryPath = scratch / "saves";
    config.shaderCachePath = scratch / "shader_cache";
    config.shaderSourceRealDirectory = ::AE::Tests::RepositoryRoot() / "Engine/Runtime/RHI/Shader/built_in";
    config.shaderSourceMountPrefix = "shaders";
    Core::EngineCore engine(config);
    engine.Init();
    ASSERT_TRUE(engine.Load());
    {
        Editor::Editor editor(engine.GetServices(), config.projectContentRoot / "main.aescene", 16U, &engine);
        editor.Init();
        Plugins::PluginServiceRegistry registry;
        ASSERT_TRUE(RegisterEditorPluginServices(registry));
        BindEditor(&editor, scratch);
        struct Cleanup {
            Plugins::PluginServiceRegistry& registry;
            Editor::Editor& editor;
            ~Cleanup() {
                BindEditor(nullptr);
                UnregisterEditorPluginServices(registry);
                editor.Shutdown();
            }
        } cleanup{registry, editor};

        const std::vector<std::string> capabilities{AE_CAPABILITY_EDITOR_UI, AE_CAPABILITY_EDITOR_LEVEL_PANEL,
                                                    AE_CAPABILITY_EDITOR_PLAY_INPUT};
        Plugins::PluginHostContext owner("test.owner", capabilities, &registry, nullptr);
        Plugins::PluginHostContext other("test.other", capabilities, &registry, nullptr);
        Plugins::PluginHostContext denied("test.denied", {}, &registry, nullptr);
        const auto* host = owner.Host();
        const auto* panels = static_cast<const AeLevelPanelService*>(host->getService(host, AE_SERVICE_LEVEL_PANEL));
        const auto* input = static_cast<const AePlayInputService*>(host->getService(host, AE_SERVICE_PLAY_INPUT));
        const auto* ui = static_cast<const AeUiService*>(host->getService(host, AE_SERVICE_UI));
        ASSERT_TRUE(panels && input && ui);
        EXPECT_FALSE(denied.Host()->getService(denied.Host(), AE_SERVICE_PLAY_INPUT));
        EXPECT_EQ(input->read(denied.Host(), nullptr), AE_ERR_DENIED);
        EXPECT_EQ(input->read(host, nullptr), AE_ERR_INVALID_ARGUMENT);
        struct Capture {
            const AePlayInputService* input;
            const AeHost* host;
            const AeHost* other;
            AePlayInputSnapshot sample{};
            AeResult result = AE_ERR_FAILED;
        } capture{input, host, other.Host()};
        auto& out = capture.sample;
        out.structSize = sizeof(out);
        EXPECT_EQ(input->read(host, &out), AE_ERR_DENIED);
        std::thread worker([&] { EXPECT_EQ(input->read(host, &out), AE_ERR_WRONG_THREAD); });
        worker.join();
        const AeLevelPanelDesc desc{sizeof(desc), "Inspect", ui->create(host, AE_WIDGET_VBOX),
            [](void* user, AeLevelPanelFrame* frame) {
                auto& c = *static_cast<Capture*>(user);
                EXPECT_EQ(c.input->read(c.other, &c.sample), AE_ERR_DENIED);
                c.result = c.input->read(c.host, &c.sample);
                frame->markers[0] = {0.25F, 0.75F};
                frame->markers[1] = {-1, 0};
                frame->markerCount = 2;
            }, &capture};
        EXPECT_EQ(panels->show(other.Host(), &desc), AE_ERR_INVALID_ARGUMENT);
        ASSERT_EQ(panels->show(host, &desc), AE_OK);
        ASSERT_EQ(panels->show(host, &desc), AE_OK);
        ASSERT_EQ(Editor::LevelPanels().size(), 1U);
        auto panel = Editor::LevelPanels().front();
        using Frame = Editor::LevelPanelFrame;
        auto& keys = engine.GetServices().GetInputSystem();
        const auto step = [&](Frame::Input mode, bool visible = true) {
            panel->shown = visible;
            panel->markers.clear();
            panel->frame({mode, {100, 100, 800, 450}}, *panel);
        };
        step(Frame::Input::Live, false);
        EXPECT_EQ(capture.result, AE_ERR_DENIED);
        EXPECT_TRUE(panel->markers.empty());
        step(Frame::Input::Waiting);
        EXPECT_EQ(out.state, AE_PLAY_WAITING);
        EXPECT_TRUE(panel->markers.empty());
        step(Frame::Input::Live);
        EXPECT_EQ(out.state, AE_PLAY_LIVE);
        EXPECT_EQ(panel->markers.size(), 1U);
        keys.SetKeyState(Input::KeyCode::W, true);
        keys.Update();
        step(Frame::Input::Live);
        EXPECT_EQ(out.controlCount, 1U);
        EXPECT_TRUE(keys.WasKeyPressedThisFrame(Input::KeyCode::W));
        step(Frame::Input::Blocked);
        EXPECT_EQ(out.controlCount, 0U);
        EXPECT_TRUE(panel->markers.empty());
        step(Frame::Input::Live);
        EXPECT_EQ(out.state, AE_PLAY_BLOCKED); // Held across focus change.
        keys.SetKeyState(Input::KeyCode::W, false);
        keys.Update();
        step(Frame::Input::Live);
        EXPECT_EQ(out.state, AE_PLAY_LIVE);
        EXPECT_EQ(out.controlCount, 0U);
        EXPECT_EQ(panels->close(other.Host()), AE_OK);
        EXPECT_EQ(Editor::LevelPanels().size(), 1U);
        EXPECT_EQ(panels->close(host), AE_OK);
        EXPECT_TRUE(Editor::LevelPanels().empty());
        EXPECT_EQ(input->read(host, &out), AE_ERR_DENIED);
        ASSERT_EQ(panels->show(host, &desc), AE_OK);
        owner.RunUnload();
        EXPECT_TRUE(Editor::LevelPanels().empty());
        EXPECT_EQ(panels->show(host, &desc), AE_ERR_SHUTTING_DOWN);
        other.RunUnload();
    }
    engine.Shutdown();
}
} // namespace
} // namespace AE::PluginServices::Tests
