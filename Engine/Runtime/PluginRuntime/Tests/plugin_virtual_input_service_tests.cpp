// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_virtualinput.h"
#include "native_plugin_host.h"
#include "plugin_host_context.h"
#include "plugin_services_runtime.h"
#include "engine_core.h"
#include "editor.h"
#include "editor_host.h"
#include "editor_widget_palette.h"
#include "Support/test_scratch.h"

#include <algorithm>
#include <filesystem>
#include <gtest/gtest.h>

namespace AE::PluginRuntime::Tests {
namespace {

TEST(PluginVirtualInputService, BundledPluginRegistersPaletteProfileAndReleasesOnUnload) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(RegisterRuntimePluginServices(services));
    EXPECT_EQ(ActiveVirtualInputProfile(), nullptr);
    const auto entry = services.Find(AE_SERVICE_VIRTUAL_INPUT);
    ASSERT_NE(entry.table, nullptr);
    EXPECT_EQ(entry.requiredCapability, AE_CAPABILITY_VIRTUAL_INPUT);
    const auto* table = static_cast<const AeVirtualInputService*>(entry.table);
    constexpr AeVirtualInputProfile testProfile{sizeof(AeVirtualInputProfile),
        "Joystick", "Button", "Region", "Fill", "MoveHorizontal", "MoveForward", "Jump"};
    Plugins::PluginHostContext denied("test.virtual.denied", {}, &services, nullptr);
    EXPECT_EQ(table->registerProfile(denied.Host(), &testProfile), AE_ERR_DENIED);
    EXPECT_EQ(ActiveVirtualInputProfile(), nullptr);

    // Exercise the actual bundled artifact and its SDK registration, not a stand-in profile.
    const auto pluginFolder = std::filesystem::path(AE_MOTIONRIG_LIBRARY_PATH).parent_path().parent_path() /
                              "VirtualInput";
#ifdef _WIN32
    const auto library = pluginFolder / "VirtualInputLibrary.dll";
#else
    const auto library = pluginFolder / "libVirtualInputLibrary.so";
#endif
    ASSERT_TRUE(std::filesystem::is_regular_file(pluginFolder / "VirtualInput.aplug"));
    ASSERT_TRUE(std::filesystem::is_regular_file(library));
    Plugins::NativePluginRegistry registry;
    Plugins::NativePluginHost host(registry, &services);
    const auto scratch = AE::Tests::MakeTestCaseDirectory("virtual_input_palette");
    Core::EngineConfig config{};
    config.headless = true;
    config.enableConsoleLogging = false;
    config.settingsFilePath = scratch / "settings.json";
    config.assetDatabaseFilePath = scratch / "assets.json";
    config.saveDirectoryPath = scratch / "saves";
    config.shaderCachePath = scratch / "shader-cache";
    Core::EngineCore engine(config);
    engine.Init();
    ASSERT_TRUE(engine.Load());
    Editor::Editor editor(engine.GetServices(), scratch / "palette.asset");
    Editor::EditorHost editorHost;
    const auto palette = [&] {
        auto entries = Editor::EditorEntityPaletteTestAccess::Entries(editor, editorHost);
        std::erase_if(entries, [](const Editor::WidgetPaletteEntry& e) { return e.category != "VIRTUAL INPUT"; });
        return entries;
    };
    EXPECT_TRUE(palette().empty());
    const auto revision = VirtualInputProfileRevision();
    const auto loaded = host.Load(library);
    ASSERT_TRUE(loaded.IsLoaded()) << loaded.message;
    ASSERT_NE(ActiveVirtualInputProfile(), nullptr);
    EXPECT_STREQ(ActiveVirtualInputProfile()->joystickLabel, "Virtual Joystick");
    EXPECT_STREQ(ActiveVirtualInputProfile()->buttonLabel, "Virtual Button");
    EXPECT_STREQ(ActiveVirtualInputProfile()->lookLabel, "Touch Look Region");
    EXPECT_STREQ(ActiveVirtualInputProfile()->fillLabel, "Full Rect");
    EXPECT_EQ(VirtualInputProfileRevision(), revision + 1U);
    const auto widgets = palette();
    ASSERT_EQ(widgets.size(), 4U);
    EXPECT_EQ(widgets[0].id, "VirtualJoystick");
    EXPECT_EQ(widgets[1].id, "VirtualButton");
    EXPECT_EQ(widgets[2].id, "TouchLookRegion");
    EXPECT_EQ(widgets[3].id, "FullRect");
    EXPECT_FALSE(widgets[3].draggable);
    Plugins::PluginHostContext second("test.virtual.second", {AE_CAPABILITY_VIRTUAL_INPUT}, &services, nullptr);
    EXPECT_EQ(table->registerProfile(second.Host(), &testProfile), AE_ERR_BUSY);

    ASSERT_TRUE(host.Unload("ae.virtualinput"));
    EXPECT_EQ(ActiveVirtualInputProfile(), nullptr);
    EXPECT_EQ(VirtualInputProfileRevision(), revision + 2U);
    EXPECT_TRUE(palette().empty());
    ASSERT_EQ(table->registerProfile(second.Host(), &testProfile), AE_OK);
    EXPECT_NE(ActiveVirtualInputProfile(), nullptr);
    second.RunUnload();
    EXPECT_EQ(ActiveVirtualInputProfile(), nullptr);
    UnregisterRuntimePluginServices(services);
}

} // namespace
} // namespace AE::PluginRuntime::Tests
