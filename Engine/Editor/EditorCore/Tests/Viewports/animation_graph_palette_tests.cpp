// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "Support/headless_prism_test_host.h"
#include "Support/test_scratch.h"
#include "anim_graph/editor_anim_graph_panel.h"
#include "animation_external_node.h"
#include "editor.h"
#include "engine_core.h"
#include "prism/Application.h"

namespace AE::Editor {
namespace {

TEST(EditorTest, AnimationAddNodePaletteRefreshesWhenPluginTypesChange) {
    struct TestNode final : Scene::IAnimationExternalNodeType {
        explicit TestNode(bool visible = true) : offered(visible) {}
        std::string_view TypeName() const noexcept override { return offered ? "palette_test.dynamic_node" : "palette_test.saved_node"; }
        bool OfferedInPalette() const noexcept override { return offered; }
        bool offered;
        std::string Validate(const Scene::AnimationGraphNode&) const override { return {}; }
        std::unique_ptr<Scene::IAnimationExternalNodeInstance> Create(const Scene::AnimationGraphNode&) const override {
            return {};
        }
        std::vector<Scene::AnimationExternalField> Fields(const Scene::AnimationGraphNode&) const override {
            Scene::AnimationExternalField field;
            field.name = "setting";
            return {std::move(field)};
        }
    };
    const auto scratch = ::AE::Tests::MakeTestCaseDirectory("animation_add_node_palette");
    Core::EngineConfig config{};
    config.headless = true;
    config.logFilePath = scratch / "editor.log";
    config.settingsFilePath = scratch / "settings.json";
    config.projectSettingsFilePath = scratch / "project.json";
    config.inputMapFilePath = scratch / "input.json";
    config.assetDatabaseFilePath = scratch / "assets.json";
    config.saveDirectoryPath = scratch / "saves";
    config.shaderCachePath = scratch / "shaders";
    Core::EngineCore engine(config);
    engine.Init();
    ASSERT_TRUE(engine.Load());
    {
        ::AE::Tests::HeadlessPrismTestHost uiHost;
        ASSERT_TRUE(uiHost.Init());
        Editor editor(engine.GetServices(), scratch / "scene.asset");
        EditorAnimGraphPanel panel(editor);
        const auto root = panel.Build();
        auto findGraph = [](auto&& self, prism::Widget& widget) -> prism::BlueprintGraph* {
            if (auto* graph = dynamic_cast<prism::BlueprintGraph*>(&widget); graph != nullptr) {
                return graph;
            }
            for (const auto& child : widget.children()) {
                if (auto* graph = self(self, *child); graph != nullptr) {
                    return graph;
                }
            }
            return nullptr;
        };
        const auto* graph = findGraph(findGraph, *root);
        ASSERT_NE(graph, nullptr);
        const auto pluginNodeCount = [&] {
            return std::ranges::count_if(graph->nodeLibrary(), [](const auto& spec) {
                return spec.keywords.find("palette_test.dynamic_node") != std::string::npos;
            });
        };
        EXPECT_EQ(pluginNodeCount(), 0);
        const auto socket = std::ranges::find_if(graph->nodeLibrary(), [](const auto& spec) {
            return spec.name == "Socket Binding";
        });
        ASSERT_NE(socket, graph->nodeLibrary().end());
        EXPECT_EQ(socket->category, "Bones");
        const auto created = socket->make();
        EXPECT_EQ(created.inputs.size(), 1U);
        EXPECT_EQ(created.outputs.size(), 1U);
        auto& registry = Scene::AnimationExternalNodes();
        ASSERT_TRUE(registry.Register(std::make_shared<TestNode>()));
        panel.Refresh(0.0, true);
        EXPECT_EQ(pluginNodeCount(), 1);
        panel.Refresh(0.0, true);
        EXPECT_EQ(pluginNodeCount(), 1) << "refresh must not duplicate the entry";
        ASSERT_TRUE(registry.Register(std::make_shared<TestNode>(false)));
        panel.Refresh(0.0, true);
        EXPECT_TRUE(std::ranges::none_of(graph->nodeLibrary(), [](const auto& spec) {
            return spec.keywords.find("palette_test.saved_node") != std::string::npos;
        }));
        Scene::AnimationGraphNode existing;
        ASSERT_TRUE(Scene::InitializeAnimationExternalNode(existing, "palette_test.saved_node"));
        EXPECT_EQ(Scene::DescribeAnimationExternalNode(existing).size(), 1U);
        EXPECT_TRUE(registry.Unregister("palette_test.saved_node"));
        EXPECT_TRUE(registry.Unregister("palette_test.dynamic_node"));
        panel.Refresh(0.0, true);
        EXPECT_EQ(pluginNodeCount(), 0);
    }
    engine.Shutdown();
}

} // namespace
} // namespace AE::Editor
