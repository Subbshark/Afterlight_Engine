// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "editor_viewport_frame_sample.h"
#include "editor_display_timing.h"
#include "vector2.h"
#include "prism/Widget.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace prism {
class Button;
class Box;
class Segmented;
struct Rect;
} // namespace prism

namespace AE::Editor {

class Editor;

/// Sub row 2: a viewport's settings strip - gizmo mode, snapping, grid, projection and facing,
/// shading, and the preview sun / sky with their settings. It edits the editor's viewport overlay
/// state, which is the active document's: the level's, or the open entity's inside its scope, so
/// the level editor and the Entity Editor each show one over their own viewport.
class EditorViewToolbar final {
public:
    explicit EditorViewToolbar(Editor& editor);
    /// `gizmoOnly`: just the gizmo mode, snapping and grid (the Entity Editor's view).
    /// `extra`: a widget after the gizmo settings (the Entity Editor's Blueprint button).
    [[nodiscard]] prism::Ref<prism::Widget> Build(bool gizmoOnly = false, prism::Ref<prism::Widget> extra = {});
    /// Re-reads the overlay state (call with the strip's document active).
    void Refresh();
    void ObserveLevelFrame(ViewportFrameSample::Clock::time_point frameStart, bool authoring, bool ready);
    bool Measuring() const { return m_frameSample.has_value(); }
    void RecordLevelWork(Math::Vector2 size, double cpuMs, float gpuMs, const EditorDisplayTiming& timing);

private:
    void ShowSnapLevels();
    void ShowPreviewSettings(prism::Rect anchor);
    [[nodiscard]] prism::Ref<prism::Widget> FinishBar(const prism::Ref<prism::Box>& settings);

    Editor& m_editor;
    std::optional<ViewportFrameSample> m_frameSample;
    std::string m_sampleProfile;
    std::vector<std::pair<std::string, std::string>> m_sampleRows;
    struct Work final {
        Math::Vector2 size{};
        float hz = 0;
        double cpu = 0, gpu = 0, present = 0;
        unsigned frames = 0, gpuSamples = 0, presents = 0, reused = 0;
    } m_work;
    std::shared_ptr<prism::Segmented> m_gizmoModes;
    std::shared_ptr<prism::Button> m_snapButton;
    std::shared_ptr<prism::Button> m_snapLevelButton;
    std::string m_shownSnapLevels;
    std::shared_ptr<prism::Button> m_gridButton;
    std::shared_ptr<prism::Button> m_collisionButton;
    std::shared_ptr<prism::Button> m_levelDiffButton;
    std::shared_ptr<prism::Button> m_bookmarksButton;
    std::shared_ptr<prism::Button> m_projectionButton;
    std::shared_ptr<prism::Button> m_shadingButton;
    std::shared_ptr<prism::Button> m_sunButton;
    std::shared_ptr<prism::Button> m_skyButton;
};

} // namespace AE::Editor
