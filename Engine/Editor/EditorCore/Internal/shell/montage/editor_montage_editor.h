// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "editor_host.h"

#include "editor_icons.h"

#include "motion_montage_asset.h"
#include "asset_guid.h"

#include "prism/Widget.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace prism {
class Button;
class ComboBox;
class EngineView;
class Label;
class ScrollBox;
class TableView;
class TabView;
class TextInput;
} // namespace prism

namespace AE::Editor {

class Editor;
class DocumentTab;
class MontageTimeline;

/// The Motion Montage Editor, the standard Motion Montage editor in a window of its own:
///
///   [#1 logo] [title bar: File Edit Window Help | drag strip | - [] x]
///   [       ] [#2 the montage's tab                                 ]
///   [ Save | Preview: <character> | > || [] Loop 1x | + Notify + State + Section + Curve + Track | status ]
///   [ preview of the character (the montage at the playhead) | Details (asset, montage, picked)  ]
///   [                                                         | Sections                         ]
///   [ timeline: ruler, Sections, Slot, Notifies, Curves       | Notifies & Curves | Asset Browser]
///
/// Everything it shows and does is Editor's montage session (OpenMontageEditor ...).
class EditorMontageEditor final {
public:
    EditorMontageEditor(Editor& editor, EditorHost& host);
    ~EditorMontageEditor();
    EditorMontageEditor(const EditorMontageEditor&) = delete;
    EditorMontageEditor& operator=(const EditorMontageEditor&) = delete;

    /// Opens the window while a montage is open, closes it when the session ends; advances the
    /// preview and refreshes the panels. Main context current, before BeginFrame.
    void Sync();
    /// Renders the preview and presents the window (after BeginFrame).
    void Render();
    [[nodiscard]] int WindowId() const noexcept { return m_window; }

    /// What the timeline has picked; Details edits it.
    struct Selection final {
        enum class Kind : std::uint8_t { None, Segment, Section, Notify, State, CurveKey };
        Kind kind = Kind::None;
        std::size_t index = 0U;
        std::size_t key = 0U;   ///< CurveKey: the key within curve `index`
        [[nodiscard]] bool operator==(const Selection&) const = default;
    };
    Selection selection;
    /// The curve the Curves track edits (its keys are shown and added to).
    std::size_t activeCurve = 0U;
    Editor& EditorRef() noexcept { return m_editor; }
    /// Adds one at the playhead with a name of its own, and picks it (Details edits it).
    enum class AddKind : std::uint8_t { Notify, State, Section, Curve, Track };
    void AddAtPlayhead(AddKind kind);
    /// A curve name not used yet: `base`, else "base 2", "base 3"...
    [[nodiscard]] static std::string UniqueCurveName(const Asset::MotionMontageAsset& montage, const std::string& base);
    /// Asks for a name in a small dialog of this window; `done` gets it.
    void AskName(const std::string& title, const std::string& initial, std::function<void(const std::string&)> done);
    /// Header-classified clips; .acast is shared by several non-clip formats.
    [[nodiscard]] const std::vector<std::filesystem::path>& ProjectClips() const noexcept { return m_catalogueClips; }
    [[nodiscard]] bool AcceptsClip(const std::filesystem::path& relative) const;
    /// Adds the clip at `absolute` to the slot track at `index` (past the end: last).
    void AddClip(const std::filesystem::path& absolute, std::size_t index);
    /// A clip's name (its file's stem), or "Missing clip".
    [[nodiscard]] std::string ClipName(Asset::AssetGuid clip) const;
    [[nodiscard]] std::filesystem::path ContentRoot() const;

private:
    void CollectPreviewViews(std::vector<EditorHost::ViewImage>& views);
    [[nodiscard]] prism::Ref<prism::Widget> Build();
    [[nodiscard]] prism::Ref<prism::Widget> BuildTitleBar();
    [[nodiscard]] prism::Ref<prism::Widget> BuildToolbar();
    void ShowPreviewMenu();
    void RequestClose();
    void Refresh();
    void RebuildDetails();
    void RebuildSections();
    void RebuildAssets();
    void RefreshClipCatalogue();
    void CommitClip(Asset::AssetGuid guid, const std::filesystem::path& path, std::size_t index, double length, bool skeletal);
    void FinishQueuedClip();
    void RebuildNotifies();

    Editor& m_editor;
    EditorHost& m_host;
    EditorIcons m_icons;
    int m_window = 0;
    std::filesystem::path m_openPath;
    bool m_closeAsked = false;
    std::chrono::steady_clock::time_point m_lastTick{};

    std::shared_ptr<DocumentTab> m_tab;
    std::shared_ptr<prism::Button> m_previewButton;
    std::shared_ptr<prism::Button> m_playButton;
    std::shared_ptr<prism::Button> m_loopButton;
    std::shared_ptr<prism::ComboBox> m_speed;
    std::shared_ptr<prism::Label> m_status;
    std::shared_ptr<prism::Label> m_previewRoute;
    std::shared_ptr<prism::Label> m_sectionRoute;
    std::shared_ptr<prism::EngineView> m_viewport;
    std::shared_ptr<MontageTimeline> m_timeline;
    std::shared_ptr<prism::ScrollBox> m_details;
    std::shared_ptr<prism::ScrollBox> m_sections;
    std::shared_ptr<prism::TableView> m_notifyList;
    std::shared_ptr<prism::ScrollBox> m_curveList;
    /// The Notifies list's rows: (is a state, index).
    std::vector<std::pair<bool, std::size_t>> m_notifyRows;
    std::shared_ptr<prism::TableView> m_assets;
    std::shared_ptr<prism::TabView> m_sidebar;
    std::shared_ptr<prism::TextInput> m_clipSearch;
    std::shared_ptr<prism::Label> m_clipHelp;
    std::shared_ptr<prism::Button> m_addSelectedClip;
    std::vector<std::filesystem::path> m_catalogueClips;
    std::uint64_t m_catalogueGeneration = ~std::uint64_t{0};
    std::uint64_t m_effectCatalogueGeneration = ~std::uint64_t{0};
    std::vector<std::string> m_effectCatalogue;
    struct PendingClip {
        Asset::AssetGuid guid;
        std::filesystem::path path;
        std::size_t index;
    };
    std::optional<PendingClip> m_pendingClip;
    int m_selectedClip = -1;
    std::vector<std::filesystem::path> m_assetRows;

    /// What the panels last showed, so they are rebuilt only when it changes.
    Asset::MotionMontageAsset m_shownMontage;
    Selection m_shownSelection;
    bool m_shownValid = false;
    double m_shownPlayhead = -1.0;
    bool m_shownPlaying = false;
};

} // namespace AE::Editor
