// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_shell.h"
#include "editor_dock_toolbar.h"
#include "editor_outliner_page.h"
#include "editor_outliner_search.h"
#include "editor_prefab_overrides.h"
#include "editor_level_panel.h"
#include "ui_text_input_component.h"
#include "scene_component_metadata.h"
#include "editor_asset_type_extension.h"
#include "prism/Frames.h"
#include "editor_soft_keyboard.h"
#include "editor_plugins_window.h"
#include "editor_layout_store.h"
#include "editor_shortcut_keys.h"
#include "prism/Cards.h"
#include "prism/AssetBrowser.h"
#include "png_metadata.h"
#include "editor_object_menu.h"
#include "i_asset_database.h"
#include "prefab_instance_component.h"

#include "editor_ui_scale.h"
#include "editor_chrome.h"

#include "editor.h"
#include "editor_settings.h"
#include "i_window_manager.h"
#include "glfw_window_handle.h"
#include "frame_stats.h"
#include "engine_core.h"
#include "scene_object_registry.h"
#include "scene_object_type.h"
#include "level_blueprint_component.h"
#include "scene_root.h"
#include "EditorCore/Blueprint/Nodes/Level/blueprint_level_nodes.h"
#include "terrain_3d.h"

#include "prism/Containers.h"
#include "prism/Canvas.h"
#include "prism/Controls.h"
#include "editor_viewport_resize.h"
#include "prism/EngineView.h"
#include "prism/Menu.h"
#include "prism/SearchMenu.h"
#include "editor_add_objects.h"
#include "prism/Tabs.h"
#include "prism/TextInput.h"
#include "prism/Docking.h"
#include "prism/DragDrop.h"
#include "prism/Layouts.h"
#include "prism/Theme.h"
#include "prism/Views.h"

#include <GLFW/glfw3.h>

#if defined(__ANDROID__)
#include "android_glfw.h"
#endif

#include <algorithm>
#include <chrono>
#include <cctype>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <system_error>

namespace AE::Editor {
namespace {

using SceneObjectKind = Scene::Objects::SceneObjectKind;

constexpr std::initializer_list<SceneObjectKind> kPaletteShapes{
    SceneObjectKind::BoxMesh3D, SceneObjectKind::SphereMesh3D, SceneObjectKind::PlaneMesh3D,
    SceneObjectKind::MeshInstance3D, SceneObjectKind::LODGroup3D};
constexpr char kShapeDragTag[] = "Afterlight.Level.Shape";

bool IsLevelPaletteShape(const SceneObjectKind kind) {
    const auto* descriptor = Scene::Objects::FindSceneObjectDescriptor(kind);
    return std::ranges::find(kPaletteShapes, kind) != kPaletteShapes.end() && descriptor &&
           descriptor->libraryCreatable && IsObjectOffered(kind, AddObjectContext::Level);
}

class ShapePaletteButton final : public prism::Button {
public:
    ShapePaletteButton(std::string name, EditorIcons::Image icon, SceneObjectKind kind)
        : Button(std::move(name), prism::Icon::None, prism::ButtonStyle::Flat), m_kind(kind), m_icon(icon) {
        setTooltip("Drag into the viewport or click to add");
    }
    prism::Vec2 measure(prism::Vec2) override {
        const auto& t = prism::theme();
        return m_desired = constrain({std::ceil(t.ui->width(text())) + 40.0F, std::max(28.0F, t.minTarget)});
    }
    void paint(prism::Canvas& c) override {
        const auto r = rect();
        const auto& t = prism::theme();
        c.pushClip(r);
        if (hovered() && enabled()) c.fillRoundRect(r, 3.0F, t.rowHover);
        PaintEntry(c, r, text(), m_icon, m_kind, enabled() ? t.text : t.textDisabled);
        prism::drawFocusRing(c, *this, r);
        c.popClip();
    }
    bool onMouseDown(const prism::MouseEvent& e) override {
        if (!Button::onMouseDown(e)) return false;
        m_press = e.pos;
        return true;
    }
    bool onMouseUp(const prism::MouseEvent& e) override {
        m_press.reset();
        return Button::onMouseUp(e);
    }
    bool onMouseMove(const prism::MouseEvent& e) override {
        if (!m_press || (e.pos - *m_press).length() < 7.0F || !prism::Application::exists()) return false;
        m_press.reset();
        Button::onMouseLeave();
        auto drag = std::make_shared<prism::DragDropOperation>(kShapeDragTag);
        drag->setPayload(m_kind);
        drag->effect = prism::DragDropEffect::Copy;
        drag->setDecorator([label = text(), icon = m_icon, kind = m_kind](prism::Canvas& c, prism::Vec2 at) {
            const auto& t = prism::theme();
            const prism::Rect chip{at.x + 12.0F, at.y + 12.0F, t.ui->width(label) + 44.0F, 28.0F};
            c.fillRoundRect(chip, 4.0F, t.panel);
            c.strokeRoundRect(chip, 4.0F, t.borderStrong);
            PaintEntry(c, chip, label, icon, kind, t.text);
        });
        prism::Application::get().startDragDrop(std::move(drag));
        return true;
    }

private:
    static void PaintEntry(prism::Canvas& c, prism::Rect r, std::string_view label,
                           EditorIcons::Image image, SceneObjectKind kind, prism::Color ink) {
        const prism::Rect box{r.x + 8.0F, std::floor(r.center().y - 9.0F), 18.0F, 18.0F};
        if (image) {
            c.blitBlend(image.pixels, image.size, image.size, image.size, box);
        } else {
            const auto glyph = ObjectKindGlyph(kind);
            prism::drawIcon(c, glyph == prism::Icon::None ? prism::Icon::Cube : glyph, box, ink);
        }
        c.textIn(*prism::theme().ui, {r.x + 34.0F, r.y, std::max(0.0F, r.w - 42.0F), r.h},
                 label, ink, prism::HAlign::Left, true);
    }

    SceneObjectKind m_kind;
    EditorIcons::Image m_icon;
    std::optional<prism::Vec2> m_press;
};


constexpr float kViewportTabWidth = 160.0F;

// Keep a visible outline even when the current-level menu is idle. Leave the
// bar visible through the control so it does not look like a second active tab.
class LevelSelectorButton final : public prism::Button {
public:
    LevelSelectorButton() : Button("Untitled", prism::Icon::ChevronDown, prism::ButtonStyle::Flat) {
        setTooltip("Current level. Open level commands");
        setAccessName("Current level commands");
    }

    prism::Vec2 measure(prism::Vec2) override {
        return m_desired = constrain({kViewportTabWidth, TabRowHeight()});
    }

    void paint(prism::Canvas& c) override {
        prism::Button::paint(c);
        const auto r = rect();
        if (r.w > 2.0F && r.h > 2.0F) {
            const auto& t = prism::theme();
            c.strokeRoundRect(r.deflated(prism::Margin(1.0F)), 4.0F,
                              enabled() ? t.borderStrong : t.borderSoft);
        }
    }
};

// This is only the first Level command row. The denser viewport-gizmo row keeps its existing
// icon scale. All input behavior (including keyboard, accessibility and focus) stays on Button.
class LevelCommandButton final : public prism::Button {
public:
    enum class Mark { Save, Play, Pause, Step, Stop, Restart, AddObject, Terrain, LevelBlueprint };

    LevelCommandButton(Mark mark, std::string tooltip) : Button({}, prism::Icon::None, prism::ButtonStyle::Flat),
                                                         m_mark(mark) {
        setAccessName(tooltip);
        setTooltip(std::move(tooltip));
    }

    prism::Vec2 measure(prism::Vec2) override {
        const float width = m_mark == Mark::Terrain
            ? std::max(54.0F, std::ceil(prism::theme().small->width("Terrain")) + 12.0F)
            : 39.0F;
        return m_desired = constrain({width, 36.0F});
    }

    void paint(prism::Canvas& c) override {
        const auto r = rect();
        const auto& t = prism::theme();
        // Apply theme-aware color to the glyph, not the button plate. Keep
        // disabled actions recognizable without making them look clickable.
        auto base = t.text;
        switch (m_mark) {
        case Mark::Play: base = t.success; break;
        case Mark::Pause: base = t.warning; break;
        case Mark::Step: base = t.warning.mix(t.text, 0.58F); break;
        case Mark::Stop: base = t.error; break;
        case Mark::Restart: base = t.text.mix(t.success, 0.28F); break;
        case Mark::Terrain: base = t.success.mix(t.warning, 0.48F).mix(t.text, 0.16F); break;
        case Mark::Save:
        case Mark::AddObject:
        case Mark::LevelBlueprint: break;
        }
        const auto ink = !enabled() ? base.mix(t.textDisabled, 0.56F)
                       : (hovered() || focused()) ? base.mix(t.textBright, 0.28F)
                       : base;
        const auto mid = r.center();
        const float x = std::floor(mid.x - 14.0F);
        const float y = std::floor(mid.y - 14.0F);
        const auto p = [x, y](float px, float py) { return prism::Vec2{x + px, y + py}; };
        const auto line = [&](float x0, float y0, float x1, float y1) {
            c.line(p(x0, y0), p(x1, y1), ink, 1.65F);
        };
        c.pushClip(r);
        switch (m_mark) {
        case Mark::Save:
            c.polyline(std::array{p(5, 4), p(19, 4), p(23, 8), p(23, 23), p(5, 23)}, ink, 1.65F, true);
            c.polyline(std::array{p(9, 4), p(9, 10), p(17, 10), p(17, 4)}, ink, 1.65F);
            c.polyline(std::array{p(9, 23), p(9, 14), p(19, 14), p(19, 23)}, ink, 1.65F);
            line(13, 17, 16, 17);
            break;
        case Mark::Play:
            c.fillPolygon(std::array{p(7, 4), p(24, 14), p(7, 24)}, ink);
            break;
        case Mark::Pause:
            c.fillRoundRect({x + 7, y + 5, 5, 18}, 1.0F, ink);
            c.fillRoundRect({x + 16, y + 5, 5, 18}, 1.0F, ink);
            break;
        case Mark::Step:
            c.fillPolygon(std::array{p(5, 5), p(20, 14), p(5, 23)}, ink);
            c.fillRoundRect({x + 22, y + 5, 3, 18}, 1.0F, ink);
            break;
        case Mark::Stop:
            c.fillRoundRect({x + 5, y + 5, 18, 18}, 1.5F, ink);
            break;
        case Mark::AddObject:
            // Three filled faces distinguish the cube without an extra button plate.
            c.fillPolygon(std::array{p(2, 9), p(11, 4), p(20, 9), p(11, 14)}, ink.mix(t.textBright, 0.30F));
            c.fillPolygon(std::array{p(2, 9), p(11, 14), p(11, 24), p(2, 19)}, ink.mix(t.panel, 0.29F));
            c.fillPolygon(std::array{p(11, 14), p(20, 9), p(20, 19), p(11, 24)}, ink.mix(t.panel, 0.48F));
            c.fillRoundRect({x + 21, y + 20, 8, 2}, 1.0F, ink);
            c.fillRoundRect({x + 24, y + 17, 2, 8}, 1.0F, ink);
            break;
        case Mark::Terrain:
            // A shaded peak and a lower ridge sit above the label in the same hit area.
            c.fillPolygon(std::array{p(13, 15), p(21, 4), p(29, 15)}, ink.mix(t.panel, 0.42F));
            c.fillPolygon(std::array{p(0, 15), p(11, -1), p(22, 15)}, ink);
            c.fillPolygon(std::array{p(11, -1), p(22, 15), p(14, 15)}, ink.mix(t.panel, 0.26F));
            c.textIn(*t.small, {r.x, r.bottom() - 16.0F, r.w, 15.0F}, "Terrain",
                     enabled() ? t.text : t.textDisabled, prism::HAlign::Center);
            break;
        case Mark::LevelBlueprint:
            prism::drawIcon(c, prism::Icon::LevelBlueprint, {x + 1, y + 2, 24, 24}, ink);
            prism::drawIcon(c, prism::Icon::ChevronDown, {x + 25, y + 11, 8, 8}, ink);
            break;
        case Mark::Restart: {
            // Keep the center open so the heavier arrow remains recognizable.
            std::array<prism::Vec2, 25> arc{};
            for (std::size_t i = 0; i < arc.size(); ++i) {
                const float a = (23.0F + 292.0F * static_cast<float>(i) / 24.0F) * 0.01745329252F;
                arc[i] = p(14.0F + 10.0F * std::cos(a), 15.0F + 10.0F * std::sin(a));
            }
            c.polyline(arc, ink, 3.4F);
            c.fillPolygon(std::array{p(24, 2), p(24, 11), p(15, 11)}, ink);
            break;
        }
        }
        prism::drawFocusRing(c, *this, r.deflated(prism::Margin(2.0F)));
        c.popClip();
    }

private:
    Mark m_mark;
};

struct UtilityPanel { const char* label; prism::Icon icon; };
constexpr std::array<UtilityPanel, 5> kUtilityPanels{{
    {"Asset Table", prism::Icon::AssetBrowser},
    {"Output Log", prism::Icon::OutputLog},
    {"Console", prism::Icon::Terminal},
    {"Profiler", prism::Icon::Profiler},
    {"Search", prism::Icon::Search},
}};

// Fixed launcher row, separate from the movable panel tabs. Keep all launchers
// reachable on narrow windows instead of overflowing past the right edge.
class UtilityDockBar final : public prism::Widget {
public:
    prism::Vec2 measure(const prism::Vec2 avail) override {
        float width = kInset * 2.0F + kGap * static_cast<float>(kUtilityPanels.size() - 1);
        for (const auto& button : children()) width += button->measure(avail).x;
        return m_desired = constrain({width, kButtonHeight + kInsetY * 2.0F});
    }

    void arrange(const prism::Rect r) override {
        m_rect = r;
        const float gaps = kGap * static_cast<float>(kUtilityPanels.size() - 1);
        const float available = std::max(0.0F, r.w - kInset * 2.0F - gaps);
        const float natural = std::max(0.0F, m_desired.x - kInset * 2.0F - gaps);
        const float compact = available / static_cast<float>(kUtilityPanels.size());
        const float height = std::max(0.0F, r.h - kInsetY * 2.0F);
        float x = r.x + kInset;
        for (const auto& button : children()) {
            const float width = available < natural ? compact : button->desired().x;
            button->arrange({x, r.y + kInsetY, width, height});
            x += width + kGap;
        }
    }

    void paint(prism::Canvas& c) override {
        c.fillRect(m_rect, prism::theme().statusBar);
        paintChildren(c);
    }

    bool hitSelf() const override { return false; }

private:
    static constexpr float kInset = 4.0F;
    static constexpr float kInsetY = 1.0F;
    static constexpr float kGap = 2.0F;
    static constexpr float kButtonHeight = 32.0F;
};

// The fixed footer owns the home tabs' click and drag gestures. Split or
// floating groups still have their own visible tab strip and close buttons.
class UtilityDockButton final : public prism::Button {
public:
    UtilityDockButton(const UtilityPanel panel, std::function<prism::TabView*()> host,
                      const prism::Widget* page)
        : Button(panel.label, panel.icon, prism::ButtonStyle::Toolbar), m_host(std::move(host)), m_page(page) {}

    bool onMouseDown(const prism::MouseEvent& e) override {
        if (!Button::onMouseDown(e)) return false;
        if (auto previous = m_source.lock()) previous->cancelTabDrag();
        m_source.reset();
        m_dragging = false;
        if (auto* source = m_host(); source && source->armTabDrag(source->indexOf(m_page), e.pos)) {
            m_source = std::static_pointer_cast<prism::TabView>(source->shared_from_this());
        }
        return true;
    }

    bool onMouseMove(const prism::MouseEvent& e) override {
        if (auto source = m_source.lock(); source && source->onMouseMove(e)) {
            m_dragging = true;
            Button::onMouseLeave(); // releasing a drag must not also click the launcher
            return true;
        }
        return false;
    }

    bool onMouseUp(const prism::MouseEvent& e) override {
        const bool wasDragging = std::exchange(m_dragging, false);
        auto source = m_source.lock();
        m_source.reset();
        if (source) {
            // Ignore release on the footer and Android's synthetic off-window cancel.
            if (wasDragging && e.pos.x >= 0.0F && e.pos.y >= 0.0F && parent() &&
                !parent()->rect().contains(e.pos)) {
                source->onMouseMove(e); // resolve the final drop position, not a stale hover
                return source->onMouseUp(e);
            }
            source->cancelTabDrag();
        }
        return wasDragging || Button::onMouseUp(e);
    }

    prism::Cursor cursor() const override { return m_dragging ? prism::Cursor::SizeAll : Button::cursor(); }

private:
    std::function<prism::TabView*()> m_host;
    const prism::Widget* m_page;
    std::weak_ptr<prism::TabView> m_source;
    bool m_dragging = false;
};

[[nodiscard]] bool IsUnder(const prism::Widget* widget, const prism::Widget* ancestor) {
    for (; widget != nullptr; widget = widget->parent()) {
        if (widget == ancestor) return true;
    }
    return false;
}

[[nodiscard]] bool HasDockPages(const prism::Widget& root) {
    if (const auto* tabs = dynamic_cast<const prism::TabView*>(&root)) return tabs->count() > 0;
    return std::any_of(root.children().begin(), root.children().end(),
                       [](const auto& child) { return HasDockPages(*child); });
}

void Hash(std::uint64_t& h, const std::uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
}

void Hash(std::uint64_t& h, const std::string& s) {
    for (const char c : s) {
        Hash(h, static_cast<std::uint64_t>(static_cast<unsigned char>(c)));
    }
}

/// The picture every thumbnail sits on (a dark checker), from the editor's assets.
void LoadThumbnailBackdrop(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return;
    }
    std::vector<std::byte> bytes;
    for (char ch; in.get(ch);) {
        bytes.push_back(static_cast<std::byte>(ch));
    }
    Asset::PngRgba8Image image;
    if (!Asset::DecodePngRgba8Image(bytes, image) || image.width == 0U || image.height == 0U) {
        return;
    }
    const auto* const rgba = reinterpret_cast<const std::uint8_t*>(image.pixels.data());
    std::vector<std::uint32_t> argb(static_cast<std::size_t>(image.width) * image.height);
    for (std::size_t i = 0U; i < argb.size(); ++i) {
        argb[i] = 0xFF000000U | (static_cast<std::uint32_t>(rgba[i * 4U]) << 16U) |
                  (static_cast<std::uint32_t>(rgba[i * 4U + 1U]) << 8U) | static_cast<std::uint32_t>(rgba[i * 4U + 2U]);
    }
    prism::setThumbnailBackdrop(std::move(argb), static_cast<int>(image.width), static_cast<int>(image.height));
}

} // namespace

EditorShell::EditorShell(Editor& editor)
    : m_editor(editor), m_entityEditor(editor, m_host), m_fileDialog(editor, m_host), m_entityClassWindow(editor, m_host),
      m_preferencesWindow(editor, m_host, editor.m_preferencesWindow.visible,
                          [&editor] {
                              EditorSettingsWindow::Source source;
                              source.title = "Editor Preferences";
                              source.registry = &editor.m_settingsRegistry;
                              source.get = [&editor](const std::string_view id) { return editor.GetEditorSetting(id); };
                              source.set = [&editor](const std::string_view id, const Config::SettingValue& value) {
                                  return editor.SetEditorSetting(id, value);
                              };
                              source.note = [] { return std::string("Changes apply at once and are kept with your editor session."); };
                              return source;
                          },
                          &editor.m_preferencesWindow.focusPending),
      m_projectSettingsWindow(editor, m_host, editor.m_projectSettingsWindow.visible,
                              [&editor] {
                                  Config::SettingsDocument& project = editor.m_services->GetProjectSettings();
                                  EditorSettingsWindow::Source source;
                                  source.title = "Project Settings";
                                  source.projectHeader = [&editor] { return BuildProjectMainLevelSettings(editor); };
                                  source.registry = &project.GetRegistry();
                                  source.get = [&project](const std::string_view id) { return project.GetValue(id); };
                                  source.set = [&project](const std::string_view id, const Config::SettingValue& value) {
                                      return project.SetValue(id, value);
                                  };
                                  source.note = [&project] {
                                      const std::string file = project.GetPath().filename().string();
                                      return project.IsDirty() ? "Unsaved changes to " + file + "." : "Saved in " + file + ", with the project.";
                                  };
                                  source.dirty = [&project] { return project.IsDirty(); };
                                  source.save = [&editor] { return editor.SaveProjectSettings(); };
                                  return source;
                              },
                              &editor.m_projectSettingsWindow.focusPending),
      m_shortcutsWindow(editor, m_host), m_inputMapWindow(editor, m_host), m_captureWindow(editor, m_host), m_audioMixerWindow(editor, m_host), m_pluginsWindow(editor, m_host),
      m_packageGameWindow(editor, m_host), m_montageEditor(editor, m_host), m_materialGraphEditor(editor, m_host), m_vfxEditor(editor, m_host), m_retargetEditor(editor, m_host), m_animationLibraryEditor(editor, m_host), m_assetTable(editor), m_details2(editor), m_dockPanels(editor),
      m_viewToolbar(editor), m_levelBlueprint(editor) {
    m_assetTable.onLevelOpened = [this] { ShowLevelViewport(); };
    m_assetTable.onOpenLevelBlueprint = [this](const std::filesystem::path& relative) {
        if (m_editor.GetPlayModeState() != EditorPlayModeState::Edit) return false;
        const auto root = m_editor.GetDocumentSceneRoot();
        const auto& em = m_editor.m_services->GetEntityManager();
        if (!em.IsAlive(root) || !em.HasComponent<Scene::LevelBlueprintComponent>(root)) return false;
        const auto& level = em.GetComponent<Scene::LevelBlueprintComponent>(root);
        for (std::size_t i = 0; i < level.GraphCount(); ++i) {
            const std::filesystem::path graph = level.ContentPath(i);
            if (!graph.empty() && graph.lexically_normal() == relative.lexically_normal()) {
                ShowLevelBlueprint(i);
                return m_shownLevelBlueprint == i;
            }
        }
        return false;
    };
    m_entityEditor.onBrowse = [this](const std::filesystem::path& path) {
        ShowDockPanel(0);
        m_assetTable.RevealFile(path);
        m_host.FocusWindow(EditorHost::kMainWindow);
    };
}

bool EditorShell::SaveVfxEditorScreenshot(const std::filesystem::path& path) {
    return m_vfxEditor.SaveScreenshot(path);
}

bool EditorShell::SaveEntityEditorScreenshot(const std::filesystem::path& path) {
    const Editor::EntityDocumentScope scope(m_editor);
    return m_entityEditor.SaveScreenshot(path);
}

bool EditorShell::SaveMaterialGraphScreenshot(const std::filesystem::path& path) {
    return m_materialGraphEditor.SaveScreenshot(path);
}

// The same real EngineView is mounted into the focused presentation; only its
// container changes. Its final rect is also the existing input/render mapping.
class PlayAspectFrame final : public prism::Widget {
public:
    void SetAspect(const PlayAspect aspect) {
        if (m_aspect == aspect) return;
        m_aspect = aspect;
        relayout();
    }
    void arrange(prism::Rect r) override {
        m_rect = r;
        const auto area = FitPlayArea({r.x,r.y,r.w,r.h},m_aspect);
        for (const auto& child : children()) child->arrange({area.x,area.y,area.w,area.h});
    }
    void paint(prism::Canvas& canvas) override {
        if (m_aspect != PlayAspect::Fill) canvas.fillRect(m_rect,prism::theme().window);
        paintChildren(canvas);
    }
    bool hitSelf() const override { return false; }
private:
    PlayAspect m_aspect = PlayAspect::Fill;
};

EditorShell::~EditorShell() {
    Shutdown();
}

bool EditorShell::Initialize(GLFWwindow* const window, const std::filesystem::path& assetDir) {
    if (!m_host.Initialize(window, assetDir)) {
        return false;
    }
    LoadThumbnailBackdrop(assetDir / "images" / "thumbnail_backdrop.png");
    m_dockPanels.AttachLog();
    m_editor.SetFilePickerHost([this](FilePickerRequest request) { m_fileDialog.Open(std::move(request)); });
    // Dropped from the file manager: imported into the folder the Asset Table shows.
    m_host.onFilesDropped = [this](std::vector<std::filesystem::path> files) {
        const std::filesystem::path root = m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot;
        static_cast<void>(m_editor.ImportExternalFiles(files, root / m_editor.m_assetTableDirectory));
    };
    m_host.SetRoot(BuildLayout());
#if defined(__ANDROID__)
    Window::SetAndroidGlfwPlayTouchHooks([this] {
        const auto loading = m_editor.GetLoadingState();
        return m_editor.GetPlayModeState() == EditorPlayModeState::Playing &&
               m_editor.IsGameWorkspaceActive() && m_viewport && m_viewport->visible() &&
               !loading.startup && !loading.busy && !m_editor.m_playBootSplashActive &&
               !m_host.HasOpaqueFullPage() && m_host.App().activeWindow() == EditorHost::kMainWindow &&
               m_editor.GetActiveServices().GetWindowManager().IsFocused() &&
               !m_host.App().windowHasBlockingPopup(EditorHost::kMainWindow);
    }, [this](const float x, const float y) {
        const float scale = PixelsPerUnit(m_host.CaptureViewInput(m_viewport->rect()).dpiScale);
        const prism::Vec2 point{x / scale, y / scale};
        return m_viewport->rect().contains(point) &&
               !m_host.App().windowHasBlockingPopup(EditorHost::kMainWindow) &&
               !m_host.App().windowWantsPointerAt(EditorHost::kMainWindow, point);
    });
#endif
    // Every keyboard shortcut is an editor command's (the same registry the menus use).
    m_host.App().setShortcutHandler([this](const prism::Key key, const std::uint8_t mods) {
        return DispatchShortcut(key, mods);
    });
    // A game holding the mouse lets go on Escape, whatever has the keyboard, so the editor's own
    // controls (Stop above all) can be reached again.
    m_host.SetKeyHook([this](const int key, const int action) {
        if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS && m_editor.IsGameMouseCaptured()) {
            m_editor.SetGameMouseCaptured(false);
            m_playRevealUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            return true;
        }
        if (key == GLFW_KEY_F11 && action == GLFW_PRESS &&
            m_editor.GetPlayModeState() != EditorPlayModeState::Edit && !m_host.App().platform().singleSurface()) {
            SetPlayPresentation(m_playPresentation == PlayPresentation::Fullscreen ? m_returnFromFullscreen
                                                                                     : PlayPresentation::Fullscreen);
            return true;
        }
        return false;
    });
    return true;
}

void EditorShell::Shutdown() {
    if (m_host.IsReady() && FocusedPlay()) SetPlayPresentation(PlayPresentation::Embedded);
#if defined(__ANDROID__)
    Window::SetAndroidGlfwPlayTouchHooks({}, {});
#endif
    m_packageGameWindow.Shutdown();
    LevelPanels().clear();
    m_editor.SetFilePickerHost({});
    if (m_host.IsReady() && m_fileDialog.WindowId() != 0) {
        m_host.CloseWindow(m_fileDialog.WindowId());
    }
    if (m_host.IsReady() && m_entityEditor.WindowId() != 0) {
        m_host.CloseWindow(m_entityEditor.WindowId());
    }
    for (const int id : {m_preferencesWindow.WindowId(), m_projectSettingsWindow.WindowId(), m_shortcutsWindow.WindowId(), m_inputMapWindow.WindowId(), m_captureWindow.WindowId(), m_audioMixerWindow.WindowId(), m_pluginsWindow.WindowId()}) {
        if (m_host.IsReady() && id != 0) {
            m_host.CloseWindow(id);
        }
    }
    if (m_host.IsReady() && m_entityClassWindow.WindowId() != 0) {
        m_host.CloseWindow(m_entityClassWindow.WindowId());
    }
    if (m_host.IsReady() && m_montageEditor.WindowId() != 0) {
        m_host.CloseWindow(m_montageEditor.WindowId());
    }
    if (m_host.IsReady() && m_materialGraphEditor.WindowId() != 0) {
        m_host.CloseWindow(m_materialGraphEditor.WindowId());
    }
    if (m_host.IsReady() && m_vfxEditor.WindowId() != 0) {
        m_host.CloseWindow(m_vfxEditor.WindowId());
    }
    if (m_host.IsReady() && m_retargetEditor.WindowId() != 0) {
        m_host.CloseWindow(m_retargetEditor.WindowId());
    }
    for (const auto& pluginWindows : EditorAssetTypes().WindowHosts()) {
        pluginWindows->Shutdown(m_editor, m_host);
    }
    if (m_host.IsReady() && m_animationLibraryEditor.WindowId() != 0) {
        m_host.CloseWindow(m_animationLibraryEditor.WindowId());
    }
    m_host.Shutdown();
}

// --------------------------------------------------------------------------------------- layout

prism::Ref<prism::Widget> EditorShell::BuildLayout() {
    // The viewport owns its gizmos; the global command strip handles scene and Play actions.
    auto window = prism::vbox();
    window->add(BuildTitleBar());

    const bool singleSurface = m_host.App().platform().singleSurface();
    const float logicalWidth = m_host.App().windowSize().x;
    // The side columns share the width in proportion when the window is not Expanded (see prism/Adaptive.h).
    const bool narrow = logicalWidth > 0.0F && m_host.App().layoutClass() != prism::LayoutClass::Expanded;
    const float sideW = narrow ? std::max(140.0F, std::floor(logicalWidth * 0.22F)) : 304.0F;

    auto& layoutStore = EditorLayoutStore::Instance();
    m_editor.m_scenePanelVisible = layoutStore.GetBool("level.outlinerVisible", m_editor.m_scenePanelVisible);
    m_editor.m_inspectorPanelVisible = layoutStore.GetBool("level.inspectorVisible", m_editor.m_inspectorPanelVisible);
    m_dockVisible = layoutStore.GetBool("level.dockVisible", true);

    auto centre = prism::make<prism::Splitter>(prism::Orientation::Vertical);
    centre->add(BuildViewport(), prism::Splitter::Pane{400.0F, 140.0F, 1e9F, true});
    m_dockArea = BuildDock();
    centre->add(m_dockArea, prism::Splitter::Pane{singleSurface ? 170.0F : 290.0F, 90.0F, 900.0F, false});
    layoutStore.BindSplitter("level.centre", *centre);
    m_lastBottomPanel = std::clamp(layoutStore.GetInt("level.dockTab", 0), 0,
                                  static_cast<int>(kUtilityPanels.size()) - 1);
    m_bottomTabs->setCurrent(m_lastBottomPanel);
    SetBottomDockVisible(m_dockVisible);

    auto columns = prism::make<prism::Splitter>(prism::Orientation::Horizontal);
    m_outlinerColumn = BuildOutliner();
    m_detailsColumn = BuildDetails();
    // Keep both real dock hosts in a resizable left stack. The centre pane is still a
    // separate viewport/utility split, and all three tab views remain in the same DockSpace.
    auto sidebar = prism::make<prism::Splitter>(prism::Orientation::Vertical);
    sidebar->add(m_outlinerColumn, prism::Splitter::Pane{260.0F, 90.0F, 1e9F, true});
    sidebar->add(m_detailsColumn, prism::Splitter::Pane{364.0F, 90.0F, 900.0F, false});
    m_sidebarColumn = sidebar;
    columns->add(sidebar, prism::Splitter::Pane{sideW, 150.0F, 700.0F, false});
    // A tab in the Outliner host would cover the hierarchy. Reserve a separate
    // splitter pane that contributes no space until a palette is docked there.
    m_shapesTabs = prism::make<prism::TabView>();
    m_shapesTabs->setFramed(true);
    m_shapesTabs->setVisible(false);
    const float shapesWidth = std::clamp(logicalWidth * 0.16F, 126.0F, 208.0F);
    columns->add(m_shapesTabs, prism::Splitter::Pane{shapesWidth, 100.0F, 380.0F, false});
    columns->add(centre, prism::Splitter::Pane{800.0F, 220.0F, 1e9F, true});
    layoutStore.BindSplitter("level.experimental.sidebar", *sidebar);
    layoutStore.BindSplitter("level.experimental.columnsWithShapes", *columns);
    window->add(columns, prism::Slot{1.0F});
    window->add(BuildDockBar());

    // Docking: drag a panel's tab onto another panel's edge to split it there (the Details under
    // or beside the Outliner, say), onto its tab strip to share the area, or anywhere else to float
    // it in a window of its own. Every divider resizes.
    m_dockSpace = std::make_unique<prism::DockSpace>("level-editor");
    // The utility tabs use the same DockSpace as Outliner and Inspector.
    m_dockSpace->attach(*m_bottomTabs);
    m_dockSpace->attach(*m_outlinerTabs);
    m_dockSpace->attach(*m_shapesTabs);
    m_dockSpace->attach(*m_detailsTabs);
    m_dockSpace->onActiveTabChanged = [this] { UpdateDockState(); };
    m_dockSpace->onChanged = [this] {
        m_bottomTabs->setVisible(m_bottomTabs->count() > 0);
        UpdateDockColumns();
    };
    if (m_outlinerColumn && m_outlinerTabs) {
        m_outlinerColumn->setVisible(m_editor.m_scenePanelVisible && m_outlinerTabs->count() > 0);
    }
    if (m_detailsColumn && m_detailsTabs) {
        m_detailsColumn->setVisible(m_editor.m_inspectorPanelVisible && m_detailsTabs->count() > 0);
    }

    RefreshExperimentalSidebar();

    m_safeFrame = prism::make<prism::Border>();
    m_safeFrame->setBackground(prism::ThemeColor(&prism::Theme::window));
    m_safeFrame->setBorder(prism::ThemeColor(&prism::Theme::border), prism::Margin(singleSurface ? 0.0F : 1.0F));
    m_safeFrame->setChild(window);
    // The loading screen over everything while the editor starts (and a corner panel after).
    auto root = prism::make<prism::Overlay>();
    root->add(m_safeFrame);
    BuildPlayPresentation(*root);
    m_loadingScreen = prism::make<EditorLoadingScreen>();
    {
        const Core::Version version = Core::EngineCore::GetEngineVersion();
        m_loadingScreen->SetVersion("v" + std::to_string(version.major) + "." + std::to_string(version.minor) + "." +
                                       std::to_string(version.patch) + "." + std::to_string(version.build));
    }
    m_loadingScreen->onDismiss = [this] { m_editor.DismissStartupLoading(); };
    m_loadingScreen->onCancel = [this] { m_editor.CancelBackgroundImports(); };
    root->add(m_loadingScreen);
    BuildTypingStrip(*root);
    return root;
}

void EditorShell::BuildTypingStrip(prism::Overlay& root) {
    const prism::Theme& t = prism::theme();
    // The simulated keys: a plain block where a phone's keyboard would be.
    m_simulatedKeys = prism::make<prism::Border>();
    m_simulatedKeys->setBackground(prism::ThemeColor(&prism::Theme::statusBar));
    auto keysLabel = prism::make<prism::Label>("Keyboard (simulated)", prism::FontRole::Small);
    keysLabel->setColor(prism::ThemeColor(&prism::Theme::textDim));
    keysLabel->setAlign(prism::HAlign::Center);
    m_simulatedKeys->setChild(keysLabel);
    m_simulatedKeys->setVisible(false);
    root.add(m_simulatedKeys, prism::Slot{0.0F, {}, prism::HAlign::Fill, prism::VAlign::Bottom});

    m_typingLabel = prism::make<prism::Label>("", prism::FontRole::Small);
    m_typingLabel->setColor(prism::ThemeColor(&prism::Theme::textDim));
    m_typingProxy = prism::make<prism::TextInput>();
    m_typingProxy->onChanged = [this](const std::string& text) {
        if (const std::shared_ptr<prism::TextInput> target = m_typingTarget.lock()) {
            target->setText(text, true);
        }
    };
    m_typingProxy->onCommit = [this](const std::string&) { CloseTypingStrip(true); };
    m_typingProxy->onCancel = [this] { CloseTypingStrip(false); };
    auto done = prism::make<prism::Button>("Done", prism::Icon::Check, prism::ButtonStyle::Primary);
    done->onClick = [this] { CloseTypingStrip(true); };
    auto row = prism::hbox(t.space3);
    row->add(m_typingLabel, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    row->add(m_typingProxy, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});
    row->add(done, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    m_typingStrip = prism::make<prism::Border>();
    m_typingStrip->setBackground(prism::ThemeColor(&prism::Theme::header));
    m_typingStrip->setPadding(prism::Margin(t.space3, t.space2, t.space3, t.space2));
    m_typingStrip->setChild(row);
    m_typingStrip->setVisible(false);
    root.add(m_typingStrip, prism::Slot{0.0F, {}, prism::HAlign::Fill, prism::VAlign::Bottom});
}

void EditorShell::ReleaseTypingTarget() {
    // A field whose edit the strip was typing for must not keep ignoring blur once the strip moves on.
    if (const std::shared_ptr<prism::TextInput> target = m_typingTarget.lock()) {
        target->setTypingDelegated(false);
        // Moving on is what a blur does to an ordinary field: what was typed is kept, not thrown away.
        if (m_typingProxy) {
            target->setText(m_typingProxy->text(), false);
        }
        if (target->onCommit) {
            target->onCommit(target->text());
        } else if (target->onCancel) {
            target->onCancel();
        }
    }
    m_typingTarget.reset();
}

void EditorShell::UpdateTypingStrip(const float reportedKeyboard) {
    if (!m_typingStrip || !m_typingProxy) {
        return;
    }
    prism::Application& app = m_host.App();
    prism::Widget* const focus = app.focus();
    const bool typing = focus != nullptr && focus->capturesTyping();
    const float windowHeight = app.windowSize().y;
    const float keyboard = EffectiveKeyboardHeight(reportedKeyboard, SimulatedKeyboardHeight(), typing, windowHeight);

    // The simulated keys sit at the bottom, over the window, as a real keyboard does.
    const bool showKeys = SimulatedKeyboardHeight() > 0.0F && keyboard > 0.0F;
    if (showKeys != m_simulatedKeys->visible() || (showKeys && std::abs(m_keyboardHeight - keyboard) > 0.5F)) {
        m_simulatedKeys->setFixedHeight(keyboard);
        m_simulatedKeys->setVisible(showKeys);
    }

    const bool proxyFocused = focus == m_typingProxy.get();
    if (!proxyFocused) {
        auto* const field = dynamic_cast<prism::TextInput*>(focus);
        if (field != nullptr && KeyboardCoversField(field->rect(), windowHeight, keyboard)) {
            // The field is under the keys: type in the strip instead, the window stays where it is.
            ReleaseTypingTarget();
            m_typingTarget = std::static_pointer_cast<prism::TextInput>(field->shared_from_this());
            field->setTypingDelegated(true);   // the strip types for it: losing focus must not end its edit
            m_typingLabel->setText(field->placeholder().empty() ? std::string("Typing") : field->placeholder());
            m_typingProxy->setText(field->text());
            m_typingStrip->setVisible(true);
            app.setFocus(m_typingProxy.get());
        } else if (m_typingStrip->visible()) {
            m_typingStrip->setVisible(false);
            ReleaseTypingTarget();
        }
    } else if (keyboard <= 0.0F && SimulatedKeyboardHeight() <= 0.0F) {
        // The system closed its keyboard: the strip goes with it.
        CloseTypingStrip(false);
    }
    if (std::abs(m_keyboardHeight - keyboard) > 0.5F && keyboard > 0.0F) {
        m_typingStrip->slot.pad = prism::Margin(0.0F, 0.0F, 0.0F, keyboard);
        app.invalidateLayout();
    }
    m_keyboardHeight = keyboard;
}

void EditorShell::CloseTypingStrip(const bool commit) {
    if (const std::shared_ptr<prism::TextInput> target = m_typingTarget.lock()) {
        target->setTypingDelegated(false);
        if (commit && m_typingProxy) {
            target->setText(m_typingProxy->text(), false);
            if (target->onCommit) {
                target->onCommit(target->text());
            }
        } else if (target->onCancel) {
            target->onCancel();   // a number field puts its old value back
        }
    }
    m_typingTarget.reset();
    if (m_typingStrip) {
        m_typingStrip->setVisible(false);
    }
    // Nothing takes typing now, so the keyboard closes.
    m_host.App().setFocus(nullptr);
}

std::vector<prism::MenuItem> EditorShell::CommandItems(const std::initializer_list<const char*> ids) {
    std::vector<prism::MenuItem> items;
    for (const char* const id : ids) {
        if (id == nullptr) {
            items.push_back(prism::MenuItem::Sep());
            continue;
        }
        EditorCommand* const command = m_editor.FindEditorCommand(id);
        if (command == nullptr) {
            continue;
        }
        prism::MenuItem item = prism::MenuItem::Item(
            command->label, [this, commandId = std::string(id)] { static_cast<void>(m_editor.RunEditorCommand(commandId)); },
            DisplayEditorShortcut(command->shortcuts[0]));
        if (command->id == "file.packageGame") item.icon = prism::Icon::Bundle;
        item.enabled = !command->isEnabled || command->isEnabled();
        items.push_back(std::move(item));
    }
    return items;
}

bool EditorShell::DispatchShortcut(const prism::Key key, const std::uint8_t mods) {
    // Flying the viewport: W, A, S, D, Q and E move the camera, so no shortcut may take them.
    if (m_editor.IsViewportFlying()) {
        return true;
    }
    // PRISM key + modifiers -> the editor's stable shortcut ("Ctrl+S") -> its command.
    const std::optional<EditorShortcut> pressed = ShortcutFromPrismKey(key, mods);
    if (!pressed.has_value()) {
        return false;
    }
    for (const EditorCommand& command : m_editor.GetEditorCommands()) {
        if (command.shortcuts[0] == *pressed || command.shortcuts[1] == *pressed) {
            return m_editor.RunEditorCommand(command.id);
        }
    }
    return false;
}

namespace {


/// The Outliner's drop target for content dragged from the Asset Table.
class OutlinerDrop final : public prism::Border {
public:
    explicit OutlinerDrop(EditorShell& shell) : m_shell(shell) {}
    bool onDragEnter(const prism::DragDropEvent& e) override { return Accepts(e); }
    bool onDragOver(const prism::DragDropEvent& e) override {
        const bool accepts = Accepts(e);
        if (accepts != m_hot) {
            m_hot = accepts;
            invalidate();
        }
        return accepts;
    }
    void onDragLeave() override {
        m_hot = false;
        invalidate();
    }
    bool onDrop(const prism::DragDropEvent& e) override {
        m_hot = false;
        invalidate();
        if (!Accepts(e)) {
            return false;
        }
        const std::string* path = e.operation->getPayload<std::string>();
        return path != nullptr && m_shell.DropContentOnOutliner(*path, e.pos);
    }
    void paint(prism::Canvas& c) override {
        prism::Border::paint(c);
        if (m_hot) {
            c.strokeRoundRect(rect(), 3.0F, prism::theme().highlight, 2);
        }
    }

private:
    [[nodiscard]] static bool Accepts(const prism::DragDropEvent& e) {
        return e.operation && e.operation->tag() == EditorAssetTable::kDragTag;
    }
    EditorShell& m_shell;
    bool m_hot = false;
};

/// The level viewport's drop target for content dragged from the Asset Table. It wraps the view
/// and its gizmo layer, so a drop anywhere over the picture lands where the pointer is.
class ViewportDrop final : public prism::Overlay {
public:
    explicit ViewportDrop(EditorShell& shell) : m_shell(shell) {}
    bool onDragEnter(const prism::DragDropEvent& e) override { return onDragOver(e); }
    bool onDragOver(const prism::DragDropEvent& e) override {
        const bool accepts = Accepts(e);
        m_shell.PreviewViewportDrop(accepts ? std::optional<prism::Vec2>{e.pos} : std::nullopt);
        if (accepts != m_hot) {
            m_hot = accepts;
            invalidate();
        }
        return accepts;
    }
    void onDragLeave() override {
        m_shell.PreviewViewportDrop(std::nullopt);
        m_hot = false;
        invalidate();
    }
    bool onDrop(const prism::DragDropEvent& e) override {
        m_hot = false;
        invalidate();
        if (!Accepts(e)) {
            m_shell.PreviewViewportDrop(std::nullopt);
            return false;
        }
        if (e.operation->tag() == kShapeDragTag) {
            const auto* shape = e.operation->getPayload<SceneObjectKind>();
            return shape && m_shell.DropShapeOnViewport(*shape, e.pos);
        }
        const std::string* path = e.operation->getPayload<std::string>();
        return path != nullptr && m_shell.DropContentOnViewport(*path, e.pos);
    }
    void paint(prism::Canvas& c) override {
        prism::Overlay::paint(c);
        // Paint directly over the displayed image. No widget or hit-test surface.
        for (const auto& panel : LevelPanels()) {
            if (panel->markers.empty()) continue;
            const auto r = rect();
            c.pushClip(r);
            const auto& theme = prism::theme();
            for (const auto point : panel->markers) {
                const prism::Vec2 center{std::floor(r.x) + point.x * std::floor(r.w),
                                         std::floor(r.y) + point.y * std::floor(r.h)};
                c.strokeCircle(center, 8.0F, theme.window.alpha(0.82F), 4.0F);
                c.strokeCircle(center, 8.0F, theme.highlight, 2.0F);
                c.fillCircle(center, 2.0F, theme.textBright.alpha(0.94F));
            }
            c.popClip();
        }
        if (m_hot) {
            c.strokeRoundRect(rect(), 3.0F, prism::theme().highlight, 2);
        }
    }

private:
    [[nodiscard]] bool Accepts(const prism::DragDropEvent& e) const {
        if (!e.operation) return false;
        if (e.operation->tag() == kShapeDragTag) {
            const auto* shape = e.operation->getPayload<SceneObjectKind>();
            return shape && m_shell.CanPlaceShape(*shape);
        }
        if (e.operation->tag() != EditorAssetTable::kDragTag) return false;
        const std::string* path = e.operation->getPayload<std::string>();
        return path != nullptr && m_shell.CanPlaceDroppedContent(*path);
    }
    EditorShell& m_shell;
    bool m_hot = false;
};

} // namespace

prism::Ref<prism::Widget> EditorShell::BuildTitleBar() {
    auto viewportTab = prism::make<DocumentTab>();
    viewportTab->setNominalWidth(kViewportTabWidth);
    viewportTab->setName("Viewport");
    viewportTab->onClick = [this] {
        if (m_centerPages && m_centerPages->activeIndex() == 1) {
            ShowLevelViewport();
            return;
        }
        const Scene::Entity viewport = m_editor.GetDocumentViewport();
        if (viewport != Scene::kInvalidEntity) {
            m_editor.SelectEntity(viewport);
        }
    };
    m_viewportNameTab = viewportTab;

    m_levelBlueprintTabs = prism::make<DocumentTabStrip>();
    m_levelBlueprintTabs->setConnected(true);
    m_levelBlueprintTabs->setVisible(false);
    m_levelBlueprintTabs->onSelect = [this](int index) {
        if (index >= 0 && static_cast<std::size_t>(index) < m_openLevelBlueprints.size()) {
            ShowLevelBlueprint(m_openLevelBlueprints[static_cast<std::size_t>(index)]);
        }
    };
    m_levelBlueprintTabs->onClose = [this](int index) {
        if (index < 0 || static_cast<std::size_t>(index) >= m_openLevelBlueprints.size()) return;
        const auto pos = m_openLevelBlueprints.begin() + index;
        const bool wasShown = m_shownLevelBlueprint == *pos;
        m_openLevelBlueprints.erase(pos);
        // Closing a view does not change which graph the level runs.
        if (wasShown) ShowLevelViewport();
        else RefreshLevelBlueprintTabs();
    };

    EditorHeaderDesc desc;
    desc.documentTab = viewportTab;
    desc.afterDocumentTab.push_back(m_levelBlueprintTabs);
    desc.toolbarRow = BuildToolbarRow();
    desc.onClose = [] { prism::Application::get().quit(); };
    desc.onReturnToHub = [this] { ReturnToHub(); };
    desc.mainWindow = true;
    desc.outTitleRow = &m_titleBarRow;

    desc.menus.push_back({"File", [this] {
        std::vector<prism::MenuItem> items = CommandItems({"file.saveScene", "file.saveAll", "file.loadScene"});
        items.push_back(prism::MenuItem::Sep());
        items.push_back(prism::MenuItem::Item("Import Files...", [this] {
            const std::filesystem::path root = m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot;
            static_cast<void>(m_editor.PromptImportFiles(root / m_editor.m_assetTableDirectory));
        }, "", prism::Icon::Open));
        items.push_back(prism::MenuItem::Item("Import Folder...", [this] {
            const std::filesystem::path root = m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot;
            static_cast<void>(m_editor.PromptImportFolder(root / m_editor.m_assetTableDirectory));
        }, "", prism::Icon::FolderOpen));
        items.push_back(prism::MenuItem::Sep());
        for (prism::MenuItem& item : CommandItems({"file.packageGame", nullptr, "file.projectSettings", "file.inputMap", "file.preferences",
                                                      "file.keyboardShortcuts", "file.commandPalette"})) {
            items.push_back(std::move(item));
        }
        items.push_back(prism::MenuItem::Item("Save Editor Preferences",
                                              [this] { static_cast<void>(m_editor.SaveSessionSettings()); }));
        items.push_back(prism::MenuItem::Sep());
        items.push_back(prism::MenuItem::Item("Return to Hub", [this] { ReturnToHub(); }, "",
                                              prism::Icon::ChevronLeft));
        return items;
    }});
    desc.menus.push_back({"Edit", [this] {
        return CommandItems({"edit.undo", "edit.redo", nullptr, "edit.cut", "edit.copy", "edit.paste", "edit.duplicate", "edit.delete"});
    }});
    desc.menus.push_back({"Window", [this] {
        std::vector<prism::MenuItem> items;
        items.push_back(prism::MenuItem::Check("Outliner", m_editor.m_scenePanelVisible, [this] {
            m_editor.m_scenePanelVisible = !m_editor.m_scenePanelVisible;
            UpdateDockColumns();
        }));
        items.push_back(prism::MenuItem::Check("Inspector", m_editor.m_inspectorPanelVisible, [this] {
            m_editor.m_inspectorPanelVisible = !m_editor.m_inspectorPanelVisible;
            UpdateDockColumns();
        }));
        items.push_back(prism::MenuItem::Sub("Layout", {
            prism::MenuItem::Item("Default", [this] { ApplyLayoutPreset(0); }),
            prism::MenuItem::Item("Inspector under Outliner", [this] { ApplyLayoutPreset(1); }),
            prism::MenuItem::Item("Inspector beside Outliner", [this] { ApplyLayoutPreset(2); }),
            prism::MenuItem::Item("Wide Viewport", [this] { ApplyLayoutPreset(3); }),
        }, prism::Icon::Frame));
        items.push_back(prism::MenuItem::Item("Reset Panel Layout", [this] { ApplyLayoutPreset(0); }));
        items.push_back(prism::MenuItem::Sep());
        items.push_back(prism::MenuItem::Check("Network Capture", m_editor.m_showCaptureWindow, [this] {
            m_editor.m_showCaptureWindow = !m_editor.m_showCaptureWindow;
            if (m_editor.m_showCaptureWindow) {
                m_editor.m_captureFocusPending = true;
            }
        }));
        items.push_back(prism::MenuItem::Check("Audio Mixer", m_editor.m_showAudioMixerWindow, [this] {
            m_editor.m_showAudioMixerWindow = !m_editor.m_showAudioMixerWindow;
            if (m_editor.m_showAudioMixerWindow) {
                m_editor.m_audioMixerFocusPending = true;
            }
        }));
        items.push_back(prism::MenuItem::Check("Bottom Dock", m_dockVisible, [this] {
            SetBottomDockVisible(!m_dockVisible);
        }));
        std::vector<prism::MenuItem> utilityMenus;
        for (std::size_t i = 0; i < kUtilityPanels.size(); ++i) {
            const int index = static_cast<int>(i);
            utilityMenus.push_back(prism::MenuItem::Sub(kUtilityPanels[i].label, {
                prism::MenuItem::Item("Show Panel", [this, index] { ShowDockPanel(index); }),
                prism::MenuItem::Item("Close Panel", [this, index] {
                    if (auto* host = DockPanelHost(index); host && host->onClose) {
                        host->onClose(host->indexOf(m_dockPanelsByIndex[index].get()));
                    }
                }),
                prism::MenuItem::Sep(),
                prism::MenuItem::Item("Bottom Dock", [this, index] { MoveDockPanel(index, m_bottomTabs.get(), PanelPlacement::Tab); }),
                prism::MenuItem::Item("Below Outliner", [this, index] { MoveDockPanel(index, PanelHostFor(m_outlinerPage.get()), PanelPlacement::Below); }),
                prism::MenuItem::Item("Beside Outliner", [this, index] { MoveDockPanel(index, PanelHostFor(m_outlinerPage.get()), PanelPlacement::Beside); }),
                prism::MenuItem::Item("Below Inspector", [this, index] { MoveDockPanel(index, PanelHostFor(m_inspectorDockPage.get()), PanelPlacement::Below); }),
                prism::MenuItem::Item("Beside Inspector", [this, index] { MoveDockPanel(index, PanelHostFor(m_inspectorDockPage.get()), PanelPlacement::Beside); }),
                prism::MenuItem::Item("Float Panel", [this, index] { MoveDockPanel(index, nullptr, PanelPlacement::Floating); }),
            }, kUtilityPanels[i].icon));
        }
        items.push_back(prism::MenuItem::Sub("Dock Panels", std::move(utilityMenus), prism::Icon::Frame));
        items.push_back(prism::MenuItem::Sep());
        items.push_back(prism::MenuItem::Item("Plugins...", [this] { ShowPluginsWindow(m_editor); }));
        return items;
    }});
    desc.menus.push_back({"Tools", [this] {
        std::vector<prism::MenuItem> items;
        items.push_back(prism::MenuItem::Item("Project Browser", [this] { ShowDockPanel(0); }));
        items.push_back(prism::MenuItem::Item("Import Queue", {}).disabled());
        items.push_back(prism::MenuItem::Sep());
        for (prism::MenuItem& item : CommandItems({"file.projectSettings", "file.preferences", "file.commandPalette"})) {
            items.push_back(std::move(item));
        }
        return items;
    }});
    desc.menus.push_back({"Build", [] {
        return std::vector<prism::MenuItem>{
            prism::MenuItem::Item("Build All Levels", {}).disabled(),
            prism::MenuItem::Item("Build Geometry", {}).disabled(),
            prism::MenuItem::Item("Build Lighting Only", {}).disabled(),
            prism::MenuItem::Item("Cook Content for Project", {}).disabled(),
        };
    }});
    desc.menus.push_back({"Help", [] {
        return std::vector<prism::MenuItem>{
            prism::MenuItem::Item("AE Editor Reference", {}).disabled(),
            prism::MenuItem::Item("About AfterlightEngine", {}).disabled(),
        };
    }});
    return BuildEditorHeader(std::move(desc));
}

void EditorShell::ReturnToHub() {
    const auto leave = [] { prism::Application::get().quit(); };
    const bool unsaved = m_editor.m_sceneDirty ||
                         (m_editor.m_entityEditSession.has_value() && m_editor.m_otherDocument.sceneDirty) ||
                         m_editor.IsVfxEditorDirty();
    if (!unsaved && m_editor.GetPlayModeState() == EditorPlayModeState::Edit) {
        leave();
        return;
    }
    auto message = prism::vbox(4.0F);
    message->add(prism::make<prism::Label>("Returning to the Hub closes this editor."));
    message->add(prism::make<prism::Label>("Stay here to save any changes first."));
    prism::showDialog("Return to Hub", message,
                      {{"Return without saving", false, leave}, {"Stay in Editor", true, [] {}}}, 490.0F);
}

prism::Ref<prism::Widget> EditorShell::BuildToolbarRow() {
    // First command row only: the gizmos and viewport settings below stay compact.
    using Mark = LevelCommandButton::Mark;
    auto row = prism::hbox(4.0F);
    row->setPadding(prism::Margin(5.0F, 1.0F, 5.0F, 1.0F));

    auto save = prism::make<LevelCommandButton>(Mark::Save, "Save all (Ctrl+Shift+S)");
    save->onClick = [this] { static_cast<void>(m_editor.RunEditorCommand("file.saveAll")); };
    row->add(save, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});

    // Opens the existing load command, not a second list of levels. The Asset Table still owns
    // normal per-map navigation and the current filename keeps a saved map identifiable.
    m_sceneCommand = prism::make<LevelSelectorButton>();
    m_sceneCommand->onClick = [this] {
        prism::showMenu(CommandItems({"file.loadScene", "file.saveScene"}), m_sceneCommand->rect(),
                        prism::PopupPlacement::Below);
    };
    row->add(m_sceneCommand, prism::Slot{0.0F, prism::Margin(0.0F, 0.0F, 7.0F, 0.0F),
                                         prism::HAlign::Left, prism::VAlign::Center});
    row->add(HSeparator());

    m_playButton = prism::make<LevelCommandButton>(Mark::Play, "Play / Resume");
    m_playButton->onClick = [this] {
        if (m_editor.GetPlayModeState() == EditorPlayModeState::Paused) {
            static_cast<void>(m_editor.ResumePlayMode());
        } else {
            static_cast<void>(m_editor.EnterPlayMode());
        }
    };
    m_pauseButton = prism::make<LevelCommandButton>(Mark::Pause, "Pause");
    m_pauseButton->onClick = [this] { static_cast<void>(m_editor.PausePlayMode()); };
    m_stepButton = prism::make<LevelCommandButton>(Mark::Step, "Step one simulation tick while paused (F10)");
    m_stepButton->onClick = [this] { static_cast<void>(m_editor.StepPlayMode()); };
    m_stopButton = prism::make<LevelCommandButton>(Mark::Stop, "Stop");
    m_stopButton->onClick = [this] { static_cast<void>(m_editor.StopPlayMode()); };
    m_restartButton = prism::make<LevelCommandButton>(Mark::Restart, "Restart from the pre-Play level");
    m_restartButton->onClick = [this] {
        if (m_editor.StopPlayMode()) static_cast<void>(m_editor.EnterPlayMode());
    };
    for (const auto& button : {m_playButton, m_pauseButton, m_stepButton, m_stopButton, m_restartButton}) {
        row->add(button, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    }
    m_playModeButton = prism::make<prism::Button>("Play Mode", prism::Icon::LayoutFull, prism::ButtonStyle::Toolbar);
    m_playModeButton->setTooltip("Embedded / Maximized / Fullscreen");
    m_playModeButton->onClick = [this] { ShowPlayModeMenu(); };
    row->add(m_playModeButton, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    row->add(HSeparator());
    m_placeObjectButton = prism::make<LevelCommandButton>(Mark::AddObject, "Add Objects");
    m_placeObjectButton->onClick = [this] { ShowAddMenu(Scene::kInvalidEntity, m_placeObjectButton->rect()); };
    row->add(m_placeObjectButton, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    m_terrainBrushButton = prism::make<LevelCommandButton>(Mark::Terrain, "Terrain Brush settings");
    m_terrainBrushButton->onClick = [this] { ShowTerrainBrushMenu(); };
    row->add(m_terrainBrushButton, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    m_levelBlueprintMenuButton = prism::make<LevelCommandButton>(Mark::LevelBlueprint, "Level Blueprints");
    m_levelBlueprintMenuButton->onClick = [this] { ShowLevelBlueprintMenu(); };
    row->add(m_levelBlueprintMenuButton, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    row->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});
    m_statusLabel = prism::make<prism::Label>("", prism::FontRole::Small);
    m_statusLabel->setColor(prism::ThemeColor(&prism::Theme::textDim));
    row->add(m_statusLabel, prism::Slot{0.0F, {}, prism::HAlign::Right, prism::VAlign::Center});

    m_rendererProfileButton = prism::make<prism::Button>("Forward+", prism::Icon::Profiler, prism::ButtonStyle::Toolbar);
    m_rendererProfileButton->setTooltip("Project Renderer Profile (Compatibility / Mobile / Forward+)");
    m_rendererProfileButton->onClick = [this] {
        const Render::RendererProfileResolution res = m_editor.GetRendererProfileResolution();
        static constexpr std::array<Platform::RendererProfile, 3> kProfiles{
            Platform::RendererProfile::Compatibility,
            Platform::RendererProfile::Mobile,
            Platform::RendererProfile::ForwardPlus,
        };
        std::vector<prism::MenuItem> items;
        for (const Platform::RendererProfile profile : kProfiles) {
            std::string label(Platform::GetRendererProfileDisplayName(profile));
            if (profile == Platform::RendererProfile::Compatibility) {
                label += " (Low-End / Fast RGBA8)";
            } else if (profile == Platform::RendererProfile::Mobile) {
                label += " (Balanced Mobile PBR)";
            } else {
                label += " (Desktop Full PBR)";
            }
            items.push_back(prism::MenuItem::Check(
                std::move(label), res.requested == profile, [this, profile] {
                    m_editor.SetRendererProfile(profile);
                    const Render::RendererProfileResolution updated = m_editor.GetRendererProfileResolution();
                    if (prism::Application::exists()) {
                        if (updated.fallbackApplied) {
                            prism::Application::get().notify(
                                std::string(Platform::GetRendererProfileDisplayName(updated.requested)) +
                                    " not supported on this GPU - using " +
                                    std::string(Platform::GetRendererProfileDisplayName(updated.effective)),
                                prism::ToastLevel::Warning);
                        } else {
                            prism::Application::get().notify(
                                "Renderer switched to " +
                                    std::string(Platform::GetRendererProfileDisplayName(updated.effective)),
                                prism::ToastLevel::Info);
                        }
                    }
                }));
        }
        prism::showMenu(std::move(items), m_rendererProfileButton->rect(), prism::PopupPlacement::Below);
    };
    row->add(m_rendererProfileButton, prism::Slot{0.0F, {}, prism::HAlign::Right, prism::VAlign::Center});
    return row;
}

void EditorShell::ShowTerrainBrushMenu() {
    if (!m_terrainBrushButton) {
        return;
    }
    const auto syncPreview = [this] {
        if (m_gizmos) {
            m_gizmos->SetTerrainBrushPreview(m_terrainBrushEnabled, m_terrainBrushSettings);
        }
    };
    std::vector<prism::MenuItem> items;
    items.push_back(prism::MenuItem::Check("Terrain Brush Active", m_terrainBrushEnabled, [this, syncPreview] {
        m_terrainBrushEnabled = !m_terrainBrushEnabled;
        syncPreview();
    }));
    items.push_back(prism::MenuItem::Sep());

    {
        std::vector<prism::MenuItem> modes;
        const auto addMode = [&](const char* label, const EditorTerrainBrushMode mode) {
            modes.push_back(prism::MenuItem::Check(label, m_terrainBrushSettings.mode == mode, [this, mode, syncPreview] {
                m_terrainBrushSettings.mode = mode;
                m_terrainBrushEnabled = true;
                syncPreview();
            }));
        };
        addMode("Raise", EditorTerrainBrushMode::Raise);
        addMode("Lower", EditorTerrainBrushMode::Lower);
        addMode("Flatten", EditorTerrainBrushMode::Flatten);
        addMode("Smooth", EditorTerrainBrushMode::Smooth);
        addMode("Paint Splat", EditorTerrainBrushMode::PaintSplat);
        items.push_back(prism::MenuItem::Sub("Brush Mode", std::move(modes), prism::Icon::Globe));
    }

    {
        std::vector<prism::MenuItem> radii;
        for (const float r : {2.0F, 5.0F, 10.0F, 25.0F, 50.0F}) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.0f m", static_cast<double>(r));
            radii.push_back(prism::MenuItem::Check(buf, std::abs(m_terrainBrushSettings.radiusMetres - r) < 0.01F,
                                                   [this, r, syncPreview] {
                                                       m_terrainBrushSettings.radiusMetres = r;
                                                       m_terrainBrushEnabled = true;
                                                       syncPreview();
                                                   }));
        }
        items.push_back(prism::MenuItem::Sub("Brush Radius", std::move(radii), prism::Icon::Sphere));
    }

    {
        std::vector<prism::MenuItem> strengths;
        for (const float s : {0.25F, 0.5F, 1.0F, 2.0F, 5.0F}) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(s));
            strengths.push_back(
                prism::MenuItem::Check(buf, std::abs(m_terrainBrushSettings.strength - s) < 0.001F,
                                       [this, s] { m_terrainBrushSettings.strength = s; }));
        }
        items.push_back(prism::MenuItem::Sub("Brush Strength", std::move(strengths), prism::Icon::ParamFloat));
    }

    {
        std::vector<prism::MenuItem> heights;
        for (const float h : {0.0F, 0.25F, 0.5F, 0.75F, 1.0F}) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(h));
            heights.push_back(
                prism::MenuItem::Check(buf, std::abs(m_terrainBrushSettings.flattenTargetHeight - h) < 0.001F,
                                       [this, h] { m_terrainBrushSettings.flattenTargetHeight = h; }));
        }
        items.push_back(prism::MenuItem::Sub("Flatten Target Height", std::move(heights), prism::Icon::Grid));
    }

    {
        std::vector<prism::MenuItem> layers;
        for (std::uint32_t layer = 0U; layer < 4U; ++layer) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "Layer %u", layer);
            layers.push_back(prism::MenuItem::Check(buf, m_terrainBrushSettings.splatLayerIndex == layer,
                                                    [this, layer] {
                                                        m_terrainBrushSettings.splatLayerIndex = layer;
                                                    }));
        }
        items.push_back(prism::MenuItem::Sub("Splat Layer", std::move(layers), prism::Icon::Layers));
    }

    items.push_back(prism::MenuItem::Sep());
    items.push_back(prism::MenuItem::Item("Apply Stroke at Selected Terrain Center", [this] {
        const Scene::Entity selected = m_editor.GetSelectedEntity();
        Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
        if (!em.IsAlive(selected) || !em.HasComponent<Scene::Terrain3DComponent>(selected)) {
            if (prism::Application::exists()) {
                prism::Application::get().notify("Select an entity with Terrain3DComponent first",
                                                 prism::ToastLevel::Warning);
            }
            return;
        }
        auto& terrain = em.GetComponent<Scene::Terrain3DComponent>(selected);
        Scene::Terrain3D::InitializeHeightData(terrain);
        ApplyEditorTerrainBrushStroke(terrain, 0.0F, 0.0F, m_terrainBrushSettings, 0.25F);
        m_editor.m_sceneDirty = true;
        if (prism::Application::exists()) {
            prism::Application::get().notify("Applied Terrain Brush stroke", prism::ToastLevel::Info);
        }
    }));

    prism::showMenu(std::move(items), m_terrainBrushButton->rect(), prism::PopupPlacement::Below);
}


prism::Ref<prism::Widget> EditorShell::BuildOutliner() {
    auto page = prism::make<OutlinerPage>();
    m_outlinerPage = page;
    page->setPadding(prism::Margin(4.0F));

    // Object placement lives in the Level toolbar; keep folder creation beside the hierarchy.
    auto createRow = prism::make<DockToolbar>(prism::Margin(0.0F));
    m_addButton = prism::make<prism::Button>("Add Folder", prism::Icon::Folder, prism::ButtonStyle::Toolbar);
    m_addButton->setTooltip("New Folder");
    m_addButton->onClick = [this] {
        static_cast<void>(m_editor.CreateDocumentSceneObject(SceneObjectKind::Folder));
    };
    m_outlinerSearch = prism::makeSearchField("Search");
    m_outlinerSearch->onChanged = [this](const std::string& text) {
        if (m_outlinerPage->Enabled()) {
            RefreshOutliner();
        } else if (m_outliner) {
            m_outliner->setFilter(text);
        }
    };
    createRow->AddAction(m_addButton);
    page->add(createRow);
    auto searchRow = prism::hbox(4.0F);
    auto prefabToggle = prism::make<prism::Button>("Overrides", prism::Icon::Filter, prism::ButtonStyle::Toolbar);
    prefabToggle->setVisible(false);
    prefabToggle->setCheckable(true);
    prefabToggle->setAccessName("Has Prefab Overrides");
    prefabToggle->setTooltip("Has Prefab Overrides · Root light intensity and color only. Combines with search.");
    prefabToggle->onToggle = [this](bool) { RefreshOutliner(); };
    searchRow->add(m_outlinerSearch, prism::Slot{1.0F});
    searchRow->add(prefabToggle);
    page->add(searchRow);

    m_outliner = prism::make<OutlinerTree>();
    m_outliner->setShowGuides(true);
    m_outliner->setObjectColumns(true);
    m_outliner->onSelect = [this](const std::vector<prism::TreeNode*>& nodes) {
        if (m_syncingSelection) {
            return;
        }
        if (nodes.empty()) {
            return;
        }
        bool first = true;
        for (const prism::TreeNode* node : nodes) {
            const Scene::Entity entity = EntityForTreeId(node->id);
            if (entity == Scene::kInvalidEntity) {
                continue;
            }
            if (first) {
                m_editor.SelectEntity(entity);
                first = false;
            } else if (!m_editor.IsEntitySelected(entity)) {
                m_editor.ToggleEntitySelection(entity);
            }
        }
    };
    m_outliner->onVisibilityToggle = [this](prism::TreeNode* node) {
        const Scene::Entity entity = EntityForTreeId(node->id);
        if (entity != Scene::kInvalidEntity) {
            static_cast<void>(m_editor.SetEntityVisible(entity, node->visible));
        }
    };
    m_outliner->onRename = [this](prism::TreeNode* node, const std::string& name) {
        const Scene::Entity entity = EntityForTreeId(node->id);
        if (entity != Scene::kInvalidEntity) {
            m_editor.SelectEntity(entity);
            static_cast<void>(m_editor.SetSelectedEntityName(name));
        }
    };
    m_outliner->onDelete = [this](prism::TreeNode* node) {
        const Scene::Entity entity = EntityForTreeId(node->id);
        if (entity != Scene::kInvalidEntity) {
            if (!m_editor.IsEntitySelected(entity)) {
                m_editor.SelectEntity(entity);
            }
            m_editor.RequestDeleteSelectedEntities();
        }
    };
    m_outliner->onContext = [this](prism::TreeNode* node, const prism::Vec2 at) {
        const Scene::Entity entity = node != nullptr ? EntityForTreeId(node->id) : Scene::kInvalidEntity;
        EditorObjectMenu::Hooks hooks;
        hooks.tree = m_outliner.get();
        hooks.addChild = [this](const Scene::Entity target) { ShowAddMenu(target); };
        EditorObjectMenu::Show(m_editor, entity, node, at, hooks);
    };
    // Drag an object onto another: inside it (a child), or before / after it (a sibling).
    m_outliner->canDropNode = [this](prism::TreeNode* dragged, prism::TreeNode* target, const prism::TreeView::DropWhere where) {
        const Scene::Entity entity = EntityForTreeId(dragged->id);
        const Scene::Entity onto = EntityForTreeId(target->id);
        if (entity == Scene::kInvalidEntity || onto == Scene::kInvalidEntity || !m_editor.IsReparentableObject(entity)) {
            return false;
        }
        if (where == prism::TreeView::DropWhere::Inside) {
            return m_editor.IsAllowedOutlinerParent(entity, onto);
        }
        Scene::Entity parent = Scene::kInvalidEntity;
        return m_editor.TryGetDocumentParent(onto, parent) && m_editor.IsAllowedOutlinerParent(entity, parent);
    };
    m_outliner->onDropNode = [this](prism::TreeNode* dragged, prism::TreeNode* target, const prism::TreeView::DropWhere where) {
        const Scene::Entity entity = EntityForTreeId(dragged->id);
        const Scene::Entity onto = EntityForTreeId(target->id);
        const int place = where == prism::TreeView::DropWhere::Before ? 0 : where == prism::TreeView::DropWhere::Inside ? 1 : 2;
        if (m_editor.PlaceDocumentEntity(entity, onto, place)) {
            m_editor.SelectEntity(entity);
        }
    };
    // Double-click a placed entity: it opens in the Entity Editor (its inside is edited there).
    m_outliner->onActivate = [this](prism::TreeNode* node) {
        const Scene::Entity entity = node != nullptr ? EntityForTreeId(node->id) : Scene::kInvalidEntity;
        if (!m_editor.IsSealedHierarchyRow(entity)) {
            return;
        }
        const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
        const Asset::AssetGuid guid = em.GetComponent<Scene::PrefabInstanceComponent>(entity).sourcePrefabGuid;
        const std::filesystem::path source = m_editor.m_services->GetAssetDatabase().Resolve(guid);
        if (!source.empty()) {
            static_cast<void>(m_editor.OpenEntityEditor(source));
        }
    };
    // Content dragged from the Asset Table lands here, under the row it is dropped on.
    auto drop = prism::make<OutlinerDrop>(*this);
    drop->setChild(m_outliner);
    page->Attach(m_outlinerSearch, prefabToggle, drop);
    page->results->onActivate = [this](Scene::Entity entity) {
        // Revalidate the original generation, document and match even within the refresh interval.
        m_outlinerCheckedAt = {};
        RefreshOutliner();
        if (!m_outlinerPage->Searching() || m_outlinerPage->results->Current() != entity ||
            !m_editor.IsDocumentEntity(entity)) {
            return;
        }
        m_editor.SelectEntity(entity);
        if (!m_editor.RequestViewportFocus(entity)) {
            m_outlinerPage->hint->setText("Selected · No viewport bounds");
        }
        m_host.App().setFocus(m_outlinerSearch.get());
    };

    m_outlinerTabs = prism::make<prism::TabView>();
    m_outlinerTabs->setFramed(true);
    m_outlinerTabs->addTab("Outliner", prism::Icon::Components, Panel(page));
    return m_outlinerTabs;
}

prism::Ref<prism::Widget> EditorShell::BuildViewport() {
    // The scene image excludes the pane-local gizmo toolbar above it.
    m_viewport = prism::make<prism::EngineView>();
    m_viewport->mode = prism::EngineView::Mode::Hole;
    // Input reaches the viewport through the host's raw state (CaptureViewInput); onInput only
    // makes the view focusable so clicking it takes keyboard focus away from text fields.
    m_viewport->onInput = [](const prism::EngineInput&) {};
    // Every gizmo (navigation, transform, object gizmos and billboards) is PRISM's, drawn over the
    // engine's image of the scene; the renderer draws none of its own (hostDrawsGizmos).
    m_gizmos = prism::make<EditorViewportGizmos>(m_editor);
    m_gizmos->SetTouchMapping([this](const float x, const float y) {
        return m_host.ViewportTouchPoint(EditorHost::kMainWindow, x, y);
    });
    m_cameraScreen = prism::make<CameraScreen>();
    m_cameraScreen->setVisible(false);
    // Content dragged from the Asset Table can be dropped straight into the view.
    auto stack = prism::make<ViewportDrop>(*this);
    stack->add(m_viewport);
    stack->add(m_gizmos);
    stack->add(m_cameraScreen);
    // The viewport has the same frame as the panels, with the 3D picture showing through it and its corners rounded over
    // the picture; it is the active one while the view has the keyboard or is being driven.
    m_playSurface = prism::make<PlayAspectFrame>();
    m_playSurface->addChild(stack);
    m_viewportBody = prism::vbox();
    m_viewportBody->add(WrapViewportToolbar(m_viewToolbar.Build()));
    m_viewportBody->add(m_playSurface, prism::Slot{1.F});
    m_viewportFrame = FrameEditorViewport(m_viewportBody);
    m_centerPages = prism::make<prism::StackSwitcher>();
    m_centerPages->addPage(m_viewportFrame);
    m_centerPages->addPage(BuildLevelBlueprintPage());
    return m_centerPages;
}

void EditorShell::RefreshLevelBlueprintTabs() {
    if (!m_levelBlueprintTabs) return;
    std::vector<DocumentTabStrip::Tab> tabs;
    int selected = -1;
    const auto root = m_editor.GetDocumentSceneRoot();
    const auto& em = m_editor.m_services->GetEntityManager();
    if (em.IsAlive(root) && em.HasComponent<Scene::LevelBlueprintComponent>(root)) {
        const auto& level = em.GetComponent<Scene::LevelBlueprintComponent>(root);
        for (const auto slot : m_openLevelBlueprints) {
            if (slot >= level.GraphCount()) continue;
            if (m_shownLevelBlueprint == slot) selected = static_cast<int>(tabs.size());
            tabs.push_back({std::to_string(slot), level.Name(slot).empty() ? "Level Blueprint" : level.Name(slot),
                            prism::Icon::LevelBlueprint, false});
        }
    }
    const bool visible = !tabs.empty();
    m_levelBlueprintTabs->setTabs(std::move(tabs));
    m_levelBlueprintTabs->setVisible(visible);
    m_levelBlueprintTabs->setSelected(selected);
}

void EditorShell::ShowLevelBlueprint(const std::size_t slot) {
    if (!m_centerPages || m_editor.GetPlayModeState() != EditorPlayModeState::Edit) return;
    const auto root = m_editor.GetDocumentSceneRoot();
    auto& em = m_editor.m_services->GetEntityManager();
    if (!em.IsAlive(root) || !em.HasComponent<Scene::LevelBlueprintComponent>(root)) return;
    m_levelBlueprint.Refresh();
    if (!m_levelBlueprint.OpenLevel(root, false, slot)) return;
    auto& level = em.GetComponent<Scene::LevelBlueprintComponent>(root);
    if (level.activeGraph != slot) {
        level.activeGraph = slot; // the last explicit selection wins, even after its tab closes
        m_editor.m_sceneDirty = true;
    }
    m_levelBlueprintRoot = root;
    if (std::ranges::find(m_openLevelBlueprints, slot) == m_openLevelBlueprints.end()) {
        m_openLevelBlueprints.push_back(slot);
    }
    m_shownLevelBlueprint = slot;
    m_levelBlueprintPages->setActiveIndex(0);
    m_centerPages->setActiveIndex(1);
    m_viewport->setVisible(false);
    m_viewportNameTab->setActive(false);
    RefreshLevelBlueprintTabs();
}

void EditorShell::ShowLevelViewport() {
    if (!m_centerPages) return;
    m_centerPages->setActiveIndex(0);
    m_viewport->setVisible(true);
    m_viewportNameTab->setActive(true);
    m_shownLevelBlueprint.reset();
    RefreshLevelBlueprintTabs();
}

void EditorShell::ShowLevelBlueprintMenu() {
    const auto root = m_editor.GetDocumentSceneRoot();
    const auto& em = m_editor.m_services->GetEntityManager();
    const auto* level = em.IsAlive(root) && em.HasComponent<Scene::LevelBlueprintComponent>(root)
        ? &em.GetComponent<Scene::LevelBlueprintComponent>(root) : nullptr;
    const std::size_t count = level ? level->GraphCount() : 0;
    std::vector<prism::MenuItem> items;
    auto add = prism::MenuItem::Item("Add Level Blueprint...", [this] { PromptLevelBlueprint(); },
                                    "", prism::Icon::Plus);
    if (count >= Scene::kMaximumLevelBlueprints || !em.IsAlive(root)) add.disabled();
    items.push_back(std::move(add));
    items.push_back(prism::MenuItem::Header(std::to_string(count) + " / 4 LEVEL BLUEPRINTS"));
    for (std::size_t i = 0; i < count; ++i) {
        std::string name = level->Name(i).empty() ? "Level Blueprint" : level->Name(i);
        if (level->activeGraph == i) name += " (Active)";
        const std::string path = level->ContentPath(i);
        items.push_back(prism::MenuItem::Sub(std::move(name), {
            prism::MenuItem::Item("Open and set active", [this, i] { ShowLevelBlueprint(i); }, "", prism::Icon::Open),
            prism::MenuItem::Item("Rename...", [this, i] { PromptLevelBlueprint(i); }),
            prism::MenuItem::Header(path.empty() ? "EMBEDDED IN LEVEL" : "Content/" + path)
        }, prism::Icon::LevelBlueprint));
    }
    prism::showMenu(std::move(items), m_levelBlueprintMenuButton->rect(), prism::PopupPlacement::Below);
}

void EditorShell::PromptLevelBlueprint(const std::optional<std::size_t> rename) {
    if (!m_editor.IsAuthoringCommandAllowed()) return;
    const auto root = m_editor.GetDocumentSceneRoot();
    auto& em = m_editor.m_services->GetEntityManager();
    if (!em.IsAlive(root) || !em.HasComponent<Scene::SceneRootComponent>(root)) return;
    const auto* level = em.HasComponent<Scene::LevelBlueprintComponent>(root)
        ? &em.GetComponent<Scene::LevelBlueprintComponent>(root) : nullptr;
    const std::size_t count = level ? level->GraphCount() : 0;
    if ((rename && *rename >= count) || (!rename && count >= Scene::kMaximumLevelBlueprints)) return;
    const auto snapshot = m_editor.m_services->GetProjectFileIndex().GetSnapshot();
    std::vector<std::filesystem::path> paths{{}};
    std::vector<std::string> labels{"Content"};
    int selected = 0;
    for (const auto& entry : snapshot.entries) {
        if (entry.kind != Asset::ProjectFileEntryKind::Directory) continue;
        paths.push_back(entry.relativePath);
        labels.push_back("Content/" + entry.relativePath.generic_string());
        if (entry.relativePath == m_editor.m_assetTableDirectory) selected = static_cast<int>(paths.size() - 1);
    }
    auto form = prism::vbox(8.0F);
    form->add(prism::make<prism::Label>("Name"));
    auto name = prism::make<prism::TextInput>(
        rename ? (level->Name(*rename).empty() ? "Level Blueprint" : level->Name(*rename))
               : "Level Blueprint " + std::to_string(count + 1));
    form->add(name);
    auto folder = prism::make<prism::ComboBox>(std::move(labels), selected);
    if (!rename) {
        form->add(prism::make<prism::Label>("Save in project Content"));
        form->add(folder);
        form->add(prism::make<prism::Label>("The last opened Blueprint is the only one that runs.", prism::FontRole::Small));
    }
    const auto confirm = [this, root, rename, name, folder, paths = std::move(paths), content = snapshot.contentRoot] {
        auto reject = [](const std::string& message) {
            prism::Application::get().notify(message, prism::ToastLevel::Warning);
        };
        auto& manager = m_editor.m_services->GetEntityManager();
        if (!m_editor.IsAuthoringCommandAllowed() || root != m_editor.GetDocumentSceneRoot() ||
            !manager.IsAlive(root)) return;
        std::string label = name->text();
        const auto first = label.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return reject("Enter a Blueprint name");
        label = label.substr(first, label.find_last_not_of(" \t\r\n") - first + 1);
        if (label.size() > 96 || label == "." || label == ".." ||
            label.find_first_of("\\/:*?\"<>|") != std::string::npos ||
            std::ranges::any_of(label, [](unsigned char c) { return c < 32 || c == 127; })) {
            return reject("Choose a shorter name without path characters");
        }
        auto* current = manager.HasComponent<Scene::LevelBlueprintComponent>(root)
            ? &manager.GetComponent<Scene::LevelBlueprintComponent>(root) : nullptr;
        const auto total = current ? current->GraphCount() : 0;
        for (std::size_t i = 0; i < total; ++i) {
            std::string_view existing = current->Name(i);
            if (existing.empty()) existing = "Level Blueprint";
            if ((!rename || *rename != i) && existing == label) return reject("That Blueprint name is already used");
        }
        if (rename) {
            if (*rename >= total) return;
            current->Name(*rename) = label;
            m_editor.m_sceneDirty = true;
            RefreshLevelBlueprintTabs();
            return;
        }
        if (total >= Scene::kMaximumLevelBlueprints || folder->selected() < 0 ||
            static_cast<std::size_t>(folder->selected()) >= paths.size()) return;
        const auto relative = paths[static_cast<std::size_t>(folder->selected())] /
                              (label + ".albp");
        const auto absolute = EditorBlueprintPanel::ResolveLevelContentFile(content, relative);
        std::error_code ec;
        if (absolute.empty() || std::filesystem::exists(absolute, ec) || ec) {
            return reject("Choose an unused file inside project Content");
        }
        Asset::BlueprintAsset graph;
        graph.parentKind = Asset::kLevelBlueprintKind;
        Asset::BlueprintNode begin;
        begin.id = 1;
        begin.type = "event_level_start";
        graph.nodes.push_back(std::move(begin));
        if (!Asset::SaveBlueprintAsset(graph, absolute)) return reject("Could not create the Blueprint asset");
        const auto payload = Asset::SerializeBlueprintAsset(graph);
        if (!current) {
            Scene::LevelBlueprintComponent component{payload, {}};
            component.name = std::move(label);
            component.contentPath = relative.generic_string();
            manager.AddComponent<Scene::LevelBlueprintComponent>(root, std::move(component));
        } else {
            current->extraGraphs.push_back({payload, std::move(label), relative.generic_string()});
        }
        m_editor.m_sceneDirty = true;
        m_editor.RefreshProjectFileIndex();
        ShowLevelBlueprint(total);
    };
    prism::showDialog(rename ? "Rename Level Blueprint" : "Add Level Blueprint", form,
                      {{"Cancel", false, [] {}}, {rename ? "Rename" : "Add Blueprint", true, confirm}}, 480.0F);
}

prism::Ref<prism::Widget> EditorShell::BuildLevelBlueprintPage() {
    m_levelBlueprintPages = prism::make<prism::StackSwitcher>();
    auto page = prism::vbox(4.f);
    auto tools = prism::hbox(4.f);
    tools->setPadding(prism::Margin(5.f, 2.f));
    auto compile = prism::make<prism::Button>("Compile", prism::Icon::Compile, prism::ButtonStyle::Toolbar);
    compile->onClick = [this] { m_levelBlueprint.Compile(); };
    tools->add(compile);
    auto save = prism::make<prism::Button>("Save Level", prism::Icon::Save, prism::ButtonStyle::Toolbar);
    save->onClick = [this] { static_cast<void>(m_levelBlueprint.Save()); };
    tools->add(save);
    auto reference = prism::make<prism::Button>("Add Selected Reference", prism::Icon::Plus, prism::ButtonStyle::Toolbar);
    reference->setTooltip("Select one object in the Outliner to add its level-local reference");
    reference->onClick = [this] { m_levelBlueprint.AddLevelReferenceAtCenter(); };
    tools->add(reference);
    auto body = prism::make<prism::Splitter>(prism::Orientation::Horizontal);
    body->add(m_levelBlueprint.Build(), prism::Splitter::Pane{620.f, 165.f, 1e9F, true});
    // Splitter measures each pane at its actual width, before the scroll box lays out property editors.
    const auto details = m_levelBlueprint.Side();
    details->setVisible(false);
    body->add(details, prism::Splitter::Pane{315.f, 220.f, 460.f, false});
    auto variables = prism::make<prism::Button>("Variables", prism::Icon::NodeSlider, prism::ButtonStyle::Toolbar);
    variables->setCheckable(true);
    const std::weak_ptr<prism::Widget> weakDetails = details;
    const std::weak_ptr<prism::Button> weakVariables = variables;
    variables->onClick = [weakDetails, weakVariables] {
        if (const auto panel = weakDetails.lock()) {
            const bool visible = !panel->visible();
            panel->setVisible(visible);
            if (const auto button = weakVariables.lock()) button->setChecked(visible);
        }
    };
    tools->add(variables);
    auto pins = prism::make<prism::Button>("Pin Style", prism::Icon::ChevronDown, prism::ButtonStyle::Toolbar);
    pins->setTooltip("Choose Classic or Directional pins for this view. Does not change the level.");
    const std::weak_ptr<prism::Button> weakPins = pins;
    pins->onClick = [this, weakPins] {
        if (const auto button = weakPins.lock()) m_levelBlueprint.ShowPinStyleMenu(button->rect());
    };
    tools->add(pins);
    page->add(tools);
    page->add(body, prism::Slot{1.f});
    m_levelBlueprintPages->addPage(Panel(page));
    return m_levelBlueprintPages;
}

prism::Ref<prism::Widget> EditorShell::BuildDetails() {
    // #17 tab, #18 search, #20 the selected object's components (#21 scroll), drawn from the
    // engine's component metadata (EditorDetails).
    m_detailsTabs = prism::make<prism::TabView>();
    m_detailsTabs->setFramed(true);
    m_inspectorDockPage = Panel(m_details2.Build());
    m_detailsTabs->addTab("Inspector", prism::Icon::Properties, m_inspectorDockPage);
    return m_detailsTabs;
}

prism::Ref<prism::Widget> EditorShell::BuildDockBar() {
    auto bar = prism::make<UtilityDockBar>();
    for (std::size_t i = 0; i < kUtilityPanels.size(); ++i) {
        const auto& panel = kUtilityPanels[i];
        auto button = prism::make<UtilityDockButton>(panel,
            [this, index = static_cast<int>(i)] { return DockPanelHost(index); }, m_dockPanelsByIndex[i].get());
        button->setTooltip(std::string(panel.label) + " • Drag to move panel");
        button->setCheckable(true);
        button->onClick = [this, index = static_cast<int>(i)] {
            const auto* const host = DockPanelHost(index);
            if (host && IsUnder(host, m_dockArea.get()) && IsDockPanelShown(index)) {
                SetBottomDockVisible(false);
            } else {
                ShowDockPanel(index);
            }
        };
        bar->addChild(button);
        m_dockButtons[i] = std::move(button);
    }
    UpdateDockState();
    return bar;
}

prism::Ref<prism::Widget> EditorShell::BuildDock() {
    m_bottomTabs = prism::make<prism::TabView>();
    m_bottomTabs->setFramed(true);
    m_bottomTabs->setStripFilter([this](const prism::Widget* page) {
        // Leave extension tabs reachable; only the five footer-owned pages are hidden here.
        return std::none_of(m_dockPanelsByIndex.begin(), m_dockPanelsByIndex.end(),
                            [page](const auto& utility) { return utility.get() == page; });
    });
    m_dockPanelsByIndex = {Panel(m_assetTable.Build()), Panel(m_dockPanels.BuildOutputLog()),
                           Panel(m_dockPanels.BuildConsole()), Panel(m_dockPanels.BuildProfiler()),
                           Panel(m_dockPanels.BuildSearch())};
    for (std::size_t i = 0; i < kUtilityPanels.size(); ++i) {
        m_bottomTabs->addTab(kUtilityPanels[i].label, kUtilityPanels[i].icon, m_dockPanelsByIndex[i], true);
    }
    // Keep this splitter inside a stable frame. A dynamic split can collapse,
    // but it must not replace the whole bottom dock with the remaining tab group.
    auto groups = prism::make<prism::Splitter>(prism::Orientation::Horizontal);
    groups->add(m_bottomTabs, prism::Splitter::Pane{400.0F, 90.0F, 1e9F, true});
    auto area = prism::make<prism::Border>();
    area->setChild(groups);
    return area;
}

namespace {

[[nodiscard]] std::string LowerExtension(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension;
}

} // namespace

bool EditorShell::CanPlaceDroppedContent(const std::string& relativePath) const {
    const std::filesystem::path relative(relativePath);
    const std::string extension = LowerExtension(relative);
    if (relative.empty() || relative.has_root_path() ||
        std::find(relative.begin(), relative.end(), std::filesystem::path("..")) != relative.end()) {
        return false;
    }
    const auto contentRoot = m_editor.m_services->GetProjectFileIndex().GetContentRoot();
    const auto path = contentRoot / relative;
    // Widget Blueprints use a prefab envelope but are mounted by gameplay, not placed as entities.
    if (!contentRoot.empty() && Asset::IsEntityAssetPath(path)) {
        return true;
    }
    const auto kind = contentRoot.empty() ? std::nullopt : Asset::ExpectedAssetKindForPath(path);
    return kind == Asset::AssetKind::Mesh || kind == Asset::AssetKind::ParticleSystem ||
           (kind == Asset::AssetKind::Animation && !m_editor.FindAnimationClipSource(relative).empty()) ||
           extension == ".aemodel" || extension == ".amdl" || Editor::IsModelSourcePath(relative);
}

bool EditorShell::PlaceDroppedContent(const std::string& relativePath, const Scene::Entity parent,
                                      const std::string_view surface) {
    // Entity assets and models go through the same calls as the Asset Table's "Place in Scene".
    const Asset::ProjectFileSnapshot snapshot = m_editor.m_services->GetProjectFileIndex().GetSnapshot();
    const std::filesystem::path relative(relativePath);
    const auto path = snapshot.contentRoot / relative;
    const std::string extension = LowerExtension(relative);
    m_editor.m_contentStatusMessage.clear();
    Scene::Entity placed = Scene::kInvalidEntity;
    if (relative.empty() || relative.has_root_path() ||
        std::find(relative.begin(), relative.end(), std::filesystem::path("..")) != relative.end()) {
        m_editor.m_contentStatusMessage = "Only project content can be placed here.";
    } else if (Asset::IsEntityAssetPath(path)) {
        placed = m_editor.PlaceEntityAsset(path, parent);
    } else if (const auto kind = Asset::ExpectedAssetKindForPath(path);
               kind == Asset::AssetKind::Mesh || Editor::IsModelSourcePath(relative)) {
        if (m_editor.TryQueueHeavyMeshPlacement(path, parent)) {
            m_editor.m_nextPlacementPoint.reset();
            return true;
        }
        placed = m_editor.PlaceModelSource(relative, parent);
    } else if (kind == Asset::AssetKind::ParticleSystem) {
        placed = m_editor.PlaceParticleSystemAsset(relative,parent);
    } else if (extension == ".aemodel" || extension == ".amdl") {
        placed = m_editor.PlaceModelSource(relative, parent);
    } else if (const auto clipSource = kind == Asset::AssetKind::Animation
                                           ? m_editor.FindAnimationClipSource(relative)
                                           : std::filesystem::path{};
               !clipSource.empty()) {
        // The Asset Table lists an animation-only file as its clips: preserve the dropped take.
        placed = m_editor.PlaceModelSource(clipSource, parent, relative);
    } else {
        m_editor.m_contentStatusMessage =
             "Only entity assets, models and Particle Systems can be placed in the " + std::string{surface} + ".";
    }
    // A drop point is for this placement only, whether or not it happened.
    m_editor.m_nextPlacementPoint.reset();
    if (placed == Scene::kInvalidEntity && m_editor.m_contentStatusMessage.empty()) {
        m_editor.m_contentStatusMessage = "Could not place " + relative.filename().string() + ".";
    }
    return placed != Scene::kInvalidEntity;
}

bool EditorShell::DropContentOnOutliner(const std::string& relativePath, const prism::Vec2 at) {
    // Dropped on a row, content goes under that row's object (else where a new object goes).
    Scene::Entity parent = Scene::kInvalidEntity;
    if (m_outliner) {
        if (const prism::TreeNode* node = m_outliner->nodeAt(at); node != nullptr) {
            parent = EntityForTreeId(node->id);
        }
    }
    return PlaceDroppedContent(relativePath, parent, "Outliner");
}

bool EditorShell::DropContentOnViewport(const std::string& relativePath, const prism::Vec2 at) {
    PreviewViewportDrop(std::nullopt);
    if (m_gizmos) {
        if (const std::optional<std::array<float, 3>> point = m_gizmos->WorldPointUnder(at)) {
            m_editor.m_nextPlacementPoint = Math::Vector3{(*point)[0], (*point)[1], (*point)[2]};
        }
    }
    return PlaceDroppedContent(relativePath, Scene::kInvalidEntity, "viewport");
}

bool EditorShell::CanPlaceShape(const SceneObjectKind kind) const {
    return IsLevelPaletteShape(kind) && m_editor.IsAuthoringCommandAllowed();
}

bool EditorShell::DropShapeOnViewport(const SceneObjectKind kind, const prism::Vec2 at) {
    PreviewViewportDrop(std::nullopt);
    if (!CanPlaceShape(kind) || !m_gizmos) return false;
    const auto point = m_gizmos->WorldPointUnder(at);
    if (!point) return false;
    m_editor.m_nextPlacementPoint = Math::Vector3{(*point)[0], (*point)[1], (*point)[2]};
    const auto entity = m_editor.CreateDocumentSceneObject(kind);
    m_editor.m_nextPlacementPoint.reset();
    return entity != Scene::kInvalidEntity;
}

void EditorShell::PreviewViewportDrop(const std::optional<prism::Vec2> at) {
    if (!m_gizmos) {
        return;
    }
    m_gizmos->SetDropPreview(at.has_value() ? m_gizmos->WorldPointUnder(*at) : std::nullopt);
}

void EditorShell::ApplyLayoutPreset(const int preset) {
    // Window > Layout: ready-made arrangements of the panels; every panel re-flows at once.
    ResetPanelLayout();
    if (!m_dockSpace || !m_outlinerTabs || !m_detailsTabs) {
        return;
    }
    const auto moveDetails = [this](const prism::TabView::DockZone zone) {
        const int index = m_detailsTabs->indexOf("Inspector");
        if (index >= 0) {
            static_cast<void>(m_dockSpace->split(m_outlinerTabs.get(), zone, m_detailsTabs->takeTab(index)));
        }
    };
    switch (preset) {
        case 1: break;  // The experimental default is already Inspector under Outliner.
        case 2: moveDetails(prism::TabView::DockZone::Right); break;
        case 3:
            m_editor.m_scenePanelVisible = false;
            m_editor.m_inspectorPanelVisible = false;
            if (m_dockVisible) {
                SetBottomDockVisible(false);
            }
            break;
        default:
            if (!m_dockVisible) {
                SetBottomDockVisible(true);
            }
            break;
    }
    UpdateDockColumns();
}

void EditorShell::UpdateDockColumns() {
    EditorLayoutStore::Instance().SetBool("level.outlinerVisible", m_editor.m_scenePanelVisible);
    EditorLayoutStore::Instance().SetBool("level.inspectorVisible", m_editor.m_inspectorPanelVisible);
    if (m_outlinerColumn && m_outlinerTabs) {
        m_outlinerColumn->setVisible(m_editor.m_scenePanelVisible && m_outlinerTabs->count() > 0);
    }
    if (m_detailsColumn && m_detailsTabs) {
        m_detailsColumn->setVisible(m_editor.m_inspectorPanelVisible && m_detailsTabs->count() > 0);
    }
    if (m_shapesTabs) m_shapesTabs->setVisible(m_shapesTabs->count() > 0);
    RefreshExperimentalSidebar();
    UpdateDockState();
    if (prism::Application::exists()) {
        prism::Application::get().invalidateLayout();
    }
}

void EditorShell::RefreshExperimentalSidebar() {
    if (!m_sidebarColumn) return;
    // Include dock-created split siblings, not just the initial two hosts.
    m_sidebarColumn->setVisible(std::ranges::any_of(m_sidebarColumn->children(),
        [](const auto& widget) { return widget->visible(); }));
}

void EditorShell::ResetPanelLayout() {
    if (!m_dockSpace || !m_outlinerTabs || !m_detailsTabs) {
        return;
    }
    EditorLayoutStore::Instance().ResetAll();
    // Every split-off or floating panel back into the Details area first, then each panel to its own.
    m_dockSpace->dissolve(*m_detailsTabs);
    const auto moveTo = [](prism::TabView& from, prism::TabView& to, const std::string& title) {
        const int index = from.indexOf(title);
        if (index >= 0) {
            to.insertTab(to.count(), from.takeTab(index));
        }
    };
    moveTo(*m_detailsTabs, *m_outlinerTabs, "Outliner");
    if (m_shapesPalette) {
        if (auto* host = PanelHostFor(m_shapesPalette.get()); host && host != m_shapesTabs.get()) {
            m_shapesTabs->insertTab(m_shapesTabs->count(), host->takeTab(host->indexOf(m_shapesPalette.get())));
        }
    }
    moveTo(*m_outlinerTabs, *m_detailsTabs, "Inspector");
    // A reset reopens closed utilities as well as returning moved tabs to their original order.
    for (std::size_t i = 0; i < kUtilityPanels.size(); ++i) {
        const auto& panel = m_dockPanelsByIndex[i];
        auto* const src = DockPanelHost(static_cast<int>(i));
        auto page = src ? src->takeTab(src->indexOf(panel.get()))
                        : prism::TabView::Page{kUtilityPanels[i].label, kUtilityPanels[i].icon, panel, true};
        m_bottomTabs->insertTab(static_cast<int>(i), std::move(page));
    }
    m_bottomTabs->setVisible(true);
    m_bottomTabs->setCurrent(m_bottomTabs->indexOf(m_dockPanelsByIndex[0].get()));
    m_outlinerTabs->setCurrent(0);
    m_detailsTabs->setCurrent(0);
    m_editor.m_scenePanelVisible = true;
    m_editor.m_inspectorPanelVisible = true;
    UpdateDockColumns();
}

prism::TabView* EditorShell::PanelHostFor(prism::Widget* page) {
    for (auto* widget = page ? page->parent() : nullptr; widget != nullptr; widget = widget->parent()) {
        if (auto* tabs = dynamic_cast<prism::TabView*>(widget)) return tabs;
    }
    return nullptr;
}

prism::TabView* EditorShell::DockPanelHost(const int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= m_dockPanelsByIndex.size()) return nullptr;
    const auto& panel = m_dockPanelsByIndex[static_cast<std::size_t>(index)];
    return PanelHostFor(panel.get());
}

bool EditorShell::IsDockPanelShown(const int index) const {
    const auto* const host = DockPanelHost(index);
    if (host == nullptr || host->indexOf(m_dockPanelsByIndex[static_cast<std::size_t>(index)].get()) != host->current()) {
        return false;
    }
    for (const prism::Widget* widget = host; widget != nullptr; widget = widget->parent()) {
        if (!widget->visible()) return false;
    }
    return true;
}

void EditorShell::UpdateDockState() {
    if (m_dockArea) m_dockArea->setVisible(m_dockVisible && HasDockPages(*m_dockArea));
    for (std::size_t i = 0; i < m_dockPanelsByIndex.size(); ++i) {
        if (m_dockButtons[i]) m_dockButtons[i]->setChecked(IsDockPanelShown(static_cast<int>(i)));
        if (m_bottomTabs && DockPanelHost(static_cast<int>(i)) == m_bottomTabs.get() &&
            m_bottomTabs->indexOf(m_dockPanelsByIndex[i].get()) == m_bottomTabs->current()) {
            m_lastBottomPanel = static_cast<int>(i);
        }
    }
    EditorLayoutStore::Instance().SetInt("level.dockTab", m_lastBottomPanel);
}

void EditorShell::SetBottomDockVisible(const bool visible) {
    m_dockVisible = visible;
    EditorLayoutStore::Instance().SetBool("level.dockVisible", visible);
    UpdateDockState();
}

void EditorShell::SyncLevelPanels() {
    // Callbacks may close their own tab. Keep the body alive until they return.
    const auto panels = LevelPanels();
    for (const auto& panel : panels) {
        if (!panel->owner) continue;
        auto* tabs = PanelHostFor(panel->body.get());
        if (panel->reveal) {
            panel->reveal = false;
            if (!tabs) {
                tabs = m_bottomTabs.get();
                tabs->addTab(panel->title, prism::Icon::None, panel->body);
                tabs->setVisible(true);
            }
            tabs->setCurrent(tabs->indexOf(panel->body.get()));
            if (IsUnder(tabs, m_dockArea.get())) SetBottomDockVisible(true);
            if (tabs == m_outlinerTabs.get()) m_editor.m_scenePanelVisible = true;
            if (tabs == m_detailsTabs.get()) m_editor.m_inspectorPanelVisible = true;
            UpdateDockColumns();
        }
        bool visible = tabs && tabs->current() == tabs->indexOf(panel->body.get()) && !m_host.HasOpaqueFullPage();
        for (auto* p = panel->body.get(); p && visible; p = p->parent()) visible = p->visible();
        if (!visible && !panel->shown) continue;
        panel->shown = visible;
        LevelPanelFrame frame;
        if (visible && m_editor.GetPlayModeState() == EditorPlayModeState::Playing) {
            frame.input = LevelPanelFrame::Input::Blocked;
            const auto loading = m_editor.GetLoadingState();
            const auto* engine = dynamic_cast<const Core::EngineCore*>(m_editor.m_simulationControl);
            const auto field = engine ? engine->GetUIRuntime().GetFocusedEntity() : Scene::kInvalidEntity;
            const auto& entities = m_editor.GetActiveServices().GetEntityManager();
            const bool typing = entities.IsAlive(field) && entities.HasComponent<Scene::UITextInputComponent>(field);
            const auto* focus = m_host.App().focus();
            const bool ownsKeyboard = focus == m_viewport.get() ||
                (m_editor.IsGameMouseCaptured() && (!focus || focus == m_playButton.get()));
            if (engine && m_editor.IsGameWorkspaceActive() && !typing && !loading.startup && !loading.busy &&
                !m_editor.m_playBootSplashActive &&
                m_renderLoadDone && m_viewport && m_viewport->visible() && m_editor.m_viewports.level &&
                m_editor.GetActiveServices().GetWindowManager().IsFocused() &&
                m_host.App().activeWindow() == EditorHost::kMainWindow &&
                (ownsKeyboard || m_host.App().platform().singleSurface()) && !m_editor.IsViewportFlying()) {
                const auto r = m_viewport->rect();
                const prism::Rect image{std::floor(r.x), std::floor(r.y), std::floor(r.w), std::floor(r.h)};
                const auto view = m_host.CaptureViewInput(image);
                if (!view.wantTextInput && !view.alt && !(view.ctrl && focus != m_viewport.get()) &&
                    image.w > 0 && image.h > 0) {
                    const float scale = PixelsPerUnit(view.dpiScale);
                    frame.viewportPixels = {view.imageOrigin.x, view.imageOrigin.y, image.w * scale, image.h * scale};
                    frame.input = LevelPanelFrame::Input::Live;
                }
            }
        }
        const bool hadMarkers = !panel->markers.empty();
        panel->markers.clear();
        panel->frame(frame, *panel);
        if (hadMarkers || !panel->markers.empty()) m_viewport->invalidate();
    }
}

void EditorShell::ShowDockPanel(const int index) {
    auto* const host = DockPanelHost(index);
    if (host == nullptr) {
        MoveDockPanel(index, m_bottomTabs.get(), PanelPlacement::Tab);
        return;
    }
    const bool inBottomDock = IsUnder(host, m_dockArea.get());
    host->setCurrent(host->indexOf(m_dockPanelsByIndex[static_cast<std::size_t>(index)].get()));
    if (inBottomDock) {
        SetBottomDockVisible(true);
    } else {
        if (host == m_outlinerTabs.get()) m_editor.m_scenePanelVisible = true;
        if (host == m_detailsTabs.get()) m_editor.m_inspectorPanelVisible = true;
        UpdateDockColumns();
    }
}

void EditorShell::MoveDockPanel(const int index, prism::TabView* const target, const PanelPlacement placement) {
    if (index < 0 || static_cast<std::size_t>(index) >= kUtilityPanels.size() ||
        !m_dockSpace || (target == nullptr && placement != PanelPlacement::Floating)) return;
    auto* const source = DockPanelHost(index);
    if (source && source == target && (placement == PanelPlacement::Tab || source->count() == 1)) {
        ShowDockPanel(index);
        return;
    }
    const auto utility = static_cast<std::size_t>(index);
    const auto& panel = m_dockPanelsByIndex[utility];
    auto page = source ? source->takeTab(source->indexOf(panel.get()))
                       : prism::TabView::Page{kUtilityPanels[utility].label, kUtilityPanels[utility].icon, panel, true};
    switch (placement) {
    case PanelPlacement::Tab: {
        int slot = target->count();
        if (!source && target == m_bottomTabs.get()) {
            // Reopening a closed tab uses its familiar place, without moving open tabs.
            for (std::size_t next = utility + 1; next < kUtilityPanels.size(); ++next) {
                const int neighbour = target->indexOf(m_dockPanelsByIndex[next].get());
                if (neighbour >= 0) {
                    slot = neighbour;
                    break;
                }
            }
        }
        target->insertTab(slot, std::move(page));
        break;
    }
    case PanelPlacement::Below:
        static_cast<void>(m_dockSpace->split(target, prism::TabView::DockZone::Bottom, std::move(page)));
        break;
    case PanelPlacement::Beside:
        static_cast<void>(m_dockSpace->split(target,
            target == PanelHostFor(m_inspectorDockPage.get()) ? prism::TabView::DockZone::Left : prism::TabView::DockZone::Right,
            std::move(page)));
        break;
    case PanelPlacement::Floating:
        static_cast<void>(m_dockSpace->floatPage(std::move(page), m_host.App().windowSize() * 0.25F, m_bottomTabs.get()));
        break;
    }
    if (source && source->onTabsChanged) source->onTabsChanged();
    if (target && target != source && target->onTabsChanged) target->onTabsChanged();
    ShowDockPanel(index);
}

// ---------------------------------------------------------------------------------- add / filter


void EditorShell::ShowCommandPalette() {
    const auto itemFor = [this](const EditorCommand& command, const bool withCategory) {
        const std::string id = command.id;
        prism::MenuItem item = prism::MenuItem::Item(withCategory ? Editor::CommandTitleText(command) : command.label,
                                                     [this, id] { static_cast<void>(m_editor.RunEditorCommand(id)); },
                                                     DisplayEditorShortcut(command.shortcuts[0]));
        if (!Editor::IsCommandEnabled(command)) {
            item.disabled();
        }
        return item;
    };
    std::vector<prism::MenuItem> items;
    // The commands run last, most recent first; then every command by its category.
    for (const std::string& recent : m_editor.m_recentCommandIds) {
        if (const EditorCommand* const command = m_editor.FindEditorCommand(recent)) {
            items.push_back(itemFor(*command, true));
        }
    }
    if (!items.empty()) {
        items.push_back(prism::MenuItem::Sep());
    }
    std::vector<std::string> categories;
    for (const EditorCommand& command : m_editor.GetEditorCommands()) {
        if (std::find(categories.begin(), categories.end(), command.category) == categories.end()) {
            categories.push_back(command.category);
        }
    }
    for (const std::string& category : categories) {
        std::vector<prism::MenuItem> group;
        for (const EditorCommand& command : m_editor.GetEditorCommands()) {
            if (command.category == category) {
                group.push_back(itemFor(command, false));
            }
        }
        items.push_back(prism::MenuItem::Sub(category, std::move(group)));
    }
    const prism::Vec2 size = m_host.App().windowSize();
    prism::showSearchMenu(std::move(items), prism::Rect{size.x * 0.5F - 240.0F, 70.0F, 480.0F, 1.0F}, prism::PopupPlacement::Below,
                          "Run a command");
}

void EditorShell::ShowShapesPalette() {
    if (!m_shapesTabs || !m_dockSpace) return;
    if (!m_shapesPalette) {
        auto list = prism::vbox(4.0F);
        list->setPadding(prism::Margin(7.0F));
        list->add(prism::make<prism::Label>("Drag to viewport or click", prism::FontRole::Small));
        for (const auto kind : kPaletteShapes) {
            if (!IsLevelPaletteShape(kind)) continue;
            const auto* descriptor = Scene::Objects::FindSceneObjectDescriptor(kind);
            auto button = prism::make<ShapePaletteButton>(std::string(descriptor->displayName), m_icons.Object(kind, 32), kind);
            button->onClick = [this, kind] {
                if (CanPlaceShape(kind)) static_cast<void>(m_editor.CreateDocumentSceneObject(kind));
            };
            list->add(button);
        }
        auto scroll = prism::make<prism::ScrollView>();
        scroll->setContent(list);
        m_shapesPalette = Panel(scroll);
    }
    auto* host = PanelHostFor(m_shapesPalette.get());
    if (!host) {
        m_shapesTabs->addTab("Shapes", prism::Icon::Cube, m_shapesPalette, true);
    } else if (host != m_shapesTabs.get()) {
        m_shapesTabs->insertTab(m_shapesTabs->count(), host->takeTab(host->indexOf(m_shapesPalette.get())));
    }
    m_shapesTabs->setCurrent(m_shapesTabs->indexOf(m_shapesPalette.get()));
    UpdateDockColumns();
}

void EditorShell::ShowAddMenu(const Scene::Entity explicitParent, const std::optional<prism::Rect> anchor) {
    // GET CONTENT, PLACE OBJECTS (a flyout per group) and RECENTLY PLACED; typing searches them all.
    // Only what a level holds: a character's parts are built in an Entity, and an entity of the
    // project (a player, a character) is offered under Basic once it is in Content.
    const auto place = [this, explicitParent](const SceneObjectKind kind) {
        static_cast<void>(m_editor.CreateDocumentSceneObject(kind, explicitParent));
        const int key = static_cast<int>(kind);
        m_recentKinds.erase(std::remove(m_recentKinds.begin(), m_recentKinds.end(), key), m_recentKinds.end());
        m_recentKinds.insert(m_recentKinds.begin(), key);
        if (m_recentKinds.size() > 5U) {
            m_recentKinds.resize(5U);
        }
    };
    const auto itemFor = [this, &place](const SceneObjectKind kind, std::string label = {}) {
        const Scene::Objects::SceneObjectDescriptor* const descriptor = Scene::Objects::FindSceneObjectDescriptor(kind);
        if (label.empty()) {
            label = descriptor != nullptr ? std::string(descriptor->displayName) : std::string("Object");
        }
        prism::MenuItem item = prism::MenuItem::Item(label, [place, kind] { place(kind); }, "", ObjectKindGlyph(kind));
        if (const EditorIcons::Image icon = m_icons.Object(kind, 16); icon) {
            item.withImage(icon.pixels, icon.size);
        }
        return item;
    };
    const auto offered = [](const SceneObjectKind kind) {
        const Scene::Objects::SceneObjectDescriptor* const descriptor = Scene::Objects::FindSceneObjectDescriptor(kind);
        return descriptor != nullptr && descriptor->libraryCreatable && IsObjectOffered(kind, AddObjectContext::Level);
    };
    std::set<int> grouped;
    const auto group = [&](const char* const title, const prism::Icon icon, std::initializer_list<SceneObjectKind> kinds,
                           std::vector<prism::MenuItem> extra = {}) {
        std::vector<prism::MenuItem> sub = std::move(extra);
        for (const SceneObjectKind kind : kinds) {
            if (offered(kind)) {
                sub.push_back(itemFor(kind));
                grouped.insert(static_cast<int>(kind));
            }
        }
        return prism::MenuItem::Sub(title, std::move(sub), icon);
    };

    std::vector<prism::MenuItem> items;
    items.push_back(prism::MenuItem::Header("GET CONTENT"));
    items.push_back(prism::MenuItem::Item("Import Files...", [this] {
        static_cast<void>(m_editor.PromptImportFiles(m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot));
    }, "", prism::Icon::Open));
    items.push_back(prism::MenuItem::Item("Import Folder...", [this] {
        static_cast<void>(m_editor.PromptImportFolder(m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot));
    }, "", prism::Icon::FolderOpen));
    items.push_back(prism::MenuItem::Header("PLACE OBJECTS"));

    // The project's own entities (a player, a character): placed as they are in Content.
    std::vector<prism::MenuItem> entities;
    {
        const Asset::ProjectFileSnapshot snapshot = m_editor.m_services->GetProjectFileIndex().GetSnapshot();
        for (const Asset::ProjectFileEntry& entry : snapshot.entries) {
            if (entry.kind != Asset::ProjectFileEntryKind::File || !entry.entityPrefab) {
                continue;
            }
            const std::filesystem::path absolute = snapshot.contentRoot / entry.relativePath;
            entities.push_back(prism::MenuItem::Item(entry.relativePath.stem().string(), [this, absolute] {
                static_cast<void>(m_editor.PlaceEntityAsset(absolute));
            }, "", prism::Icon::PreviewCharacter));
        }
    }
    items.push_back(group("Basic", prism::Icon::Object3D,
                          {SceneObjectKind::Object3D, SceneObjectKind::Marker3D, SceneObjectKind::SpawnPoint3D,
                           SceneObjectKind::Camera3D, SceneObjectKind::Light3D, SceneObjectKind::Area3D},
                          std::move(entities)));
    items.push_back(group("Lights", prism::Icon::Light,
                          {SceneObjectKind::DirectionalLight3D, SceneObjectKind::Light3D, SceneObjectKind::WorldEnvironment3D,
                           SceneObjectKind::Sky, SceneObjectKind::ReflectionProbe3D}));
    items.push_back(group("Shapes", prism::Icon::Cube, kPaletteShapes,
                          {prism::MenuItem::Item("Dock Shapes beside Outliner", [this] { ShowShapesPalette(); },
                                                 "", prism::Icon::Layers),
                           prism::MenuItem::Sep()}));
    items.push_back(group("Cinematic", prism::Icon::Camera,
                          {SceneObjectKind::Camera3D, SceneObjectKind::SpringArm3D, SceneObjectKind::AnimationSequencer}));
    items.push_back(group("Visual Effects", prism::Icon::Environment,
                          {SceneObjectKind::ParticleEmitter3D, SceneObjectKind::Decal3D, SceneObjectKind::FogVolume3D}));
    items.push_back(group("Volumes", prism::Icon::Collider,
                          {SceneObjectKind::Area3D, SceneObjectKind::Collider3D, SceneObjectKind::NavMeshVolume3D,
                           SceneObjectKind::LevelStreamer3D, SceneObjectKind::WorldPartition3D, SceneObjectKind::Occluder3D,
                           SceneObjectKind::VisibilityRegion3D}));
    // Kept for what comes next; nothing in it yet.
    items.push_back(prism::MenuItem::Sub("More", {prism::MenuItem::Item("Nothing here yet", {}).disabled()}, prism::Icon::Plus));
    if (!m_recentKinds.empty()) {
        items.push_back(prism::MenuItem::Header("RECENTLY PLACED"));
        for (const int key : m_recentKinds) {
            items.push_back(itemFor(static_cast<SceneObjectKind>(key)));
        }
    }
    prism::showSearchMenu(std::move(items), anchor.value_or(m_placeObjectButton ? m_placeObjectButton->rect() : prism::Rect{}),
                          prism::PopupPlacement::Below,
                          "Search objects", true);
}

// ---------------------------------------------------------------------------------------- refresh

std::vector<Scene::Entity> EditorShell::OutlinerRoots() {
    // The scene root is structural and stays out of the Outliner, as it always has: when the
    // document has its Viewport, the rows start at the scene root's children (the Viewport and
    // anything beside it); a document without one lists its roots.
    if (m_editor.GetDocumentViewport() != Scene::kInvalidEntity) {
        const Scene::Entity sceneRoot = m_editor.GetDocumentSceneRoot();
        if (sceneRoot != Scene::kInvalidEntity) {
            return m_editor.m_services->GetSceneGraph().GetChildren(m_editor.m_services->GetEntityManager(),
                                                                         sceneRoot);
        }
    }
    return m_editor.GetDocumentRoots();
}

int EditorShell::TreeIdFor(const Scene::Entity entity) {
    m_treeEntities.push_back(entity);
    return static_cast<int>(m_treeEntities.size());
}

Scene::Entity EditorShell::EntityForTreeId(const int id) const {
    if (id <= 0 || static_cast<std::size_t>(id) > m_treeEntities.size()) {
        return Scene::kInvalidEntity;
    }
    return m_treeEntities[static_cast<std::size_t>(id - 1)];
}

std::uint64_t EditorShell::OutlinerSignature() {
    std::uint64_t h = 1469598103934665603ULL;
    std::uint64_t types = 0;
    Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
    const std::function<void(Scene::Entity, int)> visit = [&](const Scene::Entity e, const int depth) {
        Hash(h, (static_cast<std::uint64_t>(e.index) << 32U) | e.generation);
        Hash(h, static_cast<std::uint64_t>(depth));
        Hash(h, m_editor.GetEntityDisplayLabel(e));
        if (m_outlinerPage->Searching()) {
            Hash(types, m_editor.GetOutlinerTypeTag(e));
            Hash(types, std::string(m_editor.GetObjectTypeName(e)));
            for (const auto type : em.GetComponentTypes(e)) {
                Hash(types, type.hash_code());
            }
        }
        Hash(h, m_editor.IsEntitySelected(e) ? 1U : 0U);
        if (m_editor.IsSealedHierarchyRow(e)) {
            return; // a placed entity is one row: its inside is the Entity Editor's
        }
        for (const Scene::Entity child : m_editor.m_services->GetSceneGraph().GetChildren(em, e)) {
            visit(child, depth + 1);
        }
    };
    for (const Scene::Entity root : OutlinerRoots()) {
        visit(root, 0);
    }
    for (const Scene::Entity e : m_editor.GetSelectedEntities()) {
        Hash(h, (static_cast<std::uint64_t>(e.index) << 32U) | e.generation);
    }
    // A change of query or component membership does not require rebuilding the hierarchy.
    m_outlinerPage->typeSignature = types;
    return h;
}

void EditorShell::RefreshSearchResults() {
    const auto& provider = OutlinerSearch();
    const auto& metadata = Scene::GetSceneComponentMetadataRegistry();
    auto& em = m_editor.GetActiveServices().GetEntityManager();
    std::vector<OutlinerResults::Row> rows;
    std::vector<const char*> components;
    const auto sceneRoot = m_editor.GetDocumentSceneRoot();
    const bool filtering = m_outlinerPage->FilteringPrefabs();
    const auto& query = m_outlinerPage->query;
    auto lower = [](std::string value) {
        for (auto& ch : value) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return value;
    };
    const auto plainQuery = provider.owner || query.empty() ? std::string{} : lower(query);
    std::size_t pending = 0;
    std::size_t unavailable = 0;
    std::unordered_map<std::string, std::size_t> occurrences;
    // Use exactly the same entities as the tree, including its sealed-instance boundary.
    for (const auto entity : m_treeEntities) {
        const auto match = filtering ? m_outlinerPage->PrefabMatch(entity) : PrefabLightMatch::Changed;
        if (match == PrefabLightMatch::Matches || match == PrefabLightMatch::OutOfScope) continue;
        const auto label = m_editor.GetEntityDisplayLabel(entity);
        const std::string type(m_editor.GetObjectTypeName(entity));
        if (!query.empty() && provider.owner && provider.matches) {
            components.clear();
            for (const auto component : em.GetComponentTypes(entity)) {
                if (const auto* entry = metadata.FindTypeByIndex(component)) {
                    components.push_back(entry->displayName.c_str());
                    components.push_back(entry->cppName.c_str());
                }
            }
            const auto tag = m_editor.GetOutlinerTypeTag(entity);
            if (!provider.matches(query.c_str(), label.c_str(), type.c_str(), tag.c_str(), components.data(),
                                  static_cast<std::uint32_t>(components.size()))) continue;
        } else if (!plainQuery.empty() && lower(label).find(plainQuery) == std::string::npos) {
            continue;
        }
        if (match == PrefabLightMatch::Pending) { ++pending; continue; }
        if (match == PrefabLightMatch::Unavailable) { ++unavailable; continue; }
        std::string path;
        for (const auto ancestor : m_editor.GetDocumentAncestry(entity)) {
            if (ancestor != entity && ancestor != sceneRoot) {
                if (!path.empty()) {
                    path += " / ";
                }
                path += m_editor.GetEntityDisplayLabel(ancestor);
            }
        }
        if (path.empty()) {
            path = "Level root";
        }
        const auto icon = m_icons.Object(Scene::ResolveSceneObjectKind(em, entity), 16);
        const auto fullPath = path + " / " + label;
        ++occurrences[fullPath];
        rows.push_back({entity, label, type, path, fullPath, icon});
    }
    for (auto& row : rows) {
        // Siblings may have identical labels. Only show a disambiguator when paths collide.
        if (occurrences.at(row.tooltip) > 1) {
            row.name += "  #" + std::to_string(row.entity.index);
            row.tooltip += "  #" + std::to_string(row.entity.index);
        }
        row.tooltip += "\n" + row.type;
    }
    m_outlinerPage->Show(std::move(rows), unavailable, pending);
}

void EditorShell::RefreshOutliner() {
    if (!m_outliner) {
        return;
    }
    const bool extended = m_outlinerPage->Sync(&m_editor.GetActiveServices(), m_editor.GetActiveScenePath(),
        m_editor.GetPlayModeState() == EditorPlayModeState::Edit && !m_editor.IsGameWorkspaceActive() &&
        !m_editor.IsEntityDocumentActive() && m_editor.GetPreviewCamera() == Scene::kInvalidEntity,
        PrefabOverridesInspector().fields);
    if (m_outlinerPage->changed) {
        m_outliner->setFilter(extended ? "" : m_outlinerSearch->text());
    }
    // Walking the whole level for its signature is done a dozen times a second, not every frame;
    // a change of selection is taken at once (the tree shows it).
    {
        std::uint64_t selection = 1469598103934665603ULL;
        for (const Scene::Entity e : m_editor.m_selectedEntities) {
            selection = (selection ^ ((static_cast<std::uint64_t>(e.index) << 32U) | e.generation)) * 1099511628211ULL;
        }
        const auto now = std::chrono::steady_clock::now();
        if (!m_outlinerPage->changed && selection == m_outlinerSelection &&
            now - m_outlinerCheckedAt < std::chrono::milliseconds(80)) {
            return;
        }
        m_outlinerSelection = selection;
        m_outlinerCheckedAt = now;
    }
    const auto updatePrefabMatches = [this] {
        if (!m_outlinerPage->FilteringPrefabs()) return false;
        auto& services = m_editor.GetActiveServices();
        const auto& em = services.GetEntityManager();
        std::vector<OutlinerPage::PrefabCandidate> candidates;
        for (const auto entity : m_treeEntities) {
            if (m_editor.IsSealedHierarchyRow(entity) && em.HasComponent<Scene::LightComponent>(entity)) {
                candidates.push_back({entity, &em.GetComponent<Scene::PrefabInstanceComponent>(entity),
                                      &em.GetComponent<Scene::LightComponent>(entity)});
            }
        }
        return m_outlinerPage->UpdatePrefabMatches(services, candidates);
    };
    const auto previousTypes = m_outlinerPage->typeSignature;
    const std::uint64_t signature = OutlinerSignature();
    if (signature == m_outlinerSignature) {
        // A value-only edit, Reset, Undo, Redo or source change does not change the tree signature.
        const bool prefabMatchesChanged = updatePrefabMatches();
        if (m_outlinerPage->Searching() &&
            (m_outlinerPage->changed || prefabMatchesChanged || previousTypes != m_outlinerPage->typeSignature)) {
            RefreshSearchResults();
        }
        m_outlinerPage->changed = false;
        return;
    }
    m_outlinerSignature = signature;
    m_syncingSelection = true;
    m_outliner->clear();
    m_treeEntities.clear();
    Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
    std::vector<int> selected;
    std::unordered_map<std::uint64_t, int> rowOf;
    const std::function<void(prism::TreeNode*, Scene::Entity)> add = [&](prism::TreeNode* parent,
                                                                           const Scene::Entity e) {
        const int id = TreeIdFor(e);
        const std::string_view typeName = m_editor.GetObjectTypeName(e);
        prism::TreeNode* node = m_outliner->addNode(parent, m_editor.GetEntityDisplayLabel(e), prism::Icon::Dot, id);
        const auto kind = Scene::ResolveSceneObjectKind(em, e);
        if (const auto icon = m_icons.Object(kind, 16); icon) {
            node->image = icon.pixels;
            node->imageSize = icon.size;
        }
        if (kind == Scene::Objects::SceneObjectKind::Folder) {
            node->expandedImage = m_icons.Folder(16, true).pixels;
        }
        node->badge = std::string(typeName);
        rowOf[(static_cast<std::uint64_t>(e.index) << 32U) | e.generation] = id;
        // A placed entity is one row, like a mesh is one object: what is inside it belongs to the
        // Entity Editor (double-click or Open Entity), not to the level's tree.
        if (m_editor.IsSealedHierarchyRow(e)) {
            return;
        }
        for (const Scene::Entity child : m_editor.m_services->GetSceneGraph().GetChildren(em, e)) {
            add(node, child);
        }
    };
    for (const Scene::Entity root : OutlinerRoots()) {
        add(nullptr, root);
    }
    // Something selected inside a placed entity shows as its entity's row.
    for (const Scene::Entity e : m_editor.GetSelectedEntities()) {
        const Scene::Entity owner = m_editor.ResolveHierarchyRowOwner(e);
        const auto row = rowOf.find((static_cast<std::uint64_t>(owner.index) << 32U) | owner.generation);
        if (row != rowOf.end() && std::find(selected.begin(), selected.end(), row->second) == selected.end()) {
            selected.push_back(row->second);
        }
    }
    m_outliner->setSelection(selected);
    m_outliner->setFilter(extended ? "" : m_outlinerSearch->text());
    m_outliner->refresh();
    static_cast<void>(updatePrefabMatches());
    if (m_outlinerPage->Searching()) {
        RefreshSearchResults();
    }
    m_outlinerPage->changed = false;
    m_syncingSelection = false;
}

void EditorShell::RefreshDetails() {
    m_details2.Refresh();
}

void EditorShell::BuildPlayPresentation(prism::Overlay& root) {
    m_playLayer = prism::make<prism::Overlay>();
    m_playLayer->setVisible(false);
    root.add(m_playLayer);
    auto row = prism::hbox(4.F);
    row->setPadding(prism::Margin(8.F,3.F,8.F,3.F));
    auto game = prism::make<prism::Button>("Game",prism::Icon::Camera,prism::ButtonStyle::Toolbar);
    game->setTooltip("Return keyboard and mouse to the player camera");
    game->onClick = [this] {
        if (m_editor.GetPlayModeState() == EditorPlayModeState::Playing) {
            m_host.App().setFocus(m_viewport.get());
            m_editor.SetGameMouseCaptured(true);
        }
    };
    m_playDebugButton = prism::make<prism::Button>("Debug",prism::Icon::Wireframe,prism::ButtonStyle::Toolbar);
    m_playDebugButton->onClick = [this] { ShowPlayDebugMenu(); };
    m_playDisplayButton = prism::make<prism::Button>("Display",prism::Icon::Frame,prism::ButtonStyle::Toolbar);
    m_playDisplayButton->onClick = [this] { ShowPlayDisplayMenu(); };
    m_playPresentationPause = prism::make<prism::Button>("Pause",prism::Icon::Pause,prism::ButtonStyle::Toolbar);
    m_playPresentationPause->onClick = [this] {
        if (m_editor.GetPlayModeState() == EditorPlayModeState::Paused) {
            if (m_editor.ResumePlayMode()) m_host.App().setFocus(m_viewport.get());
        } else static_cast<void>(m_editor.PausePlayMode());
    };
    m_playPresentationStop = prism::make<prism::Button>("Stop",prism::Icon::Stop,prism::ButtonStyle::Toolbar);
    m_playPresentationStop->onClick = [this] { static_cast<void>(m_editor.StopPlayMode()); };
    m_playPresentationExit = prism::make<prism::Button>("Exit Fullscreen",prism::Icon::LayoutViewport,prism::ButtonStyle::Toolbar);
    m_playPresentationExit->onClick = [this] {
        SetPlayPresentation(m_playPresentation == PlayPresentation::Fullscreen ? m_returnFromFullscreen
                                                                               : PlayPresentation::Embedded);
    };
    for (const auto& button : {game,m_playDebugButton,m_playDisplayButton,m_playPresentationPause,
                               m_playPresentationStop,m_playPresentationExit}) row->add(button);
    m_playSize = prism::make<prism::Label>("",prism::FontRole::Small);
    m_playSize->setColor(prism::ThemeColor(&prism::Theme::textDim));
    row->add(m_playSize,prism::Slot{0.F,{},prism::HAlign::Left,prism::VAlign::Center});
    m_playControls = prism::make<prism::Border>();
    m_playControls->setChild(row);
    m_playControls->setBackground(prism::ThemeColor(&prism::Theme::panel));
    m_playControls->setBorder(prism::ThemeColor(&prism::Theme::border),prism::Margin(1.F));
    m_playControls->setRadius(5.F);
    m_playMetrics = prism::make<prism::Label>("",prism::FontRole::Small);
    m_playMetrics->setColor(prism::ThemeColor(&prism::Theme::text));
}

void EditorShell::ShowPlayModeMenu() {
    const auto preference = m_editor.m_extendedPreferences.playWindowMode;
    std::vector<prism::MenuItem> items;
    for (const auto mode : {PlayPresentation::Embedded,PlayPresentation::Maximized,PlayPresentation::Fullscreen}) {
        if (mode == PlayPresentation::Fullscreen && m_host.App().platform().singleSurface()) continue;
        const char* label = mode == PlayPresentation::Embedded ? "Embedded" :
                            mode == PlayPresentation::Maximized ? "Maximized" : "Fullscreen";
        const auto current = m_playPresentationSession ? m_playPresentation : ResolvePlayPresentation(preference,false);
        items.push_back(prism::MenuItem::Check(label,current==mode,[this,mode] {
            if (m_editor.SetEditorSetting(EditorSettingId::kPlayWindowMode,static_cast<std::int64_t>(mode)) &&
                m_editor.GetPlayModeState() != EditorPlayModeState::Edit) SetPlayPresentation(mode);
        }));
    }
    prism::showMenu(std::move(items),m_playModeButton->rect(),prism::PopupPlacement::Below);
}

void EditorShell::ShowPlayDebugMenu() {
    std::vector<prism::MenuItem> items;
    items.push_back(prism::MenuItem::Check("Trajectory",m_playShowTrajectory,[this]{m_playShowTrajectory=!m_playShowTrajectory;}));
    items.push_back(prism::MenuItem::Check("Collision Wireframes",m_playShowCollision,[this]{m_playShowCollision=!m_playShowCollision;}));
    items.push_back(prism::MenuItem::Check("FPS",m_playShowFps,[this]{m_playShowFps=!m_playShowFps;}));
    prism::showMenu(std::move(items),m_playDebugButton->rect(),prism::PopupPlacement::Below);
}

void EditorShell::ShowPlayDisplayMenu() {
    std::vector<prism::MenuItem> items;
    items.push_back(prism::MenuItem::Header("ASPECT"));
    for (const auto aspect : {PlayAspect::Fill,PlayAspect::Landscape,PlayAspect::Portrait}) {
        const char* label = aspect == PlayAspect::Fill ? "Fill Window" : aspect == PlayAspect::Landscape ? "16:9" : "9:16";
        items.push_back(prism::MenuItem::Check(label,m_playAspect==aspect,[this,aspect] {
            m_playAspect=aspect; m_playSurface->SetAspect(aspect);
        }));
    }
    items.push_back(prism::MenuItem::Sep());
    items.push_back(prism::MenuItem::Header("RENDER RESOLUTION"));
    for (const auto scale : {1.F,.75F,.5F}) {
        const auto label=std::to_string(static_cast<int>(scale*100.F))+"%";
        items.push_back(prism::MenuItem::Check(label,m_playResolutionScale==scale,[this,scale]{m_playResolutionScale=scale;}));
    }
    if (!m_host.App().platform().singleSurface()) {
        items.push_back(prism::MenuItem::Sep());
        items.push_back(prism::MenuItem::Check("Fullscreen (F11)",m_playPresentation==PlayPresentation::Fullscreen,[this]{
            SetPlayPresentation(m_playPresentation==PlayPresentation::Fullscreen ? m_returnFromFullscreen : PlayPresentation::Fullscreen);
        }));
    }
    prism::showMenu(std::move(items),m_playDisplayButton->rect(),prism::PopupPlacement::Below);
}

void EditorShell::SetPlayPresentation(PlayPresentation presentation) {
    if (!m_playSurface || !m_playLayer || !m_safeFrame) return;
    if (presentation != PlayPresentation::Embedded && m_editor.GetPlayModeState() == EditorPlayModeState::Edit) return;
    if (m_host.App().platform().singleSurface() && presentation == PlayPresentation::Fullscreen)
        presentation = PlayPresentation::Maximized;
    if (presentation == m_playPresentation) return;
    // Window-mode changes may warp the native cursor. Keep their pointer movement out of gameplay.
    if (m_playPresentationSession && m_editor.IsGameMouseCaptured()) m_editor.SetGameMouseCaptured(false);
    auto& wm = m_editor.GetActiveServices().GetWindowManager();
    if (m_playPresentation == PlayPresentation::Fullscreen && m_windowModeBeforeFullscreen) {
        wm.SetWindowMode(*m_windowModeBeforeFullscreen);
        m_windowModeBeforeFullscreen.reset();
    }
    if (presentation == PlayPresentation::Fullscreen) {
        m_returnFromFullscreen = m_playPresentation == PlayPresentation::Embedded && !m_playPresentationSession
            ? PlayPresentation::Maximized : m_playPresentation;
        auto prior = wm.GetWindowMode();
        // The native titlebar may maximize directly, independently of the manager's last requested mode.
        if (auto* window = Window::GlfwWindowFromNativeHandle(wm.GetNativeWindowHandle()); window &&
            prior == Platform::WindowMode::Windowed && glfwGetWindowAttrib(window,GLFW_MAXIMIZED)==GLFW_TRUE)
            prior = Platform::WindowMode::Maximized;
        m_windowModeBeforeFullscreen = prior;
        wm.SetWindowMode(Platform::WindowMode::Fullscreen);
        if (!wm.IsFullscreen()) {
            wm.SetWindowMode(prior);
            m_windowModeBeforeFullscreen.reset();
            presentation = PlayPresentation::Maximized;
        }
    }
    const bool wasFocused = FocusedPlay();
    m_playPresentation = presentation;
    if (FocusedPlay()) {
        m_editor.m_activeWorkspace = Editor::EditorWorkspace::Game;
        if (!wasFocused) {
            ShowLevelViewport();
            m_viewportBody->removeChild(m_playSurface.get());
            m_playLayer->clearChildren();
            m_playLayer->add(m_playSurface);
            m_playLayer->add(m_playControls,prism::Slot{0.F,prism::Margin(6.F),prism::HAlign::Center,prism::VAlign::Top});
            m_playLayer->add(m_playMetrics,prism::Slot{0.F,prism::Margin(10.F),prism::HAlign::Right,prism::VAlign::Bottom});
            m_safeFrame->setVisible(false);
            m_playLayer->setVisible(true);
            m_playSurface->SetAspect(m_playAspect);
            m_host.App().setFocus(m_viewport.get());
        }
        m_playPresentationExit->setText(presentation==PlayPresentation::Fullscreen?"Exit Fullscreen":"Exit Maximized");
        m_playRevealUntil=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    } else if (wasFocused) {
        m_playLayer->clearChildren();
        m_playLayer->setVisible(false);
        m_playSurface->SetAspect(PlayAspect::Fill);
        m_viewportBody->add(m_playSurface,prism::Slot{1.F});
        m_safeFrame->setVisible(true);
        m_host.App().setFocus(m_viewport.get());
    }
    m_host.App().invalidateLayout();
}

void EditorShell::SyncPlayPresentation() {
    const auto state=m_editor.GetPlayModeState();
    if (state==EditorPlayModeState::Edit) {
        if (FocusedPlay()) SetPlayPresentation(PlayPresentation::Embedded);
        m_playPresentationSession=false;
        return;
    }
    if (!m_playPresentationSession) {
        const auto requested=ResolvePlayPresentation(m_editor.m_extendedPreferences.playWindowMode,
                                                     m_host.App().platform().singleSurface());
        SetPlayPresentation(requested);
        m_playPresentationSession=true;
    }
    if (!FocusedPlay()) return;
    const auto now=std::chrono::steady_clock::now();
    const bool mobile=m_host.App().platform().singleSurface();
    const auto pointer=m_host.App().mousePos();
    const bool top=mobile || pointer.y<36.F || (m_playControls->visible() && m_playControls->rect().contains(pointer));
    const bool windowFocused=m_editor.GetActiveServices().GetWindowManager().IsFocused();
    const bool popup=m_host.App().windowHasBlockingPopup(EditorHost::kMainWindow);
    m_playControls->setVisible(popup || ShowPlayControls(windowFocused,!mobile && m_editor.IsGameMouseCaptured(),
        state==EditorPlayModeState::Paused,top,now<m_playRevealUntil));
    m_playPresentationPause->setText(state==EditorPlayModeState::Paused?"Resume":"Pause");
    m_playMetrics->setVisible(m_playShowFps);
    if (now-m_playMetricsAt >= std::chrono::milliseconds(250)) {
        m_playMetricsAt=now;
        if (const auto* engine=dynamic_cast<const Core::EngineCore*>(m_editor.m_simulationControl))
            m_playMetrics->setText(std::to_string(static_cast<int>(std::round(engine->GetFrameStats().fps)))+" FPS");
        if (m_lastView.usedWidth>0 && m_lastView.usedHeight>0)
            m_playSize->setText(std::to_string(static_cast<int>(m_lastView.usedWidth))+" × "+
                                std::to_string(static_cast<int>(m_lastView.usedHeight)));
    }
}

void EditorShell::RefreshToolbar() {
    const EditorPlayModeState play = m_editor.GetPlayModeState();
    if (m_levelBlueprintMenuButton) m_levelBlueprintMenuButton->setEnabled(play == EditorPlayModeState::Edit);
    if (m_levelBlueprintTabs) m_levelBlueprintTabs->setEnabled(play == EditorPlayModeState::Edit);
    if (play == EditorPlayModeState::Edit && m_levelBlueprintRoot != m_editor.GetDocumentSceneRoot()) {
        m_levelBlueprintRoot = m_editor.GetDocumentSceneRoot();
        m_openLevelBlueprints.clear();
        m_levelBlueprint.Close();
        ShowLevelViewport();
    }
    if (m_centerPages && m_centerPages->activeIndex() == 1) {
        if (play != EditorPlayModeState::Edit) {
            ShowLevelViewport();
        } else {
            m_levelBlueprint.Refresh();
            if (!m_levelBlueprint.IsOpen()) ShowLevelViewport();
        }
    }
    if (m_playButton) m_playButton->setEnabled(play != EditorPlayModeState::Playing);
    if (m_pauseButton) m_pauseButton->setEnabled(play == EditorPlayModeState::Playing);
    if (m_stepButton) m_stepButton->setEnabled(play == EditorPlayModeState::Paused);
    if (m_stopButton) m_stopButton->setEnabled(play != EditorPlayModeState::Edit);
    if (m_restartButton) m_restartButton->setEnabled(play != EditorPlayModeState::Edit);
    m_viewToolbar.Refresh();
    if (m_viewportNameTab) {
        m_viewportNameTab->setDirty(m_editor.m_sceneDirty);
    }
    if (m_sceneCommand) {
        const auto name = m_editor.GetActiveScenePath().stem().generic_u8string();
        m_sceneCommand->setText(name.empty() ? "Untitled" : std::string(name.begin(), name.end()));
    }
    if (m_statusLabel) {
        const char* const state = play == EditorPlayModeState::Edit      ? "Editing"
                                  : play == EditorPlayModeState::Playing ? "Playing"
                                                                            : "Paused";
        std::string text = m_editor.m_sceneDirty ? "unsaved" : "saved";
        text += " | " + std::to_string(m_editor.m_selectedEntities.size()) + " selected | ";
        text += state;
        if (const auto loading = m_editor.GetHeavyMeshLoadingStatus(); !loading.empty()) {
            text = std::string(loading) + " | " + text;
        }
        const Core::Version version = Core::EngineCore::GetEngineVersion();
        const std::string versionTag = std::to_string(version.major) + "." + std::to_string(version.minor) + "." +
                                       std::to_string(version.patch) + "." + std::to_string(version.build);
        if (!m_host.App().platform().singleSurface()) {
            text += "    AE Editor " + versionTag;
        } else {
            text += " | v" + versionTag;
        }
        if (m_statusLabel->text() != text) {
            m_statusLabel->setText(text);
        }
    }
    if (m_rendererProfileButton) {
        const Render::RendererProfileResolution res = m_editor.GetRendererProfileResolution();
        std::string label(Platform::GetRendererProfileDisplayName(res.effective));
        if (res.fallbackApplied) {
            label += " (Fallback)";
        }
        if (m_rendererProfileButton->text() != label) {
            m_rendererProfileButton->setText(label);
            if (res.fallbackApplied) {
                m_rendererProfileButton->setTooltip(
                    "Requested " + std::string(Platform::GetRendererProfileDisplayName(res.requested)) +
                    " -> Fallback: " + std::string(res.fallbackReason));
            } else {
                m_rendererProfileButton->setTooltip(
                    std::string(Platform::GetRendererProfileDescription(res.effective)));
            }
        }
    }
}

// ------------------------------------------------------------------------------------------ frame

void EditorShell::AppendCameraScreen(Editor& editor, const EditorDetails& details,
                                                CameraScreen* screen,
                                                std::vector<EditorHost::ViewImage>& views) {
    // A selected Camera3D's view in the viewport's corner, while the view itself stays the editor's
    // (not while the viewport already looks through that camera).
    if (screen == nullptr) {
        return;
    }
    const Scene::Entity selected = editor.GetSelectedEntity();
    const bool show = details.CameraScreenOpen() && editor.m_viewports.cameraPreview && editor.m_selectedEntities.size() == 1U &&
                      Scene::IsDocumentCameraEntity(editor.m_services->GetEntityManager(), selected) &&
                      editor.GetPreviewCamera() != selected;
    if (screen->visible() != show) {
        screen->setVisible(show);
    }
    if (!show) {
        return;
    }
    screen->setTitle("Camera3D: " + editor.GetEntityDisplayLabel(selected));
    const prism::Rect rect = screen->viewRect();
    if (rect.w < 8.0F || rect.h < 8.0F) {
        return;
    }
    static Editor::ViewportOverlayState state{};
    state.hostDrawsGizmos = false;
    state.gameWorkspaceActive = false;
    state.studioView = false;
    state.entityAuthoringView = editor.IsEntityDocumentActive();
    state.input = EditorViewportInput{};
    const float dpiScale = PixelsPerUnit(prism::Application::get().platform().dpiScale());
    Math::Vector2 used{0.0F, 0.0F};
    const std::uint64_t texture = editor.m_viewports.cameraPreview(
        EditorHost::PreviewSize(rect, dpiScale), used, state);
    if (texture != 0U && used.x > 0.0F && used.y > 0.0F) {
        EditorHost::ViewImage view{};
        view.rect = prism::Rect{std::floor(rect.x), std::floor(rect.y), rect.w, rect.h};
        view.texture = static_cast<std::uint32_t>(texture);
        view.usedWidth = used.x;
        view.usedHeight = used.y;
        view.textureWidth = used.x;
        view.textureHeight = used.y;
        views.push_back(view);
    }
}

void EditorShell::Frame() {
    if (!m_host.IsReady()) {
        return;
    }
    SyncPlayPresentation();
    m_host.SetMainWindowResizeSuppressed(FocusedPlay() || m_editor.GetActiveServices().GetWindowManager().IsFullscreen());
    const bool profilerShown = IsDockPanelShown(3) &&
                               !m_host.HasOpaqueFullPage() && !m_startupCovered;
    m_displayTiming.Poll(m_viewToolbar.Measuring());
    m_host.BeginGpuTimer(profilerShown, m_viewToolbar.Measuring());
    if (m_safeFrame) {
        const std::array<float, 4> area = m_editor.SafeAreaInsets();
        if (area != m_safeArea) {
            m_safeArea = area;
            // Keep the 3D viewport and panels edge-to-edge across camera punch-holes, and add only minimal left/right
            // clearance to the top title bar row if a cutout overlaps it. The soft keyboard (area[3]) does not move the
            // window: see UpdateTypingStrip.
            if (m_titleBarRow) {
                const float leftCutout = std::clamp(area[0], 0.0F, 26.0F);
                const float rightCutout = std::clamp(area[2], 0.0F, 26.0F);
                m_titleBarRow->setPadding(prism::Margin(leftCutout, 0.0F, rightCutout, 0.0F));
            }
        }
    }
    UpdateTypingStrip(m_safeArea[3]);
    // The editor's own work per frame (UI, views, panels), logged every five seconds: what a slow
    // machine pays for the editor itself, apart from waiting on the display.
    const auto frameStart = std::chrono::steady_clock::now();
    struct FrameTimer final {
        EditorShell& shell;
        std::chrono::steady_clock::time_point start;
        ~FrameTimer() {
            const auto end = std::chrono::steady_clock::now();
            shell.m_frameWorkSeconds += std::chrono::duration<double>(end - start).count();
            ++shell.m_frameCount;
            if (shell.m_frameReportAt == std::chrono::steady_clock::time_point{}) {
                shell.m_frameReportAt = end;
            }
            if (end - shell.m_frameReportAt >= std::chrono::seconds(5) && shell.m_frameCount > 0U) {
                const double seconds = std::chrono::duration<double>(end - shell.m_frameReportAt).count();
                AE_INFO("Editor: {:.1f} frames/s, {:.2f} ms of editor work per frame", static_cast<double>(shell.m_frameCount) / seconds,
                         shell.m_frameWorkSeconds * 1000.0 / static_cast<double>(shell.m_frameCount));
                shell.m_frameReportAt = end;
                shell.m_frameWorkSeconds = 0.0;
                shell.m_frameCount = 0U;
            }
        }
    } frameTimer{*this, frameStart};
    const bool importingDuringStartup = m_startupCovered && m_editor.m_startupStep < 2;
    if (!m_host.HasOpaqueFullPage() && !importingDuringStartup) {
        if (!FocusedPlay()) {
            RefreshOutliner();
            RefreshDetails();
            RefreshToolbar();
        }
        // Rebuilding hidden asset tiles can read GPU thumbnail textures back to the UI thread.
        // Keep file watching/imports independent; the visible browser catches up on reveal.
        if (IsDockPanelShown(0)) {
            m_assetTable.Refresh();
        }
        m_dockPanels.Refresh(IsDockPanelShown(1), IsDockPanelShown(2), IsDockPanelShown(3), m_host.GpuFrameMs());
    }
    // The Entity Editor's window follows the entity session; its panels read the entity's document.
    m_entityEditor.Sync();
    m_montageEditor.Sync();
    m_vfxEditor.Sync();
    m_retargetEditor.Sync();
    m_animationLibraryEditor.Sync();
    for (const auto& pluginWindows : EditorAssetTypes().WindowHosts()) {
        pluginWindows->Sync(m_editor, m_host);
    }
    {
        const Editor::EntityDocumentScope scope(m_editor);
        m_entityEditor.Refresh();
    }
    const auto editorLoad = m_editor.GetLoadingState();
    if (m_loadingScreen) {
        const auto& loading = editorLoad;
        if (loading.startup && m_projectName.empty() && m_editor.m_projectFileSnapshotInitialized) {
            // The project's folder: the one that holds its content folder.
            std::error_code error;
            std::filesystem::path content = std::filesystem::absolute(m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot, error);
            if (content.filename().empty()) {
                content = content.parent_path();
            }
            m_projectName = content.parent_path().filename().string();
        }
        m_loadingScreen->Sync(loading, m_projectName);
        m_startupCovered = loading.startup;
    }
    // The level view starts gently: nothing while the loading screen covers it, then a frame now
    // and then, more often each second, until it draws every frame (about three seconds), so the
    // device is not hit with the full scene the moment the editor appears.
    bool renderView = !m_startupCovered;
    // While the Entity Editor's own window has focus its view is the one being looked at: the level
    // view keeps its last frame instead of drawing the whole scene again behind it.
    const bool entityEditorFocused = m_entityEditor.WindowId() != 0 && m_host.IsWindowFocused(m_entityEditor.WindowId());
    if (renderView) {
        const auto now = std::chrono::steady_clock::now();
        if (m_viewWarmBegan == std::chrono::steady_clock::time_point{}) {
            m_viewWarmBegan = now;
        }
        const double warm = std::chrono::duration<double>(now - m_viewWarmBegan).count();
        const int every = warm < 1.0 ? 4 : warm < 2.0 ? 3 : warm < 3.0 ? 2 : 1;
        renderView = m_lastView.texture == 0U || (++m_viewWarmFrame % every) == 0;
        // "Loading render" over the view: until the warm-up is through and the renderer has
        // nothing left to load or send to the GPU (it sends a few meshes a frame), with the names
        // of the meshes it is drawing now.
        Render::IRenderer3D& renderer = m_editor.m_services->GetRenderer3D();
        if (!m_uploadBudgetSet) {
            renderer.SetMeshUploadBudget(2U);
            m_uploadBudgetSet = true;
        }
        // Resolve asset names and format progress only during warm-up.
        // The final call still hides the overlay when loading completes.
        if (!m_renderLoadDone || warm < 0.05) {
            const auto frame = renderer.GetLastFrameCounters();
            const std::size_t loading = frame.pendingAssetLoads + frame.primitiveMaterialPending + frame.meshUploadsDeferred;
            if (warm < 0.05) {
                m_renderLoadPeak = 0U;
                m_renderLoadDone = false;
                m_renderLoadNames.clear();
            }
            // Names of the meshes just drawn for the first time (an imported part reads as its part name).
            for (const Asset::AssetGuid guid : frame.uploadedMeshes) {
                if (guid == Asset::AssetGuid{}) {
                    continue;
                }
                std::string name = m_editor.m_services->GetAssetDatabase().Resolve(guid).stem().string();
                if (const std::size_t part = name.find(".part-"); part != std::string::npos) {
                    name = name.substr(part + 6U);
                }
                if (!name.empty() && (m_renderLoadNames.empty() || m_renderLoadNames.front() != name)) {
                    m_renderLoadNames.insert(m_renderLoadNames.begin(), name);
                    if (m_renderLoadNames.size() > 2U) {
                        m_renderLoadNames.resize(2U);
                    }
                }
            }
            m_renderLoadPeak = std::max(m_renderLoadPeak, loading);
            if (!m_renderLoadDone && warm >= 3.0 && loading == 0U) {
                m_renderLoadDone = true;
            }
            if (m_loadingScreen && m_viewport) {
                const float warmPart = static_cast<float>(std::min(warm / 3.0, 1.0));
                const float assetPart = m_renderLoadPeak > 0U
                                            ? static_cast<float>(m_renderLoadPeak - std::min(loading, m_renderLoadPeak)) / static_cast<float>(m_renderLoadPeak)
                                            : 1.0F;
                const std::string text = loading > 0U ? "Loading render (" + std::to_string(loading) + " left)" : "Loading render";
                std::string detail;
                for (const std::string& name : m_renderLoadNames) {
                    detail += (detail.empty() ? "Rendering " : ", ") + name;
                }
                m_loadingScreen->SyncRender(!m_renderLoadDone && m_viewport->visible(), m_viewport->rect(), text, detail,
                                               std::min(warmPart, assetPart));
            }
        }
    }
    if (m_loadingScreen && !m_startupCovered) {
        m_loadingScreen->Sync(editorLoad, m_projectName);
    }
    m_host.BeginFrame();
    if (!LevelPanels().empty()) SyncLevelPanels();

    const bool occludedByFullPage = m_host.HasOpaqueFullPage();
    bool renderedAuthoringView = false;
    auto& views = m_frameViews;
    views.clear();
    if (occludedByFullPage || (entityEditorFocused && m_lastView.texture != 0U)) {
        renderView = false;
    }
    if (!occludedByFullPage && !renderView && !m_startupCovered && m_viewport && m_viewport->visible() && m_lastView.texture != 0U) {
        views.push_back(m_lastView); // the last frame again, between warm-up frames
    } else if (!occludedByFullPage && renderView && m_viewport && m_viewport->visible() && m_editor.m_viewports.level) {
        const prism::Rect rect = m_viewport->rect();
        if (rect.w >= 1.0F && rect.h >= 1.0F) {
            Editor::ViewportOverlayState& state = m_editor.m_viewportOverlayState;
            state.materialColorPreview = m_editor.m_materialColorPreview;
            state.gameWorkspaceActive = m_editor.m_activeWorkspace == Editor::EditorWorkspace::Game;
            state.studioView = false;
            state.entityAuthoringView = false;
            state.bones.clear();
            state.colliderLines.clear();
            state.playColliderLines.clear();
            state.playTrajectoryVisible=!FocusedPlay() || m_playShowTrajectory;
            state.playCollisionVisible=FocusedPlay() && m_playShowCollision;
            if (state.playCollisionVisible) {
                const bool previous=state.collisionShapesVisible;
                state.collisionShapesVisible=true;
                m_editor.BuildColliderOverlay(state.playColliderLines);
                state.collisionShapesVisible=previous;
            }
            if (!state.gameWorkspaceActive) {
                m_editor.BuildSkeletonOverlay(state.bones);
                m_editor.BuildColliderOverlay(state.colliderLines);
            }
            state.pointerOverOverlay = false;
            state.hostDrawsGizmos = true;
            if (m_gizmos) {
                const std::array<float, 2> orbit = m_gizmos->TakeOrbitRequest();
                state.orbitRequestX = orbit[0];
                state.orbitRequestY = orbit[1];
                m_gizmos->ApplyTouchControllerToState(state);
            }
            const prism::Rect shown{std::floor(rect.x), std::floor(rect.y), std::floor(rect.w), std::floor(rect.h)};
            state.input = m_host.CaptureViewInput(shown);
            const float dpiScale = PixelsPerUnit(state.input.dpiScale);
            const Math::Vector2 displayExtent{shown.w * dpiScale, shown.h * dpiScale};
            const bool authoring = !state.gameWorkspaceActive &&
                                   m_editor.GetPlayModeState() == EditorPlayModeState::Edit;
            const auto profile = m_editor.GetRendererProfileResolution().effective;
            state.levelAuthoring = authoring;
            state.reusedPreview = false;
            float motionScale = 1.0F;
            if (kViewportHostIsAndroid && authoring && state.adaptivePreview && m_renderLoadDone) {
                motionScale = m_motionScale.Update(frameStart, state.cameraMoved, m_displayTiming.RefreshHz(), profile);
            } else {
                m_motionScale = {};
            }
            state.cameraMoved = false;
            const float idleScale = ResolveViewportRenderScale(profile,
                authoring && state.trialLowerPreviewResolution, displayExtent, dpiScale,
                kViewportHostIsAndroid && authoring);
            const float renderScale = FocusedPlay()
                ? std::min(ResolveMotionScale(idleScale, motionScale, dpiScale), m_playResolutionScale)
                : ResolveMotionScale(idleScale, motionScale, dpiScale);
            state.reducedPreview = renderScale < idleScale;
            state.levelHostPixelOrigin = state.input.imageOrigin;
            state.levelHostPixelExtent = displayExtent;
            const ViewportResizePlan resizePlan = PlanViewportResize(ViewportResizeInput{
                shown.w, shown.h, dpiScale * renderScale, m_lastView.usedWidth, m_lastView.usedHeight});
            MapViewportInputToRenderTarget(state.input, displayExtent, resizePlan, renderScale);
            const float renderW = resizePlan.renderWidth;
            const float renderH = resizePlan.renderHeight;
            Math::Vector2 used{0.0F, 0.0F};
            const auto levelStart = std::chrono::steady_clock::now();
            const std::uint64_t texture =
                m_editor.m_viewports.level(Math::Vector2{renderW, renderH}, used, state);
            m_host.ApplyViewCursor(state.input);
            state.orbitRequestX = 0.0F;
            state.orbitRequestY = 0.0F;
            if (m_gizmos) {
                m_gizmos->Sync();
            }
            if (texture != 0U && used.x > 0.0F && used.y > 0.0F) {
                EditorHost::ViewImage view{};
                view.rect = shown;
                view.texture = static_cast<std::uint32_t>(texture);
                view.usedWidth = used.x;
                view.usedHeight = used.y;
                view.textureWidth = used.x;
                view.textureHeight = used.y;
                views.push_back(view);
                m_lastView = view;
                renderedAuthoringView = authoring;
                if (authoring && m_viewToolbar.Measuring()) {
                    const double cpuMs = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - levelStart).count();
                    m_viewToolbar.RecordLevelWork(used, cpuMs, m_host.GpuFrameMs(), m_displayTiming);
                }
            } else {
                // Failed resize/render can retire the old texture. Do not replay its GL
                // name on the next warm-up frame or while another editor has focus.
                m_lastView = {};
            }
        }
    }
    m_viewToolbar.ObserveLevelFrame(frameStart, renderedAuthoringView, m_renderLoadDone);
    if (!occludedByFullPage) {
        if (!FocusedPlay()) AppendCameraScreen(m_editor, m_details2, m_cameraScreen.get(), views);
        m_host.Render(views);
    }
    m_host.EndGpuTimer();
    {
        const Editor::EntityDocumentScope scope(m_editor);
        m_entityEditor.Render();
    }
    m_montageEditor.Render();
    m_vfxEditor.Render();
    m_retargetEditor.Render();
    m_animationLibraryEditor.Render();
    for (const auto& pluginWindows : EditorAssetTypes().WindowHosts()) {
        pluginWindows->Render(m_editor, m_host);
    }
    m_fileDialog.Frame();
    m_entityClassWindow.Frame();
    m_preferencesWindow.Frame();
    m_projectSettingsWindow.Frame();
    m_shortcutsWindow.Frame();
    m_inputMapWindow.Frame();
    m_captureWindow.Frame();
    m_audioMixerWindow.Frame();
    m_pluginsWindow.Frame();
    m_packageGameWindow.Frame(m_materialGraphEditor, m_levelBlueprint);
    m_materialGraphEditor.Frame();
#if defined(__ANDROID__)
    m_editor.m_canWaitForEditorInput = m_renderLoadDone && !m_startupCovered && !editorLoad.busy &&
        !m_viewToolbar.Measuring() && !profilerShown && !m_editor.m_profilerCapture.IsActive() &&
        !m_editor.m_timeline.playing && !m_editor.IsViewportFlying() &&
        (!renderedAuthoringView || !m_editor.m_viewportOverlayState.cameraMoved) && !m_host.HasLiveInputOrPreview();
#endif
    if (m_editor.m_commandPalette.open) {
        m_editor.m_commandPalette.open = false;
        ShowCommandPalette();
    }
}

} // namespace AE::Editor
