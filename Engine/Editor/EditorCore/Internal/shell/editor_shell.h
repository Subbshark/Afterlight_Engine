// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <optional>
#include <string_view>

#include "editor_chrome.h"
#include "editor_asset_table.h"
#include "editor_details.h"
#include "editor_dock_panels.h"
#include "editor_entity_editor.h"
#include "editor_entity_class_window.h"
#include "editor_montage_editor.h"
#include "editor_material_graph_editor.h"
#include "vfx/editor_vfx_editor.h"
#include "editor_retarget_editor.h"
#include "editor_animation_library_editor.h"
#include "editor_file_dialog.h"
#include "editor_host.h"
#include "editor_icons.h"
#include "editor_loading_screen.h"
#include "editor_settings_window.h"
#include "editor_shortcuts_window.h"
#include "editor_input_map_window.h"
#include "editor_tools_windows.h"
#include "editor_plugins_window.h"
#include "editor_package_game_window.h"
#include "editor_view_toolbar.h"
#include "editor_viewport_resize.h"
#include "editor_play_presentation.h"
#include "application_window_settings.h"
#include "editor_display_timing.h"
#include "editor_viewport_gizmos.h"
#include "editor_tooling_services.h"

#include "entity.h"
#include "scene_object_type.h"

#include "prism/Frames.h"
#include "prism/Menu.h"
#include "prism/TextInput.h"
#include "prism/Widget.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <chrono>
#include <memory>
#include <set>
#include <string>
#include <vector>

struct GLFWwindow;

namespace prism {
class Border;
class Button;
class DockSpace;
class EngineView;
class Label;
class PropertyGrid;
class Segmented;
class TabView;
class TextInput;
class TreeView;
class StackSwitcher;
class ComboBox;
class Widget;
} // namespace prism

namespace AE::Editor {

class Editor;
class OutlinerPage;
class PlayAspectFrame;

/// The Level Editor built with PRISM (the layout of the editor design sheet):
///
///   title bar (logo tab, drag strip, minimize / maximize / close)
///   sub row 1: open folder, save, selection mode, blueprint (beta) | play / pause / stop
///   [ Outliner          | Viewport tab, sub row 2 (gizmo / view settings), viewport | Details   ]
///   [ + / filter / search| dock area (Asset Table, Output Log, ...)               | search    ]
///   dock bar
///
/// It is a thin view over Editor: every action goes through the same Editor entry points
/// the previous shell used, and the panels re-read editor state each frame.
class EditorShell final {
public:
    explicit EditorShell(Editor& editor);
    ~EditorShell();
    EditorShell(const EditorShell&) = delete;
    EditorShell& operator=(const EditorShell&) = delete;

    [[nodiscard]] bool Initialize(GLFWwindow* window, const std::filesystem::path& assetDir);
    void Shutdown();
    [[nodiscard]] bool IsReady() const noexcept { return m_host.IsReady(); }

    /// One editor frame: input -> layout -> viewport render -> UI render -> composite.
    void Frame();

    bool SaveScreenshot(const std::filesystem::path& path) { return m_host.SaveScreenshot(path); }
    /// Saves the Entity Editor window's frame (false while no entity is open).
    bool SaveEntityEditorScreenshot(const std::filesystem::path& path);
    bool SaveMaterialGraphScreenshot(const std::filesystem::path& path);
    bool SaveVfxEditorScreenshot(const std::filesystem::path& path);

private:
    [[nodiscard]] prism::Ref<prism::Widget> BuildLayout();
    [[nodiscard]] prism::Ref<prism::Widget> BuildTitleBar();
    [[nodiscard]] std::vector<prism::MenuItem> CommandItems(std::initializer_list<const char*> ids);
    [[nodiscard]] bool DispatchShortcut(prism::Key key, std::uint8_t mods);
    [[nodiscard]] prism::Ref<prism::Widget> BuildToolbarRow();
    void BuildPlayPresentation(prism::Overlay& root);
    void SyncPlayPresentation();
    void SetPlayPresentation(PlayPresentation presentation);
    void ShowPlayModeMenu();
    void ShowPlayDebugMenu();
    void ShowPlayDisplayMenu();
    [[nodiscard]] bool FocusedPlay() const noexcept { return m_playPresentation != PlayPresentation::Embedded; }
    [[nodiscard]] prism::Ref<prism::Widget> BuildOutliner();
    [[nodiscard]] prism::Ref<prism::Widget> BuildViewport();
    [[nodiscard]] prism::Ref<prism::Widget> BuildLevelBlueprintPage();
    void ShowLevelBlueprint(std::size_t slot);
    void ShowLevelBlueprintMenu();
    void PromptLevelBlueprint(std::optional<std::size_t> rename = std::nullopt);
    void RefreshLevelBlueprintTabs();
    void ShowLevelViewport();
    [[nodiscard]] prism::Ref<prism::Widget> BuildDetails();
    [[nodiscard]] prism::Ref<prism::Widget> BuildDock();
    [[nodiscard]] prism::Ref<prism::Widget> BuildDockBar();
    void ShowDockPanel(int index);
    void SyncLevelPanels();
    enum class PanelPlacement { Tab, Beside, Below, Floating };
    void MoveDockPanel(int index, prism::TabView* target, PanelPlacement placement);
    [[nodiscard]] static prism::TabView* PanelHostFor(prism::Widget* page);
    [[nodiscard]] prism::TabView* DockPanelHost(int index) const;
    [[nodiscard]] bool IsDockPanelShown(int index) const;
    void SetBottomDockVisible(bool visible);
    void UpdateDockState();
    /// Shows a side column only while it holds a panel (a panel can be docked elsewhere) and the
    /// Window menu has not hidden it.
    void UpdateDockColumns();
    void RefreshExperimentalSidebar();
    /// Puts the Outliner and Details back in their own columns and closes split / floating areas.
    void ResetPanelLayout();
    /// Window > Layout: 0 Default, 1 Details under Outliner, 2 Details beside Outliner, 3 Wide Viewport.
    void ApplyLayoutPreset(int preset);

public:
    /// Renders the selected camera's Screen of `details` (when it is shown) and adds it to `views`.
    static void AppendCameraScreen(Editor& editor, const EditorDetails& details, CameraScreen* screen,
                                      std::vector<EditorHost::ViewImage>& views);
    /// Places content dropped on the Outliner (entity assets, models) under the row at `at`.
    bool DropContentOnOutliner(const std::string& relativePath, prism::Vec2 at);
    /// Places content dropped on the level viewport at the scene point under `at` (the surface
    /// there, else the ground plane), through the same calls as the Outliner drop.
    bool DropContentOnViewport(const std::string& relativePath, prism::Vec2 at);
    [[nodiscard]] bool CanPlaceShape(Scene::Objects::SceneObjectKind kind) const;
    bool DropShapeOnViewport(Scene::Objects::SceneObjectKind kind, prism::Vec2 at);
    /// While content is dragged over the viewport: shows where it would land, or clears the marker.
    void PreviewViewportDrop(std::optional<prism::Vec2> at);
    /// True when `relativePath` is something a drop can place (entity asset, prefab, model, clip).
    [[nodiscard]] bool CanPlaceDroppedContent(const std::string& relativePath) const;

private:
    /// The shared half of both drops: places `relativePath` under `parent`, reporting why when it
    /// could not. `surface` names the panel for the "cannot place this kind of file" message.
    bool PlaceDroppedContent(const std::string& relativePath, Scene::Entity parent, std::string_view surface);

    void ShowAddMenu(Scene::Entity explicitParent = Scene::kInvalidEntity,
                     std::optional<prism::Rect> anchor = std::nullopt);
    void ShowShapesPalette();
    void ReturnToHub();
    /// The command palette (Ctrl+Shift+P): every command, searchable, the recent ones first.
    void ShowCommandPalette();
    void RefreshOutliner();
    void RefreshSearchResults();
    void RefreshDetails();
    void RefreshToolbar();
    [[nodiscard]] std::uint64_t OutlinerSignature();
    [[nodiscard]] int TreeIdFor(Scene::Entity entity);
    [[nodiscard]] std::vector<Scene::Entity> OutlinerRoots();
    [[nodiscard]] Scene::Entity EntityForTreeId(int id) const;

    Editor& m_editor;
    // Outlives the host's widget tree (declared first, destroyed last): the TabViews it wires call back into it.
    std::unique_ptr<prism::DockSpace> m_dockSpace;
    EditorHost m_host;

public:
    [[nodiscard]] bool IsAnyWindowFocused() const { return m_host.IsAnyWindowFocused(); }

private:
    // The Entity Editor's window (opened while an entity is open); shares the host.
    EditorEntityEditor m_entityEditor;
    // The file window every Load / Import opens.
    EditorFileDialog m_fileDialog;
    // "+ Add > Entity > Entity Class...": the window that picks a new entity's class.
    EditorEntityClassWindow m_entityClassWindow;
    EditorSettingsWindow m_preferencesWindow;
    EditorSettingsWindow m_projectSettingsWindow;
    EditorShortcutsWindow m_shortcutsWindow;
    EditorInputMapWindow m_inputMapWindow;
    EditorNetworkCaptureWindow m_captureWindow;
    EditorAudioMixerWindow m_audioMixerWindow;
    EditorPluginsWindow m_pluginsWindow;
    EditorPackageGameWindow m_packageGameWindow;
    // The Motion Montage Editor's window (opened while a montage is open).
    EditorMontageEditor m_montageEditor;
    EditorMaterialGraphEditor m_materialGraphEditor;
    EditorVfxEditor m_vfxEditor;
    EditorRetargetWindow m_retargetEditor;
    EditorAnimationLibraryWindow m_animationLibraryEditor;
    EditorAssetTable m_assetTable;
    EditorDetails m_details2;
    EditorDockPanels m_dockPanels;
    EditorIcons m_icons;
    EditorViewToolbar m_viewToolbar;
    EditorBlueprintPanel m_levelBlueprint;
    prism::Ref<EditorLoadingScreen> m_loadingScreen;
    std::string m_projectName;
    bool m_startupCovered = false;
    std::chrono::steady_clock::time_point m_viewWarmBegan{};
    int m_viewWarmFrame = 0;
    std::size_t m_renderLoadPeak = 0U;
    bool m_renderLoadDone = false;
    std::uint64_t m_outlinerSelection = 0U;
    double m_frameWorkSeconds = 0.0;
    std::size_t m_frameCount = 0U;
    std::chrono::steady_clock::time_point m_frameReportAt{};
    std::chrono::steady_clock::time_point m_outlinerCheckedAt{};
    bool m_uploadBudgetSet = false;
    std::vector<std::string> m_renderLoadNames;
    std::vector<EditorHost::ViewImage> m_frameViews;
    EditorHost::ViewImage m_lastView{};
    ViewportMotionScale m_motionScale;
    EditorDisplayTiming m_displayTiming;

    // Widgets the frame updates.
    std::shared_ptr<prism::Border> m_safeFrame;
    std::shared_ptr<prism::Box> m_titleBarRow;
    std::array<float, 4> m_safeArea{0.0F, 0.0F, 0.0F, 0.0F};
    /// The strip shown just above a soft keyboard when the field being typed in is under the keys: the window itself
    /// stays where it is (the dock is not pushed up), the strip edits that field.
    void BuildTypingStrip(prism::Overlay& root);
    void UpdateTypingStrip(float reportedKeyboard);
    void ReleaseTypingTarget();
    void CloseTypingStrip(bool commit);
    std::shared_ptr<prism::Border> m_typingStrip;
    std::shared_ptr<prism::TextInput> m_typingProxy;
    std::shared_ptr<prism::Label> m_typingLabel;
    std::weak_ptr<prism::TextInput> m_typingTarget;
    /// Where the simulated keyboard is drawn (--simulate-keyboard).
    std::shared_ptr<prism::Border> m_simulatedKeys;
    float m_keyboardHeight = 0.0F;
    std::shared_ptr<OutlinerPage> m_outlinerPage;
    std::shared_ptr<prism::TreeView> m_outliner;
    std::shared_ptr<prism::TextInput> m_outlinerSearch;
    std::shared_ptr<prism::Button> m_addButton;
    std::shared_ptr<prism::Button> m_placeObjectButton;
    std::shared_ptr<prism::EngineView> m_viewport;
    std::shared_ptr<PlayAspectFrame> m_playSurface;
    std::shared_ptr<prism::Box> m_viewportBody;
    std::shared_ptr<prism::Overlay> m_playLayer;
    std::shared_ptr<prism::Border> m_playControls;
    std::shared_ptr<prism::Button> m_playModeButton, m_playDebugButton, m_playDisplayButton;
    std::shared_ptr<prism::Button> m_playPresentationPause, m_playPresentationStop, m_playPresentationExit;
    std::shared_ptr<prism::Label> m_playMetrics, m_playSize;
    PlayPresentation m_playPresentation = PlayPresentation::Embedded;
    PlayPresentation m_returnFromFullscreen = PlayPresentation::Maximized;
    std::optional<Platform::WindowMode> m_windowModeBeforeFullscreen;
    bool m_playPresentationSession = false;
    bool m_playShowTrajectory = true, m_playShowCollision = false, m_playShowFps = false;
    PlayAspect m_playAspect = PlayAspect::Fill;
    float m_playResolutionScale = 1.F;
    std::chrono::steady_clock::time_point m_playRevealUntil{}, m_playMetricsAt{};
    std::shared_ptr<prism::StackSwitcher> m_centerPages;
    std::shared_ptr<prism::StackSwitcher> m_levelBlueprintPages;
    std::shared_ptr<EditorViewportGizmos> m_gizmos;
    std::shared_ptr<CameraScreen> m_cameraScreen;
    std::shared_ptr<prism::Button> m_playButton;
    std::shared_ptr<prism::Button> m_pauseButton;
    std::shared_ptr<prism::Button> m_stepButton;
    std::shared_ptr<prism::Button> m_stopButton;
    std::shared_ptr<prism::Button> m_restartButton;
    std::shared_ptr<prism::PropertyGrid> m_details;
    std::shared_ptr<prism::TextInput> m_detailsSearch;
    std::shared_ptr<prism::Label> m_detailsTitle;
    std::shared_ptr<prism::Label> m_statusLabel;
    std::shared_ptr<prism::Button> m_sceneCommand;
    std::shared_ptr<prism::Button> m_rendererProfileButton;
    std::shared_ptr<prism::Button> m_terrainBrushButton;
    EditorTerrainBrushSettings m_terrainBrushSettings{};
    bool m_terrainBrushEnabled = false;
    void ShowTerrainBrushMenu();
    std::shared_ptr<prism::Widget> m_dockArea;
    std::shared_ptr<prism::PanelFrame> m_viewportFrame;
    std::shared_ptr<prism::TabView> m_bottomTabs;
    std::array<std::shared_ptr<prism::Widget>, 5> m_dockPanelsByIndex;
    std::array<std::shared_ptr<prism::Button>, 5> m_dockButtons;
    int m_lastBottomPanel = 0;
    std::shared_ptr<DocumentTab> m_viewportNameTab;
    std::shared_ptr<prism::Button> m_levelBlueprintMenuButton;
    prism::Ref<DocumentTabStrip> m_levelBlueprintTabs;
    std::vector<std::size_t> m_openLevelBlueprints;
    std::optional<std::size_t> m_shownLevelBlueprint;
    Scene::Entity m_levelBlueprintRoot = Scene::kInvalidEntity;
    std::shared_ptr<prism::Widget> m_outlinerColumn;
    prism::Ref<prism::Splitter> m_sidebarColumn;
    std::shared_ptr<prism::Widget> m_detailsColumn;
    // The side dock areas; utility panels also have their own bottom dock area.
    std::shared_ptr<prism::TabView> m_outlinerTabs;
    std::shared_ptr<prism::TabView> m_shapesTabs;
    prism::Ref<prism::Widget> m_shapesPalette;
    std::shared_ptr<prism::TabView> m_detailsTabs;
    std::shared_ptr<prism::Widget> m_inspectorDockPage;

    // Outliner tree id <-> entity (TreeView ids are ints; 0 means "no id").
    std::vector<Scene::Entity> m_treeEntities;
    std::uint64_t m_outlinerSignature = 0;
    bool m_syncingSelection = false;

    // Details panel follows the selection.
    Scene::Entity m_detailsEntity = Scene::kInvalidEntity;
    std::string m_detailsFilter;

    /// The kinds placed last from the object menu, newest first.
    std::vector<int> m_recentKinds;

    bool m_dockVisible = true;
};

} // namespace AE::Editor
