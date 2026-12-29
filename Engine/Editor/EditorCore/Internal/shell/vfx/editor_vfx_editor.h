// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "editor_host.h"

#include "editor_icons.h"

#include "particle_system_asset.h"
#include "vfx_program.h"

#include "prism/Widget.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace prism {
class BlueprintGraph;
class Border;
class Button;
class ComboBox;
class EngineView;
class Label;
class TextBlock;
class Profiler;
class ScrollBox;
class TableView;
class TreeView;
} // namespace prism

namespace AE::Editor {

namespace Tests { struct EditorAccess; }

class Editor;
class DocumentTab;
class VfxTimelineWidget;

/// The VFX / Particle Graph Editor window (`.aefx`), opened in a secondary PRISM window:
///
///   [#1 logo] [title bar: File Edit Window Help | drag strip | - [] x]
///   [       ] [#2 the particle system's document tab                 ]
///   [ Save | Undo Redo | Compile | FixedSeed Grid Bounds | status    ]
///   [ Left: 3D Preview + Transport + Timeline / Emitters | Centre: Particle Graph / Emitter Stack + Compile Results | Right: Inspector / User Parameters ]
class EditorVfxEditor final {
public:
    EditorVfxEditor(Editor& editor, EditorHost& host);
    ~EditorVfxEditor();
    EditorVfxEditor(const EditorVfxEditor&) = delete;
    EditorVfxEditor& operator=(const EditorVfxEditor&) = delete;

    void Sync();
    void Render();
    [[nodiscard]] int WindowId() const noexcept { return m_window; }
    bool SaveScreenshot(const std::filesystem::path& path);

    [[nodiscard]] std::uint32_t SelectedModuleId() const noexcept { return m_selectedModuleId; }
    void SelectModuleId(std::uint32_t moduleId);

    [[nodiscard]] prism::BlueprintGraph* GraphWidget() noexcept { return m_graph.get(); }

private:
    void CollectPreviewViews(std::vector<EditorHost::ViewImage>& views);
    friend struct Tests::EditorAccess;
    [[nodiscard]] prism::Ref<prism::Widget> Build();
    [[nodiscard]] prism::Ref<prism::Widget> BuildTitleBar();
    [[nodiscard]] prism::Ref<prism::Widget> BuildToolbar();
    [[nodiscard]] prism::Ref<prism::Widget> BuildLeftColumn();
    [[nodiscard]] prism::Ref<prism::Widget> BuildCentreColumn();
    [[nodiscard]] prism::Ref<prism::Widget> BuildRightColumn();

    void RequestClose();
    void Refresh();
    void RebuildEmittersList();
    void RebuildSystemOverview();
    void RebuildStackList();
    void RebuildParametersList();
    void RebuildGraphFromAsset();
    void RefreshGraphAssetBodies();
    void SyncGraphToAsset();
    void RebuildInspector();
    void RebuildCompileTable();
    void ShowAddEmitterMenu(prism::Rect anchor);

    Editor& m_editor;
    EditorHost& m_host;
    EditorIcons m_icons;
    int m_window = 0;
    std::filesystem::path m_openPath;
    bool m_closeAsked = false;
    std::chrono::steady_clock::time_point m_lastTick{};

    std::shared_ptr<DocumentTab> m_tab;
    std::shared_ptr<prism::Button> m_playButton;
    std::shared_ptr<prism::Button> m_stopButton;
    std::shared_ptr<prism::Button> m_loopButton;
    std::shared_ptr<prism::Button> m_seedButton;
    std::shared_ptr<prism::Button> m_gridButton;
    std::shared_ptr<prism::Button> m_boundsButton;
    // Hide the direct splitter panes so Focus releases their allocated space.
    std::shared_ptr<prism::Widget> m_leftColumn;
    std::shared_ptr<prism::Widget> m_rightColumn;
    std::shared_ptr<prism::Widget> m_lowerSplit;
    void SetGraphFocus(bool on);
    void SetPreviewFocus(bool on);
    void SetStackView(bool stack);
    void SetDiagnosticsOpen(bool open);
    std::shared_ptr<prism::Widget> m_centreColumn, m_emitterWorkspace, m_graphPane, m_stackPane,
        m_diagnosticsBody, m_statsCard, m_emittersPane, m_overviewPane;
    std::shared_ptr<prism::Button> m_graphTab, m_stackTab, m_graphFocusButton, m_previewFocusButton,
        m_inspectorToggle, m_emittersTab, m_overviewTab;
    bool m_graphFocused=false, m_previewFocused=false, m_inspectorHidden=false, m_diagnosticsOpen=false;
    bool m_stackView=false;
    std::shared_ptr<prism::ComboBox> m_speedCombo;
    std::shared_ptr<prism::Border> m_previewStatePill;
    std::shared_ptr<prism::Label> m_previewStateBadge;
    std::shared_ptr<prism::Label> m_timecodeLabel;
    std::shared_ptr<prism::Label> m_compileSummaryLabel;
    std::shared_ptr<prism::Label> m_lowerPanelTitle;
    std::shared_ptr<prism::TextBlock> m_particleDetailsLabel;
    std::shared_ptr<prism::Profiler> m_vfxProfiler;
    std::vector<std::shared_ptr<prism::Label>> m_vfxProfileMetrics;
    std::shared_ptr<prism::TableView> m_vfxProfilerTable;
    std::shared_ptr<prism::Label> m_status;

    std::shared_ptr<prism::ScrollBox> m_emittersScroll;
    std::shared_ptr<prism::TreeView> m_hierarchyTree;
    std::unordered_map<int, std::pair<std::size_t, std::uint32_t>> m_hierarchyModuleSelection;
    std::shared_ptr<prism::ScrollBox> m_stackScroll;
    std::shared_ptr<prism::Button> m_addEmitterButton;
    std::shared_ptr<prism::ScrollBox> m_parametersScroll;

    std::shared_ptr<prism::EngineView> m_viewport;
    std::shared_ptr<prism::Label> m_statsOverlayLabel;
    std::shared_ptr<prism::BlueprintGraph> m_graph;
    std::shared_ptr<VfxTimelineWidget> m_timeline;
    std::shared_ptr<prism::TableView> m_compileTable;
    std::shared_ptr<prism::TableView> m_attributeTable;
    std::shared_ptr<prism::Button> m_diagnosticsViewButton;
    std::shared_ptr<prism::Button> m_attributesViewButton;
    std::shared_ptr<prism::Button> m_profilerViewButton;
    bool m_showAttributeSpreadsheet = false;
    bool m_showProfiler = false;
    std::uint64_t m_lastProfilerFrameSerial = 0U;
    std::optional<std::uint32_t> m_selectedParticleId;
    bool m_syncingParticleSelection = false;
    std::size_t m_particleSelectionEmitter = static_cast<std::size_t>(-1);
    std::shared_ptr<prism::ScrollBox> m_inspectorScroll;

    std::uint32_t m_selectedModuleId = 0U;
    bool m_syncingGraph = false;

    Asset::ParticleSystemAsset m_shownSystem;
    std::size_t m_shownEmitterIndex = 0U;
    std::optional<std::size_t> m_shownSoloEmitter;
    std::uint32_t m_shownModuleId = 0U;
    std::size_t m_shownCompileCount = static_cast<std::size_t>(-1);
    std::uint8_t m_shownPreviewState = 0xFFU;
    bool m_shownPlaying = false;
    bool m_shownPlayingInit = false;
    bool m_shownValid = false;
};

} // namespace AE::Editor
