// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <gtest/gtest.h>

#include <string_view>
#include <utility>

#include "Support/headless_prism_test_host.h"
#include "editor_chrome.h"
#include "prism/Canvas.h"
#include "prism/Frames.h"

namespace AE::Editor {
namespace {

prism::Widget* FindControl(prism::Widget& root, const std::string_view name) {
    if (root.accessName() == name) return &root;
    for (const auto& child : root.children()) {
        if (auto* found = FindControl(*child, name)) return found;
    }
    return nullptr;
}

TEST(EditorExperimentalChrome, HomePrecedesViewportAndInvokesHubAction) {
    AE::Tests::HeadlessPrismTestHost host;
    ASSERT_TRUE(host.Init());
    int count = 0;
    EditorHeaderDesc desc;
    desc.mainWindow = true;
    desc.onReturnToHub = [&count] { ++count; };
    desc.documentTab = prism::make<DocumentTab>();
    const auto viewport = desc.documentTab;
    const auto header = BuildEditorHeader(std::move(desc));
    header->arrange({0.0F, 0.0F, 340.0F, header->measure({340.0F, 720.0F}).y});

    auto* home = FindControl(*header, "Return to Hub");
    ASSERT_NE(home, nullptr);
    EXPECT_FLOAT_EQ(home->rect().y, viewport->rect().y);
    EXPECT_LE(home->rect().right(), viewport->rect().x);
    EXPECT_GT(home->rect().y, TitleRowHeight());
    EXPECT_GE(home->rect().w, 40.0F);
    EXPECT_EQ(header->hitTest(home->rect().center()), home);
    EXPECT_TRUE(home->accessActivate());
    EXPECT_EQ(count, 1);
}

TEST(EditorExperimentalChrome, ActiveTabAndCommandSurfaceJoinWithoutDivider) {
    AE::Tests::HeadlessPrismTestHost host;
    ASSERT_TRUE(host.Init());
    EditorHeaderDesc desc;
    desc.mainWindow = true;
    desc.onReturnToHub = [] {};
    desc.documentTab = prism::make<DocumentTab>();
    const auto viewport = desc.documentTab;
    auto other = prism::make<DocumentTab>();
    other->setName("Level Blueprint");
    other->setActive(false);
    desc.afterDocumentTab.push_back(other);
    desc.toolbarRow = prism::hbox();
    const auto header = BuildEditorHeader(std::move(desc));
    constexpr int width = 640;
    const float height = header->measure({static_cast<float>(width), 400.0F}).y;
    header->arrange({0.0F, 0.0F, static_cast<float>(width), height});

    prism::Canvas canvas;
    canvas.resize(width, static_cast<int>(height) + 2);
    const auto painted = [&](const prism::Rect rect, const int offsetY) {
        return canvas.pixels()[(static_cast<int>(rect.bottom()) + offsetY) * width +
                               static_cast<int>(rect.right()) - 9];
    };
    header->paint(canvas);
    EXPECT_EQ(painted(viewport->rect(), -1), painted(viewport->rect(), 0));
    EXPECT_NE(painted(other->rect(), -2), painted(other->rect(), 0));
    viewport->setActive(false);
    other->setActive(true);
    header->paint(canvas);
    EXPECT_EQ(painted(other->rect(), -1), painted(other->rect(), 0));
}

TEST(EditorExperimentalChrome, LevelBlueprintTabHasFlatTopAndKeepsCloseTarget) {
    AE::Tests::HeadlessPrismTestHost host;
    ASSERT_TRUE(host.Init());
    auto strip = prism::make<DocumentTabStrip>();
    strip->setConnected(true);
    strip->setTabs({{"0", "Level Blueprint", prism::Icon::LevelBlueprint, false}});
    strip->arrange({0.0F, 0.0F, 200.0F, TabRowHeight()});
    strip->setSelected(0);

    prism::Canvas canvas;
    canvas.resize(200, 64);
    canvas.clear(prism::theme().header);
    strip->paint(canvas);
    const auto tab = strip->tabRect(0);
    const auto pixel = [&](int x, int y) { return canvas.pixels()[y * canvas.width() + x]; };
    const int left = static_cast<int>(tab.x);
    const int top = static_cast<int>(tab.y);
    const int bottom = static_cast<int>(tab.bottom());
    EXPECT_EQ(pixel(left, top), prism::theme().panel.argb()); // square corner, no cap
    EXPECT_EQ(pixel(left, bottom - 1), prism::theme().panel.argb());
    EXPECT_EQ(pixel(left, top - 1), prism::theme().header.argb());

    int closed = -1;
    strip->onClose = [&](int index) { closed = index; };
    prism::MouseEvent close;
    close.button = prism::MouseButton::Left;
    close.pos = strip->closeRect(0).center();
    EXPECT_TRUE(strip->onMouseDown(close));
    EXPECT_EQ(closed, 0);
}

TEST(EditorExperimentalChrome, NarrowViewportToolsRemainReachableThroughOverflow) {
    AE::Tests::HeadlessPrismTestHost host;
    ASSERT_TRUE(host.Init());
    auto tools = prism::hbox();
    for (int index = 0; index < 10; ++index) tools->add(ToolButton(prism::Icon::Settings, "Gizmo Settings"));
    const auto lastTool = tools->children().back();
    const auto viewport = WrapViewportToolbar(tools);
    const float height = viewport->measure({160.0F, 40.0F}).y;
    viewport->arrange({20.0F, 0.0F, 160.0F, height});
    EXPECT_GT(lastTool->rect().center().x, viewport->rect().right());
    EXPECT_EQ(viewport->hitTest(lastTool->rect().center()), nullptr);

    prism::MouseEvent next;
    next.button = prism::MouseButton::Left;
    next.pos = {viewport->rect().right() - 4.0F, height * 0.5F};
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(viewport->onMouseDown(next));
        viewport->arrange(viewport->rect());
    }
    EXPECT_EQ(viewport->hitTest(lastTool->rect().center()), lastTool.get());
}

TEST(EditorExperimentalChrome, SecondaryAndToolWindowsUseSameRowsWithoutHub) {
    AE::Tests::HeadlessPrismTestHost host;
    ASSERT_TRUE(host.Init());
    EditorHeaderDesc desc;
    desc.documentTab = prism::make<DocumentTab>();
    desc.documentTab->setName("Player");
    desc.documentTab->setFallbackIcon(prism::Icon::LayoutViewport);
    desc.menus.push_back({"File", [] { return std::vector<prism::MenuItem>{}; }});
    const auto header = BuildEditorHeader(std::move(desc));
    const auto tool = BuildToolWindowTitleBar("Project Settings", prism::Icon::Settings, [] {});
    for (const auto& root : {header, tool}) {
        root->arrange({0, 0, 360, root->measure({360, 720}).y});
        EXPECT_NE(FindControl(*root, "Afterlight Engine"), nullptr);
        EXPECT_EQ(FindControl(*root, "Return to Hub"), nullptr);
    }
    auto* assetTab = FindControl(*header, "Player");
    auto* toolTab = FindControl(*tool, "Project Settings");
    auto* menu = FindControl(*header, "Editor menus");
    ASSERT_NE(assetTab, nullptr);
    ASSERT_NE(toolTab, nullptr);
    ASSERT_NE(menu, nullptr);
    EXPECT_FLOAT_EQ(assetTab->rect().y, toolTab->rect().y);
    EXPECT_FLOAT_EQ(assetTab->rect().h, TabRowHeight());
    EXPECT_LE(menu->rect().bottom(), assetTab->rect().y);
}

TEST(EditorExperimentalChrome, ViewportToolsAndImageShareFrameWithoutOverlapping) {
    AE::Tests::HeadlessPrismTestHost host;
    ASSERT_TRUE(host.Init());
    auto tools = prism::hbox();
    int count = 0;
    auto rotate = ToolButton(prism::Icon::Rotate, "Rotate");
    rotate->onClick = [&count] { ++count; };
    tools->add(rotate);
    const auto controls = WrapViewportToolbar(tools);
    const auto image = prism::make<prism::Spacer>();
    auto viewport = FrameEditorViewport(image, controls);
    viewport->measure({360, 240});
    viewport->arrange({60, 90, 360, 240});
    EXPECT_GE(image->rect().y, controls->rect().bottom());
    EXPECT_GE(controls->rect().x, viewport->rect().x);
    EXPECT_EQ(viewport->hitTest(rotate->rect().center()), rotate.get());
    EXPECT_TRUE(rotate->accessActivate());
    EXPECT_EQ(count, 1);
}

} // namespace
} // namespace AE::Editor
