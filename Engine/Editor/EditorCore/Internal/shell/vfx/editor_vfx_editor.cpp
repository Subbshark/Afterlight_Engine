// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_vfx_editor.h"
#include "prism/Frames.h"
#include "editor_layout_store.h"

#include "editor.h"
#include "editor_chrome.h"
#include "editor_fit_width.h"
#include "editor_ui_scale.h"
#include "editor_host.h"
#include "editor_vfx_graph.h"
#include "editor_vfx_inspector.h"
#include "editor_vfx_preview.h"

#include "i_project_file_index.h"
#include "vfx_templates.h"
#include "vfx_instance.h"

#include "prism/Application.h"
#include "prism/BlueprintGraph.h"
#include "prism/ColorPicker.h"
#include "prism/Containers.h"
#include "prism/Controls.h"
#include "prism/Cards.h"
#include "prism/EngineView.h"
#include "prism/Layouts.h"
#include "prism/Menu.h"
#include "prism/Profiler.h"
#include "prism/TableView.h"
#include "prism/TextInput.h"
#include "prism/Theme.h"
#include "prism/Views.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace AE::Editor {
namespace {

constexpr int kVfxWindowWidth = 1440;
constexpr int kVfxWindowHeight = 860;
constexpr std::size_t kVfxAttributeSpreadsheetRowLimit = 512U;

constexpr std::uint8_t kPreviewStateStopped = 0U;
constexpr std::uint8_t kPreviewStatePaused = 1U;
constexpr std::uint8_t kPreviewStatePlaying = 2U;

/// Root window border that intercepts VFX Editor shortcuts (Save, Compile, Undo/Redo, Play/Pause)
/// during PRISM's tunnel phase while respecting focused text inputs and modal popups.
class VfxWindowFrame final : public prism::Border {
public:
    std::function<bool(const prism::KeyEvent&)> onShortcut;

    prism::Reply onPreviewKeyDown(const prism::KeyEvent& e) override {
        if (onShortcut && onShortcut(e)) {
            return prism::Reply::handled();
        }
        return prism::Border::onPreviewKeyDown(e);
    }
};

// The standard Label paints a single line. The preview has one diagnostic row per
// emitter and a separate submission summary; keep those rows readable in the overlay.
class VfxStatsLabel final : public prism::Label {
public:
    VfxStatsLabel() : prism::Label("", prism::FontRole::Mono) {}

    prism::Vec2 measure(prism::Vec2 avail) override {
        const auto& font = prism::fontFor(prism::FontRole::Mono);
        float width = 0.0F;
        float height = 0.0F;
        VisitRows([&](std::string_view row) {
            width = std::max(width, std::ceil(font.width(row)));
            height += font.lineHeight();
        });
        if (std::isfinite(avail.x)) width = std::min(width, std::max(0.0F, avail.x));
        return m_desired = constrain({width, height});
    }

    void paint(prism::Canvas& canvas) override {
        const auto& font = prism::fontFor(prism::FontRole::Mono);
        const auto color = enabled() ? prism::theme().textBright : prism::theme().textDisabled;
        float y = m_rect.y;
        VisitRows([&](std::string_view row) {
            canvas.textIn(font, {m_rect.x, y, m_rect.w, font.lineHeight()}, row, color);
            y += font.lineHeight();
        });
    }

private:
    template<class Visitor> void VisitRows(Visitor&& visit) const {
        std::string_view remaining{text()};
        for (;;) {
            const auto end = remaining.find('\n');
            visit(remaining.substr(0, end));
            if (end == std::string_view::npos) break;
            remaining.remove_prefix(end + 1U);
        }
    }
};

[[nodiscard]] prism::Slot CentreSlot() {
    return prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center};
}

[[nodiscard]] std::string SecondsText(const double t) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", t);
    return buf;
}

[[nodiscard]] prism::Ref<prism::Border> MakeSectionHeader(prism::Ref<prism::Box> row) {
    auto bar = prism::make<prism::Border>();
    bar->setBackground(prism::ThemeColor(&prism::Theme::header));
    bar->setChild(std::move(row));
    return bar;
}

[[nodiscard]] std::string MakeUniqueEmitterName(const Asset::ParticleSystemAsset& sys,
                                                   const std::string& baseName) {
    const auto exists = [&sys](const std::string& candidate) {
        return std::any_of(sys.emitters.begin(), sys.emitters.end(),
                           [&candidate](const Asset::ParticleEmitterAsset& e) { return e.name == candidate; });
    };
    if (!exists(baseName)) {
        return baseName;
    }
    for (int n = 2; n < 1000; ++n) {
        const std::string candidate = baseName + "_" + std::to_string(n);
        if (!exists(candidate)) {
            return candidate;
        }
    }
    return baseName + "_Copy";
}

[[nodiscard]] std::string MakeUniqueParameterName(const Asset::ParticleSystemAsset& sys,
                                                     const std::string& baseName) {
    const auto exists = [&sys](const std::string& candidate) {
        return std::any_of(sys.parameters.begin(), sys.parameters.end(),
                           [&candidate](const Asset::ParticleUserParameter& p) { return p.name == candidate; });
    };
    if (!exists(baseName)) {
        return baseName;
    }
    for (int n = 2; n < 1000; ++n) {
        const std::string candidate = baseName + "_" + std::to_string(n);
        if (!exists(candidate)) {
            return candidate;
        }
    }
    return baseName + "_Param";
}

[[nodiscard]] std::uint32_t NextFreeModuleIdInSystem(const Asset::ParticleSystemAsset& sys) noexcept {
    std::uint32_t maxId = 1U;
    for (const Asset::ParticleEmitterAsset& emitter : sys.emitters) {
        for (const auto* stageVec : {&emitter.emitterUpdate, &emitter.particleSpawn, &emitter.particleUpdate, &emitter.render, &emitter.detached}) {
            for (const Asset::ParticleModule& mod : *stageVec) {
                maxId = std::max(maxId, mod.id);
            }
        }
        for (const Asset::ParticleMathNode& mathNode : emitter.mathNodes) {
            maxId = std::max(maxId, mathNode.id);
        }
    }
    return maxId + 1U;
}

} // namespace

EditorVfxEditor::EditorVfxEditor(Editor& editor, EditorHost& host)
    : m_editor(editor), m_host(host) {}

EditorVfxEditor::~EditorVfxEditor() {
    if (m_window != 0 && m_host.IsReady()) {
        m_host.CloseWindow(m_window);
    }
}

bool EditorVfxEditor::SaveScreenshot(const std::filesystem::path& path) {
    if (m_window == 0 || !m_host.IsReady()) {
        return false;
    }
    return m_host.SaveWindowScreenshot(m_window, path);
}

void EditorVfxEditor::SelectModuleId(const std::uint32_t moduleId) {
    m_selectedModuleId = moduleId;
    m_shownModuleId = moduleId;
    if (m_graph && moduleId != 0U) {
        m_graph->select(static_cast<int>(moduleId));
    }
    RebuildSystemOverview();
    RebuildStackList();
    if (m_window != 0 && m_host.IsReady()) {
        m_host.App().runInWindow(m_window, [this] { RebuildInspector(); });
    }
}

void EditorVfxEditor::Sync() {
    if (!m_host.IsReady()) {
        return;
    }
    Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
    const std::filesystem::path path = session != nullptr ? session->path : std::filesystem::path{};
    if (m_window != 0 && (session == nullptr || path != m_openPath)) {
        m_host.CloseWindow(m_window);
        m_window = 0;
        m_openPath.clear();
        m_viewport.reset();
        m_statsOverlayLabel.reset();
        m_graph.reset();
        m_timeline.reset();
        m_compileTable.reset();
        m_attributeTable.reset();
        m_diagnosticsViewButton.reset();
        m_attributesViewButton.reset();
        m_lowerPanelTitle.reset();
        m_particleDetailsLabel.reset();
        m_vfxProfiler.reset();
        m_vfxProfileMetrics.clear();
        m_vfxProfilerTable.reset();
        m_profilerViewButton.reset();
        m_showProfiler = false;
        m_lastProfilerFrameSerial = 0U;
        m_selectedParticleId.reset();
        m_particleSelectionEmitter = static_cast<std::size_t>(-1);
        m_compileSummaryLabel.reset();
        m_showAttributeSpreadsheet = false;
        m_emittersScroll.reset();
        m_hierarchyTree.reset();
        m_stackScroll.reset();
        m_lowerSplit.reset();
        m_centreColumn.reset(); m_emitterWorkspace.reset(); m_graphPane.reset();m_stackPane.reset();
        m_diagnosticsBody.reset();m_statsCard.reset();m_emittersPane.reset();m_overviewPane.reset();
        m_graphTab.reset();m_stackTab.reset();m_graphFocusButton.reset();m_previewFocusButton.reset();
        m_inspectorToggle.reset();m_emittersTab.reset();m_overviewTab.reset();
        m_addEmitterButton.reset();
        m_parametersScroll.reset();
        m_inspectorScroll.reset();
        m_playButton.reset();
        m_stopButton.reset();
        m_loopButton.reset();
        m_seedButton.reset();
        m_gridButton.reset();
        m_boundsButton.reset();
        m_speedCombo.reset();
        m_previewStatePill.reset();
        m_previewStateBadge.reset();
        m_timecodeLabel.reset();
        m_status.reset();
        m_tab.reset();
        m_shownPreviewState = 0xFFU;
        m_shownPlayingInit = false;
        m_shownValid = false;
    }
    if (session == nullptr) {
        return;
    }
    if (m_window == 0) {
        m_selectedModuleId = 0U;
        m_shownModuleId = 0U;
        m_closeAsked = false;
        m_shownValid = false;
        m_shownPlayingInit = false;
        m_shownPreviewState = 0xFFU;
        m_shownCompileCount = static_cast<std::size_t>(-1);
        m_window = m_host.OpenWindow(
            Build(),
            "Particle System Editor - " + path.filename().string(),
            kVfxWindowWidth,
            kVfxWindowHeight);
        if (m_window == 0) {
            m_editor.CloseVfxEditor();
            return;
        }
        m_openPath = path;
        m_host.FocusWindow(m_window);
    }
    if (session->focusPending) {
        session->focusPending = false;
        m_host.FocusWindow(m_window);
    }
    if (m_host.WindowCloseRequested(m_window)) {
        m_host.ClearCloseRequest(m_window);
        RequestClose();
    }
    const auto now = std::chrono::steady_clock::now();
    const double dt = m_lastTick.time_since_epoch().count() == 0
                          ? (1.0 / 60.0)
                          : std::chrono::duration<double>(now - m_lastTick).count();
    m_lastTick = now;
    session->profilingEnabled = m_diagnosticsOpen && !m_graphFocused && !m_previewFocused && m_showProfiler && m_vfxProfiler && !m_vfxProfiler->paused();
    m_editor.TickVfxEditor(std::min(dt, 0.1));
    m_host.App().runInWindow(m_window, [this] { Refresh(); });
}

void EditorVfxEditor::RequestClose() {
    if (!m_editor.IsVfxEditorDirty()) {
        m_editor.CloseVfxEditor();
        return;
    }
    if (m_closeAsked) {
        return;
    }
    m_closeAsked = true;
    const std::string name = m_openPath.filename().string();
    m_host.App().runInWindow(m_window, [this, name] {
        auto text = prism::make<prism::Label>("Save the changes to " + name + " before closing?");
        prism::showDialog(
            "Close Particle System",
            text,
            {prism::DialogButton{"Save", true, [this] {
                 m_closeAsked = false;
                 if (m_editor.SaveVfxEditor()) {
                     m_editor.CloseVfxEditor();
                 }
             }},
             prism::DialogButton{"Don't Save", false, [this] {
                 m_closeAsked = false;
                 m_editor.CloseVfxEditor();
             }},
             prism::DialogButton{"Cancel", false, [this] { m_closeAsked = false; }}},
            420.0F);
    });
}

prism::Ref<prism::Widget> EditorVfxEditor::Build() {
    auto window = prism::vbox();
    window->add(BuildTitleBar());

    auto columns = prism::hbox(2.F);
    m_graphFocused = m_previewFocused = m_inspectorHidden = m_diagnosticsOpen = m_stackView = false;
    m_leftColumn = BuildLeftColumn();
    m_rightColumn = BuildRightColumn();
    m_centreColumn = BuildCentreColumn();
    columns->add(m_leftColumn, prism::Slot{4.1F});
    columns->add(m_centreColumn, prism::Slot{3.6F});
    columns->add(m_rightColumn, prism::Slot{2.3F});
    window->add(columns, prism::Slot{1.0F});

    auto frame = prism::make<VfxWindowFrame>();
    frame->setBackground(prism::ThemeColor(&prism::Theme::window));
    frame->setBorder(prism::ThemeColor(&prism::Theme::border), prism::Margin(1.0F));
    frame->onShortcut = [this](const prism::KeyEvent& e) -> bool {
        const bool ctrl = (e.mods & prism::ModCtrl) != 0U;
        const bool shift = (e.mods & prism::ModShift) != 0U;
        const bool alt = (e.mods & prism::ModAlt) != 0U;
        if (ctrl && !alt && !shift && e.key == prism::Key::S) {
            static_cast<void>(m_editor.SaveVfxEditor());
            return true;
        }
        if (!ctrl && !alt && !shift && e.key == prism::Key::F7) {
            static_cast<void>(m_editor.RequestCompileVfxEditor());
            m_shownCompileCount = static_cast<std::size_t>(-1);
            return true;
        }
        const bool modalOrTyping = prism::Application::exists() && prism::Application::get().wantsKeyboard();
        if (modalOrTyping) {
            return false;
        }
        if (ctrl && !alt && e.key == prism::Key::Z) {
            static_cast<void>(shift ? m_editor.RedoVfxEdit() : m_editor.UndoVfxEdit());
            return true;
        }
        if (ctrl && !alt && !shift && e.key == prism::Key::Y) {
            static_cast<void>(m_editor.RedoVfxEdit());
            return true;
        }
        if (!ctrl && !alt && !shift && !e.repeat && e.key == prism::Key::Space) {
            const prism::Widget* const focused =
                prism::Application::exists() ? prism::Application::get().focus() : nullptr;
            const bool buttonFocused =
                focused != nullptr &&
                (focused->accessRole() == prism::AccessRole::Button ||
                 focused->accessRole() == prism::AccessRole::ToggleButton ||
                 focused->accessRole() == prism::AccessRole::CheckBox);
            if (!buttonFocused) {
                if (const Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                    if (s->playing) {
                        m_editor.PauseVfxPreview();
                    } else {
                        m_editor.PlayVfxPreview();
                    }
                    return true;
                }
            }
        }
        return false;
    };
    frame->setChild(window);
    return frame;
}

prism::Ref<prism::Widget> EditorVfxEditor::BuildTitleBar() {
    m_tab = prism::make<DocumentTab>();
    m_tab->setFallbackIcon(prism::Icon::VfxGraph);
    m_tab->setName(m_openPath.empty() && m_editor.VfxEditSessionPtr() != nullptr
                       ? m_editor.VfxEditSessionPtr()->path.stem().string()
                       : m_openPath.stem().string());

    EditorHeaderDesc desc;
    desc.documentTab = m_tab;
    desc.toolbarRow = BuildToolbar();
    desc.onClose = [this] { RequestClose(); };
    desc.menus.push_back({"File", [this] {
        std::vector<prism::MenuItem> items;
        items.push_back(prism::MenuItem::Item(
            "Save", [this] { static_cast<void>(m_editor.SaveVfxEditor()); }, "Ctrl+S", prism::Icon::Save));
        items.push_back(prism::MenuItem::Item(
            "Compile",
            [this] {
                static_cast<void>(m_editor.RequestCompileVfxEditor());
                m_shownCompileCount = static_cast<std::size_t>(-1);
            },
            "F7", prism::Icon::Check));
        items.push_back(prism::MenuItem::Item("Show in Asset Table", [this] {
            const Asset::ProjectFileSnapshot now = m_editor.m_services->GetProjectFileIndex().GetSnapshot();
            std::error_code error;
            const std::filesystem::path relative = std::filesystem::relative(m_openPath, now.contentRoot, error);
            if (!error) {
                m_editor.m_assetTableDirectory = relative.parent_path();
            }
        }, "", prism::Icon::Folder));
        items.push_back(prism::MenuItem::Sep());
        items.push_back(prism::MenuItem::Item("Close", [this] { RequestClose(); }, "", prism::Icon::Close));
        return items;
    }});
    desc.menus.push_back({"Edit", [this] {
        const Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
        prism::MenuItem undo = prism::MenuItem::Item(
            "Undo", [this] { static_cast<void>(m_editor.UndoVfxEdit()); }, "Ctrl+Z", prism::Icon::Undo);
        undo.enabled = session != nullptr && !session->undo.empty();
        prism::MenuItem redo = prism::MenuItem::Item(
            "Redo", [this] { static_cast<void>(m_editor.RedoVfxEdit()); }, "Ctrl+Y", prism::Icon::Redo);
        redo.enabled = session != nullptr && !session->redo.empty();
        return std::vector<prism::MenuItem>{std::move(undo), std::move(redo)};
    }});
    desc.menus.push_back({"Window", [this] {
        const Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
        return std::vector<prism::MenuItem>{
            prism::MenuItem::Item(
                "Frame All Nodes", [this] {
                    if (m_graph) {
                        m_graph->frameAll();
                    }
                },
                "Home", prism::Icon::Frame),
            prism::MenuItem::Item(
                "Frame Selected Nodes", [this] {
                    if (m_graph) {
                        m_graph->frameSelection();
                    }
                },
                "F", prism::Icon::Frame),
            prism::MenuItem::Sep(),
            prism::MenuItem::Item(
                "Reset Preview Camera", [this] {
                    if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                        s->previewCameraResetPending = true;
                    }
                },
                "", prism::Icon::Camera),
            prism::MenuItem::Check(
                "Show Fixed Bounds", session != nullptr && session->showBounds, [this] {
                    if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                        s->showBounds = !s->showBounds;
                    }
                }),
        };
    }});
    desc.menus.push_back({"Help", [] {
        return std::vector<prism::MenuItem>{
            prism::MenuItem::Item("Spawn from Blueprint: vfx.spawn(\"assets/VFX_Effect.asset\", pos)", {}).disabled(),
            prism::MenuItem::Item("Right-click the Particle Graph canvas to add modules", {}).disabled(),
            prism::MenuItem::Item("Press Space to Play/Pause preview; scrub the timeline below the viewport", {}).disabled(),
        };
    }});
    return BuildEditorHeader(std::move(desc));
}

void EditorVfxEditor::SetGraphFocus(const bool on) {
    m_graphFocused=on;
    m_previewFocused=false;
    if (m_leftColumn) m_leftColumn->setVisible(!on);
    if (m_centreColumn) m_centreColumn->setVisible(true);
    if (m_rightColumn) m_rightColumn->setVisible(!on && !m_inspectorHidden);
    if (m_graphFocusButton) m_graphFocusButton->setChecked(on);
    if (m_previewFocusButton) m_previewFocusButton->setChecked(false);
    if (m_lowerSplit) m_lowerSplit->setVisible(!on);
    if (on) SetStackView(false);
    if (prism::Application::exists()) prism::Application::get().invalidateLayout();
}

void EditorVfxEditor::SetPreviewFocus(const bool on) {
    m_previewFocused=on;
    m_graphFocused=false;
    if (m_leftColumn) m_leftColumn->setVisible(true);
    if (m_centreColumn) m_centreColumn->setVisible(!on);
    if (m_rightColumn) m_rightColumn->setVisible(!on && !m_inspectorHidden);
    if (m_emitterWorkspace) m_emitterWorkspace->setVisible(!on);
    if (m_graphFocusButton) m_graphFocusButton->setChecked(false);
    if (m_previewFocusButton) m_previewFocusButton->setChecked(on);
    if (m_lowerSplit) m_lowerSplit->setVisible(true);
    if (prism::Application::exists()) prism::Application::get().invalidateLayout();
}

void EditorVfxEditor::SetStackView(const bool stack) {
    m_stackView=stack;
    if (m_graphPane) m_graphPane->setVisible(!stack);
    if (m_stackPane) m_stackPane->setVisible(stack);
    if (m_graphTab) m_graphTab->setChecked(!stack);
    if (m_stackTab) m_stackTab->setChecked(stack);
    if (prism::Application::exists()) prism::Application::get().invalidateLayout();
}

void EditorVfxEditor::SetDiagnosticsOpen(const bool open) {
    m_diagnosticsOpen=open;
    if (m_diagnosticsBody) m_diagnosticsBody->setVisible(open);
    if (!open) m_showProfiler=false;
    if (prism::Application::exists()) prism::Application::get().invalidateLayout();
}

prism::Ref<prism::Widget> EditorVfxEditor::BuildToolbar() {
    auto row = prism::hbox(3.0F);
    row->setPadding(prism::Margin(5.0F, 1.0F, 5.0F, 1.0F));

    auto save = ToolButton(prism::Icon::Save, "Save Particle System (Ctrl+S)", "Save");
    save->onClick = [this] { static_cast<void>(m_editor.SaveVfxEditor()); };
    row->add(save, CentreSlot());

    auto undo = ToolButton(prism::Icon::Undo, "Undo (Ctrl+Z)");
    undo->onClick = [this] { static_cast<void>(m_editor.UndoVfxEdit()); };
    auto redo = ToolButton(prism::Icon::Redo, "Redo (Ctrl+Y)");
    redo->onClick = [this] { static_cast<void>(m_editor.RedoVfxEdit()); };
    row->add(undo, CentreSlot());
    row->add(redo, CentreSlot());
    row->add(HSeparator(), CentreSlot());

    auto compile = ToolButton(prism::Icon::Compile, "Compile all emitters and refresh preview (F7)", "Compile");
    compile->onClick = [this] {
        static_cast<void>(m_editor.RequestCompileVfxEditor());
        m_shownCompileCount = static_cast<std::size_t>(-1);
    };
    row->add(compile, CentreSlot());
    row->add(HSeparator(), CentreSlot());

    m_seedButton = ToolButton(prism::Icon::Lock, "Deterministic fixed seed on restart", "Fixed Seed");
    m_seedButton->setCheckable(true);
    m_seedButton->onClick = [this] {
        if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
            s->fixedSeed = !s->fixedSeed;
            m_editor.RestartVfxPreview();
        }
    };
    row->add(m_seedButton, CentreSlot());

    m_boundsButton = ToolButton(prism::Icon::Cube, "Show system fixed bounds box in 3D preview", "Bounds");
    m_boundsButton->setCheckable(true);
    m_boundsButton->onClick = [this] {
        if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
            s->showBounds = !s->showBounds;
        }
    };
    row->add(m_boundsButton, CentreSlot());
    m_graphFocusButton = ToolButton(prism::Icon::LayoutFull, "Focus on the particle graph", "Graph Focus");
    m_graphFocusButton->setCheckable(true);
    m_graphFocusButton->onToggle = [this](const bool on) { if(m_emitterWorkspace) m_emitterWorkspace->setVisible(true); SetGraphFocus(on); };
    row->add(m_graphFocusButton, CentreSlot());
    m_inspectorToggle=ToolButton(prism::Icon::None,"Show or hide Inspector","Inspector");
    m_inspectorToggle->setCheckable(true);
    m_inspectorToggle->setChecked(true);
    m_inspectorToggle->onToggle=[this](const bool on){
        m_inspectorHidden=!on;
        if(m_rightColumn) m_rightColumn->setVisible(on && !m_graphFocused && !m_previewFocused);
        if(prism::Application::exists()) prism::Application::get().invalidateLayout();
    };
    row->add(m_inspectorToggle,CentreSlot());

    m_status =prism::make<prism::Label>("", prism::FontRole::Small);
    m_status->setColor(prism::ThemeColor(&prism::Theme::textDim));
    row->add(m_status, prism::Slot{1.0F, prism::Margin(10.0F, 0.0F, 0.0F, 0.0F), prism::HAlign::Right, prism::VAlign::Center});

    return row;
}

prism::Ref<prism::Widget> EditorVfxEditor::BuildLeftColumn() {
    // Top pane: 3D Preview screen -> Transport controls directly underneath -> AAA Timeline directly underneath.
    auto previewHeaderRow = prism::hbox(6.0F);
    previewHeaderRow->setPadding(prism::Margin(8.0F, 4.0F, 6.0F, 4.0F));
    auto previewTitle = prism::make<prism::Label>("3D Preview", prism::FontRole::Medium);
    previewHeaderRow->add(previewTitle, CentreSlot());
    previewHeaderRow->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});

    m_previewStateBadge = prism::make<prism::Label>("STOPPED", prism::FontRole::Small);
    m_previewStateBadge->setColor(prism::ThemeColor(&prism::Theme::textDim));
    m_previewStatePill = prism::make<prism::Border>();
    m_previewStatePill->setBackground(prism::ThemeColor(&prism::Theme::control));
    m_previewStatePill->setBorder(prism::ThemeColor(&prism::Theme::borderStrong), prism::Margin(1.0F));
    m_previewStatePill->setPadding(prism::Margin(6.0F, 1.0F, 6.0F, 1.0F));
    m_previewStatePill->setRadius(3.0F);
    m_previewStatePill->setChild(m_previewStateBadge);
    previewHeaderRow->add(m_previewStatePill, CentreSlot());

    auto resetCamBtn = prism::make<prism::Button>("", prism::Icon::Camera, prism::ButtonStyle::Flat);
    resetCamBtn->setTooltip("Reset preview camera to system bounds");
    resetCamBtn->onClick = [this] {
        if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
            s->previewCameraResetPending = true;
        }
    };
    previewHeaderRow->add(resetCamBtn, CentreSlot());
    // Zoom buttons: what a wheel or a pinch does, for a screen with neither (and for one finger).
    const auto zoomButton = [this](const prism::Icon icon, const char* tip, const float notches) {
        auto button = prism::make<prism::Button>("", icon, prism::ButtonStyle::Flat);
        button->setTooltip(tip);
        button->onClick = [this, notches] {
            if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                s->previewZoomNotches = notches;
                ++s->previewZoomSerial;
            }
        };
        return button;
    };
    previewHeaderRow->add(zoomButton(prism::Icon::Minus, "Zoom the preview out", -1.0F), CentreSlot());
    previewHeaderRow->add(zoomButton(prism::Icon::Plus, "Zoom the preview in", 1.0F), CentreSlot());
    auto statsToggle=ToolButton(prism::Icon::None,"Show preview simulation statistics","Stats");
    statsToggle->setCheckable(true);
    statsToggle->onToggle=[this](bool on){if(m_statsCard)m_statsCard->setVisible(on);};
    previewHeaderRow->add(statsToggle,CentreSlot());
    m_previewFocusButton=ToolButton(prism::Icon::LayoutFull,"Maximize / restore 3D Preview");
    m_previewFocusButton->setCheckable(true);
    m_previewFocusButton->onToggle=[this](bool on){SetPreviewFocus(on);};
    previewHeaderRow->add(m_previewFocusButton,CentreSlot());

    m_viewport = prism::make<prism::EngineView>();
    m_viewport->mode = prism::EngineView::Mode::Hole;
    m_viewport->onInput = [](const prism::EngineInput&) {};

    m_statsOverlayLabel = prism::make<VfxStatsLabel>();
    auto statsCard = prism::make<prism::Border>();
    statsCard->setBackground(prism::theme().popup.withAlpha(205));
    statsCard->setBorder(prism::ThemeColor(&prism::Theme::borderStrong), prism::Margin(1.0F));
    statsCard->setPadding(prism::Margin(8.0F, 5.0F, 8.0F, 5.0F));
    statsCard->setRadius(3.0F);
    statsCard->setChild(m_statsOverlayLabel);
    m_statsCard=statsCard;
    statsCard->setVisible(false);

    auto statsRow = prism::hbox();
    statsRow->setPadding(prism::Margin(8.0F, 8.0F, 8.0F, 8.0F));
    statsRow->add(statsCard, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Top});
    statsRow->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});
    auto statsContainer = prism::vbox();
    statsContainer->add(statsRow);
    statsContainer->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});

    auto viewportOverlay = prism::make<prism::Overlay>();
    viewportOverlay->add(m_viewport);
    viewportOverlay->add(statsContainer);

    // Transport bar directly beneath the 3D Preview viewport.
    auto transportRow = prism::hbox(4.0F);
    transportRow->setPadding(prism::Margin(6.0F, 4.0F, 6.0F, 4.0F));

    m_playButton = prism::make<prism::Button>("Play", prism::Icon::Play, prism::ButtonStyle::Primary);
    m_playButton->setTooltip("Play or pause preview simulation (Space)");
    m_playButton->onClick = [this] {
        if (const Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
            if (s->playing) {
                m_editor.PauseVfxPreview();
            } else {
                m_editor.PlayVfxPreview();
            }
        }
    };
    transportRow->add(m_playButton, CentreSlot());

    m_stopButton = ToolButton(prism::Icon::Stop, "Stop preview and reset playhead to 0.00s");
    m_stopButton->onClick = [this] { m_editor.StopVfxPreview(); };
    transportRow->add(m_stopButton, CentreSlot());

    auto restartBtn = ToolButton(prism::Icon::Refresh, "Restart simulation from t = 0");
    restartBtn->onClick = [this] { m_editor.RestartVfxPreview(); };
    transportRow->add(restartBtn, CentreSlot());

    m_loopButton = ToolButton(prism::Icon::NodeLoop, "Toggle loop playback");
    m_loopButton->setCheckable(true);
    m_loopButton->onClick = [this] {
        if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
            s->loop = !s->loop;
        }
    };
    transportRow->add(m_loopButton, CentreSlot());

    m_speedCombo = prism::make<prism::ComboBox>(
        std::vector<std::string>{"0.1x", "0.25x", "0.5x", "1.0x", "2.0x", "4.0x"}, 3);
    m_speedCombo->setTooltip("Preview simulation speed");
    m_speedCombo->onChange = [this](const int idx) {
        static constexpr std::array<double, 6> kSpeeds{0.1, 0.25, 0.5, 1.0, 2.0, 4.0};
        if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr();
            s != nullptr && idx >= 0 && static_cast<std::size_t>(idx) < kSpeeds.size()) {
            s->speed = kSpeeds[static_cast<std::size_t>(idx)];
        }
    };
    auto speedBox = prism::make<prism::SizeBox>();
    speedBox->setWidthOverride(64.0F);
    speedBox->setContent(m_speedCombo);
    transportRow->add(speedBox, CentreSlot());

    transportRow->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});

    m_timecodeLabel = prism::make<prism::Label>("0.00 / 0.00s", prism::FontRole::Mono);
    m_timecodeLabel->setColor(prism::ThemeColor(&prism::Theme::text));
    transportRow->add(m_timecodeLabel, CentreSlot());

    auto transportBar = prism::make<prism::Border>();
    transportBar->setBackground(prism::ThemeColor(&prism::Theme::header));
    transportBar->setChild(transportRow);

    // Upgraded studio timeline directly underneath the transport bar.
    m_timeline = prism::make<VfxTimelineWidget>(m_editor);

    auto previewPane = prism::vbox(0.0F);
    previewPane->add(FrameEditorViewport(viewportOverlay, WrapViewportToolbar(std::move(previewHeaderRow))),
                     prism::Slot{1.0F});
    previewPane->add(transportBar);
    previewPane->add(m_timeline);

    // Bottom pane: Emitters list + green "+ Add" button.
    auto emittersHeader = prism::hbox(4.0F);
    emittersHeader->setPadding(prism::Margin(8.0F, 4.0F, 6.0F, 4.0F));
    auto emittersTitle = prism::make<prism::Label>("Emitters", prism::FontRole::Medium);
    emittersHeader->add(emittersTitle, CentreSlot());
    emittersHeader->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});
    m_addEmitterButton = prism::make<prism::Button>("Add", prism::Icon::Plus, prism::ButtonStyle::Primary);
    m_addEmitterButton->onClick = [this] {
        ShowAddEmitterMenu(m_addEmitterButton ? m_addEmitterButton->rect() : prism::Rect{});
    };
    emittersHeader->add(m_addEmitterButton, CentreSlot());

    m_emittersScroll = prism::make<prism::ScrollBox>();
    m_emittersScroll->setFitContentWidth(true);
    auto emittersBox = prism::vbox(0.0F);
    emittersBox->add(m_emittersScroll, prism::Slot{1.0F});

    auto overviewHeader = prism::hbox(4.0F);
    overviewHeader->setPadding(prism::Margin(8.0F, 4.0F, 6.0F, 4.0F));
    overviewHeader->add(prism::make<prism::Label>("System Overview", prism::FontRole::Medium), CentreSlot());
    overviewHeader->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});
    overviewHeader->add(prism::make<prism::Label>("Effect hierarchy", prism::FontRole::Small), CentreSlot());
    m_hierarchyTree = prism::make<prism::TreeView>();
    m_hierarchyTree->setShowGuides(true);
    m_hierarchyTree->onSelect = [this](const std::vector<prism::TreeNode*>& nodes) {
        if (nodes.empty()) {
            return;
        }
        Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
        if (session == nullptr) {
            return;
        }
        const int id = nodes.front()->id;
        if (id == -500) {
            return;
        }
        std::size_t emitterIndex = 0U;
        std::uint32_t moduleId = 0U;
        if (id < -1000) {
            const int encoded = -2000 - id;
            emitterIndex = static_cast<std::size_t>(encoded / 5);
        } else if (id < 0) {
            emitterIndex = static_cast<std::size_t>(-id - 1);
        } else {
            const auto selection = m_hierarchyModuleSelection.find(id);
            if (selection == m_hierarchyModuleSelection.end()) {
                return;
            }
            emitterIndex = selection->second.first;
            moduleId = selection->second.second;
        }
        if (emitterIndex >= session->system.emitters.size()) {
            return;
        }
        if (session->selectedEmitter != emitterIndex) {
            session->selectedEmitter = emitterIndex;
        }
        if (m_selectedModuleId != moduleId) {
            m_selectedModuleId = moduleId;
        }
        if (moduleId != 0U && m_graph) {
            m_graph->select(static_cast<int>(moduleId));
            m_graph->frameSelection();
        }
        if (moduleId == 0U && m_graph && session->selectedEmitter == m_shownEmitterIndex) {
            m_graph->frameAll();
        }
        RebuildEmittersList();
        RebuildSystemOverview();
        RebuildStackList();
        RebuildInspector();
    };
    auto overviewBox = prism::vbox(0.0F);
    overviewBox->add(MakeSectionHeader(std::move(overviewHeader)));
    overviewBox->add(m_hierarchyTree, prism::Slot{1.0F});

    auto emitterTabs=prism::hbox(3.F);
    m_emittersTab=prism::make<prism::Button>("Emitters",prism::Icon::None,prism::ButtonStyle::Flat);
    m_overviewTab=prism::make<prism::Button>("Hierarchy",prism::Icon::None,prism::ButtonStyle::Flat);
    m_emittersTab->setCheckable(true);m_overviewTab->setCheckable(true);
    m_emittersTab->setChecked(true);
    m_emittersTab->onClick=[this]{m_emittersPane->setVisible(true);m_overviewPane->setVisible(false);m_emittersTab->setChecked(true);m_overviewTab->setChecked(false);};
    m_overviewTab->onClick=[this]{m_emittersPane->setVisible(false);m_overviewPane->setVisible(true);m_emittersTab->setChecked(false);m_overviewTab->setChecked(true);};
    emitterTabs->setPadding(prism::Margin(5.F,2.F,5.F,2.F));
    emitterTabs->add(m_emittersTab,CentreSlot());emitterTabs->add(m_overviewTab,CentreSlot());
    emitterTabs->add(prism::make<prism::Spacer>(),prism::Slot{1.F});
    // Reparent the existing Add button into the compact tab bar.
    emittersHeader->removeChild(m_addEmitterButton.get());
    emitterTabs->add(m_addEmitterButton,CentreSlot());
    auto emitterWorkspace=prism::vbox(0.F);
    emitterWorkspace->add(MakeSectionHeader(emitterTabs));
    m_emittersPane=Panel(emittersBox);m_overviewPane=Panel(overviewBox);
    m_overviewPane->setVisible(false);
    emitterWorkspace->add(m_emittersPane,prism::Slot{1.F});emitterWorkspace->add(m_overviewPane,prism::Slot{1.F});
    m_emitterWorkspace=emitterWorkspace;
    auto left=prism::vbox(2.F);
    left->add(Panel(previewPane),prism::Slot{4.F});
    left->add(emitterWorkspace,prism::Slot{1.F});
    return left;
}

prism::Ref<prism::Widget> EditorVfxEditor::BuildCentreColumn() {
    // Top pane: Full Particle Graph canvas (no Split/Preview toggle).
    auto graphHeader = prism::hbox(6.0F);
    graphHeader->setPadding(prism::Margin(8.0F, 4.0F, 6.0F, 4.0F));
    m_graphTab=prism::make<prism::Button>("Particle Graph",prism::Icon::None,prism::ButtonStyle::Flat);
    m_stackTab=prism::make<prism::Button>("Emitter Stack",prism::Icon::None,prism::ButtonStyle::Flat);
    m_graphTab->setCheckable(true);m_stackTab->setCheckable(true);m_graphTab->setChecked(true);
    m_graphTab->onClick=[this]{SetStackView(false);};
    m_stackTab->onClick=[this]{SetStackView(true);};
    graphHeader->add(m_graphTab,CentreSlot());graphHeader->add(m_stackTab,CentreSlot());
    graphHeader->add(prism::make<prism::Spacer>(),prism::Slot{1.F});
    auto frameAllBtn = prism::make<prism::Button>("", prism::Icon::Frame, prism::ButtonStyle::Flat);
    frameAllBtn->setAccessName("Frame all nodes");
    frameAllBtn->setTooltip("Frame all nodes in the graph (Home)");
    frameAllBtn->onClick = [this] {
        SetStackView(false);
        if (m_graph) {
            m_graph->frameAll();
        }
    };
    auto tidyBtn=prism::make<prism::Button>("Tidy",prism::Icon::None,prism::ButtonStyle::Flat);
    tidyBtn->setTooltip("Separate overlapping nodes (Undo supported)");
    tidyBtn->onClick=[this] {
        SetStackView(false);
        if(m_graph && TidyVfxGraph(*m_graph)) {
            SyncGraphToAsset();
            m_graph->frameAll();
        }
    };
    auto overviewBtn=prism::make<prism::Button>("",prism::Icon::Grid,prism::ButtonStyle::Flat);
    overviewBtn->setTooltip("Show or hide the graph overview map");
    overviewBtn->setAccessName("Graph overview map");
    overviewBtn->setCheckable(true);
    overviewBtn->setChecked(false);
    overviewBtn->onToggle=[this](bool show) {
        if(m_graph) {
            auto features=m_graph->features();
            features.minimap=show;
            m_graph->setFeatures(features);
        }
    };
    graphHeader->add(overviewBtn,CentreSlot());
    graphHeader->add(tidyBtn,CentreSlot());
    graphHeader->add(frameAllBtn, CentreSlot());

    m_graph = prism::make<prism::BlueprintGraph>();
    m_graph->setWatermark("Particle System", "Particle graph", prism::Icon::VfxGraph);
    prism::BlueprintGraph::Features graphFeatures = m_graph->features();
    graphFeatures.toolbar = false;
    graphFeatures.crumbs = false;
    graphFeatures.minimap = false;
    // The VFX Editor session owns Undo/Redo, Save, and Compile; disabling PRISM's internal
    // history and host shortcuts prevents Ctrl+Z from restoring demo nodes over the emitter.
    graphFeatures.history = false;
    graphFeatures.shortcuts = false;
    m_graph->setFeatures(graphFeatures);
    m_graph->onSaveRequested = [this] { static_cast<void>(m_editor.SaveVfxEditor()); };
    m_graph->onCompileRequested = [this] {
        static_cast<void>(m_editor.RequestCompileVfxEditor());
        m_shownCompileCount = static_cast<std::size_t>(-1);
    };
    // The palette, the right-click menu and wire-drag search all offer the VFX node library (modules by
    // stage, plus Math / Value nodes) and create nodes through the VFX spawner; connections follow the
    // VFX stage rules, and the four stage output nodes are structural (never deleted or copied).
    m_graph->setNodeLibrary(BuildVfxGraphNodeLibrary(m_shownSystem, true));
    m_graph->onSpawn = [this](const prism::BlueprintNodeSpec& spec, const prism::Vec2 world) {
        return m_graph ? SpawnVfxGraphNode(*m_graph, spec, world) : -1;
    };
    m_graph->canConnectHook = [this](const int fromNode, const int fromPin, const int toNode, const int toPin,
                                     std::string* const why) {
        return m_graph == nullptr || CanConnectVfxPins(*m_graph, fromNode, fromPin, toNode, toPin, why);
    };
    m_graph->nodeLocked = [](const int nodeId) { return IsVfxStageNodeId(nodeId); };
    m_graph->onSelectionChanged = [this](const std::vector<int>& selectedIds) {
        if (m_syncingGraph || !m_graph) {
            return;
        }
        std::uint32_t picked = 0U;
        for (const int id : selectedIds) {
            if (!IsVfxStageNodeId(id) && id > 0) {
                picked = static_cast<std::uint32_t>(id);
                break;
            }
        }
        if (picked != m_selectedModuleId) {
            m_selectedModuleId = picked;
            m_shownModuleId = picked;
            RebuildStackList();
            RebuildInspector();
        }
    };
    m_graph->onChanged = [this] {
        if (m_syncingGraph) {
            return;
        }
        SyncGraphToAsset();
    };

    auto graphBox = prism::vbox(0.0F);
    graphBox->add(MakeSectionHeader(std::move(graphHeader)));

    // Bottom pane: Compile Results header + diagnostics table.
    auto compileHeader = prism::hbox(6.0F);
    compileHeader->setPadding(prism::Margin(8.0F, 4.0F, 8.0F, 4.0F));
    m_lowerPanelTitle = prism::make<prism::Label>("Compile Results", prism::FontRole::Medium);
    compileHeader->add(m_lowerPanelTitle, CentreSlot());
    compileHeader->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});
    m_compileSummaryLabel = prism::make<prism::Label>("Ready", prism::FontRole::Small);
    m_compileSummaryLabel->setColor(prism::ThemeColor(&prism::Theme::textDim));
    compileHeader->add(m_compileSummaryLabel, CentreSlot());
    m_diagnosticsViewButton = prism::make<prism::Button>("Log", prism::Icon::None, prism::ButtonStyle::Flat);
    m_attributesViewButton = prism::make<prism::Button>("Debugger", prism::Icon::None, prism::ButtonStyle::Flat);
    m_profilerViewButton = prism::make<prism::Button>("Profiler", prism::Icon::None, prism::ButtonStyle::Flat);
    m_diagnosticsViewButton->setCheckable(true);
    m_attributesViewButton->setCheckable(true);
    m_profilerViewButton->setCheckable(true);
    m_diagnosticsViewButton->setTooltip("Show compiler diagnostics");
    m_attributesViewButton->setTooltip("Inspect and select live particles from the preview simulation");
    m_profilerViewButton->setTooltip("Record CPU and native GPU simulation timing, event readback and budget statistics");
    m_diagnosticsViewButton->onClick = [this] {
        if(m_diagnosticsOpen && !m_showAttributeSpreadsheet && !m_showProfiler){SetDiagnosticsOpen(false);return;}
        SetDiagnosticsOpen(true);
        m_showAttributeSpreadsheet = false;
        m_showProfiler = false;
        if (m_compileTable) m_compileTable->setVisible(true);
        if (m_attributeTable) m_attributeTable->setVisible(false);
        if (m_particleDetailsLabel) m_particleDetailsLabel->setVisible(false);
        if (m_vfxProfiler) m_vfxProfiler->setVisible(false);
        for (const auto& metric : m_vfxProfileMetrics) metric->setVisible(false);
        if (m_vfxProfilerTable) m_vfxProfilerTable->setVisible(false);
        if (m_lowerPanelTitle) m_lowerPanelTitle->setText("Compile Results");
        if (m_compileSummaryLabel) m_compileSummaryLabel->setVisible(true);
        if (m_diagnosticsViewButton) m_diagnosticsViewButton->setChecked(true);
        if (m_attributesViewButton) m_attributesViewButton->setChecked(false);
        if (m_profilerViewButton) m_profilerViewButton->setChecked(false);
        RebuildCompileTable();
    };
    m_attributesViewButton->onClick = [this] {
        if(m_diagnosticsOpen && m_showAttributeSpreadsheet){SetDiagnosticsOpen(false);return;}
        SetDiagnosticsOpen(true);
        m_showAttributeSpreadsheet = true;
        m_showProfiler = false;
        if (m_compileTable) m_compileTable->setVisible(false);
        if (m_attributeTable) m_attributeTable->setVisible(true);
        if (m_particleDetailsLabel) m_particleDetailsLabel->setVisible(true);
        if (m_vfxProfiler) m_vfxProfiler->setVisible(false);
        for (const auto& metric : m_vfxProfileMetrics) metric->setVisible(false);
        if (m_vfxProfilerTable) m_vfxProfilerTable->setVisible(false);
        if (m_lowerPanelTitle) m_lowerPanelTitle->setText("Particle Debugger");
        if (m_compileSummaryLabel) m_compileSummaryLabel->setVisible(true);
        if (m_diagnosticsViewButton) m_diagnosticsViewButton->setChecked(false);
        if (m_attributesViewButton) m_attributesViewButton->setChecked(true);
        if (m_profilerViewButton) m_profilerViewButton->setChecked(false);
    };
    m_profilerViewButton->onClick = [this] {
        if(m_diagnosticsOpen && m_showProfiler){SetDiagnosticsOpen(false);return;}
        SetDiagnosticsOpen(true);
        m_showAttributeSpreadsheet = false;
        m_showProfiler = true;
        if (m_compileTable) m_compileTable->setVisible(false);
        if (m_attributeTable) m_attributeTable->setVisible(false);
        if (m_particleDetailsLabel) m_particleDetailsLabel->setVisible(false);
        if (m_vfxProfiler) m_vfxProfiler->setVisible(true);
        for (const auto& metric : m_vfxProfileMetrics) metric->setVisible(true);
        if (m_compileSummaryLabel) m_compileSummaryLabel->setVisible(false);
        if (m_vfxProfilerTable) m_vfxProfilerTable->setVisible(true);
        if (m_lowerPanelTitle) m_lowerPanelTitle->setText("VFX Profiler");
        if (m_diagnosticsViewButton) m_diagnosticsViewButton->setChecked(false);
        if (m_attributesViewButton) m_attributesViewButton->setChecked(false);
        if (m_profilerViewButton) m_profilerViewButton->setChecked(true);
    };
    // Keep all three views selectable at the lower panel's 220px minimum width.
    // The title and compile status belong on a separate row, rather than pushing tabs offscreen.
    auto viewSwitcher = prism::hbox(4.0F);
    viewSwitcher->setPadding(prism::Margin(4.0F, 2.0F, 4.0F, 2.0F));
    viewSwitcher->add(m_diagnosticsViewButton, prism::Slot{1.0F});
    viewSwitcher->add(m_attributesViewButton, prism::Slot{1.0F});
    viewSwitcher->add(m_profilerViewButton, prism::Slot{1.0F});
    m_diagnosticsViewButton->setChecked(true);
    m_attributesViewButton->setChecked(false);
    m_profilerViewButton->setChecked(false);

    m_compileTable = prism::make<prism::TableView>();
    m_compileTable->addColumn(prism::TableColumn{"sev", "Severity", 80.0F});
    m_compileTable->addColumn(prism::TableColumn{"emitter", "Emitter", 120.0F});
    m_compileTable->addColumn(prism::TableColumn{"module", "Module ID", 80.0F});
    m_compileTable->addColumn(prism::TableColumn{"msg", "Message", 420.0F, 120.0F, true, true});
    m_compileTable->setFitColumns(true);
    m_compileTable->cellText = [this](const int row, const int col) -> std::string {
        const Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
        if (session == nullptr || row < 0 || static_cast<std::size_t>(row) >= session->compileMessages.size()) {
            return {};
        }
        const VFX::ParticleCompileMessage& msg = session->compileMessages[static_cast<std::size_t>(row)];
        switch (col) {
            case 0:
                return msg.severity == VFX::ParticleCompileMessage::Severity::Error ? "ERROR" : "Warning";
            case 1:
                if (msg.emitterIndex < session->system.emitters.size()) {
                    return session->system.emitters[msg.emitterIndex].name;
                }
                return "#" + std::to_string(msg.emitterIndex);
            case 2:
                return msg.moduleId != 0U ? std::to_string(msg.moduleId) : std::string("Stage");
            default:
                return msg.text;
        }
    };
    m_compileTable->onSelect = [this](const std::vector<int>& rows) {
        Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
        if (session == nullptr || rows.empty()) {
            return;
        }
        const int r = rows.front();
        if (r < 0 || static_cast<std::size_t>(r) >= session->compileMessages.size()) {
            return;
        }
        const VFX::ParticleCompileMessage& msg = session->compileMessages[static_cast<std::size_t>(r)];
        if (msg.emitterIndex < session->system.emitters.size() && session->selectedEmitter != msg.emitterIndex) {
            session->selectedEmitter = msg.emitterIndex;
            m_shownEmitterIndex = msg.emitterIndex;
            RebuildGraphFromAsset();
            if (m_graph) {
                m_graph->frameAll();
            }
            RebuildEmittersList();
        }
        if (msg.moduleId != 0U) {
            SelectModuleId(msg.moduleId);
            if (m_graph) {
                m_graph->frameSelection();
            }
        } else if (m_graph) {
            m_graph->select(kVfxStageNodeRender);
            m_graph->frameSelection();
        }
    };

    m_attributeTable = prism::make<prism::TableView>();
    const std::array<prism::TableColumn, 21> attributeColumns{{
        {"particle", "Particle", 76.0F, 56.0F, true, true},
        {"id", "ID", 82.0F, 60.0F, true, true},
        {"px", "Position X", 92.0F, 70.0F, true, true},
        {"py", "Position Y", 92.0F, 70.0F, true, true},
        {"pz", "Position Z", 92.0F, 70.0F, true, true},
        {"vx", "Velocity X", 92.0F, 70.0F, true, true},
        {"vy", "Velocity Y", 92.0F, 70.0F, true, true},
        {"vz", "Velocity Z", 92.0F, 70.0F, true, true},
        {"age", "Age", 78.0F, 60.0F, true, true},
        {"lifetime", "Lifetime", 86.0F, 64.0F, true, true},
        {"normalized_age", "Age %", 76.0F, 60.0F, true, true},
        {"size_x", "Size X", 78.0F, 60.0F, true, true},
        {"size_y", "Size Y", 78.0F, 60.0F, true, true},
        {"rotation", "Rotation", 86.0F, 64.0F, true, true},
        {"spin", "Spin", 78.0F, 60.0F, true, true},
        {"frame", "Frame", 72.0F, 56.0F, true, true},
        {"mass", "Mass", 72.0F, 56.0F, true, true},
        {"red", "Red", 68.0F, 52.0F, true, true},
        {"green", "Green", 68.0F, 52.0F, true, true},
        {"blue", "Blue", 68.0F, 52.0F, true, true},
        {"alpha", "Alpha", 68.0F, 52.0F, true, true},
    }};
    for (const prism::TableColumn& column : attributeColumns) {
        m_attributeTable->addColumn(column);
    }
    m_attributeTable->cellText = [this](const int row, const int column) -> std::string {
        const Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
        if (session == nullptr || row < 0 || column < 0 || column >= 21 ||
            session->selectedEmitter >= session->system.emitters.size()) {
            return {};
        }
        const VFX::VfxInstance* const instance =
            session->previewWorld.TryGetInstance(session->previewHandle);
        if (instance == nullptr || session->selectedEmitter >= instance->GetEmitterCount()) {
            return {};
        }
        const VFX::VfxEmitterState& state = instance->GetEmitterState(session->selectedEmitter);
        const std::size_t particle = static_cast<std::size_t>(row);
        if (particle >= state.liveCount) {
            return {};
        }
        const auto scalarCell = [](const float value) {
            char buffer[32];
            std::snprintf(buffer, sizeof(buffer), "%.4g", static_cast<double>(value));
            return std::string(buffer);
        };
        const auto floatCell = [particle, &scalarCell](const std::vector<float>& values) {
            return particle < values.size() ? scalarCell(values[particle]) : std::string("—");
        };
        switch (column) {
            case 0: return std::to_string(particle);
            case 1: return particle < state.id.size() ? std::to_string(state.id[particle]) : "—";
            case 2: return floatCell(state.posX);
            case 3: return floatCell(state.posY);
            case 4: return floatCell(state.posZ);
            case 5: return floatCell(state.velX);
            case 6: return floatCell(state.velY);
            case 7: return floatCell(state.velZ);
            case 8: return floatCell(state.age);
            case 9: return floatCell(state.lifetime);
            case 10:
                if (particle >= state.age.size() || particle >= state.lifetime.size() ||
                    state.lifetime[particle] <= 0.0F) return "—";
                return scalarCell(std::clamp(
                    state.age[particle] / state.lifetime[particle], 0.0F, 1.0F));
            case 11: return floatCell(state.sizeX);
            case 12: return floatCell(state.sizeY);
            case 13: return floatCell(state.rotation);
            case 14: return floatCell(state.spin);
            case 15: return floatCell(state.frame);
            case 16: return floatCell(state.mass);
            case 17: return floatCell(state.colR);
            case 18: return floatCell(state.colG);
            case 19: return floatCell(state.colB);
            case 20: return floatCell(state.colA);
            default: return {};
        }
    };
    m_attributeTable->onSelect = [this](const std::vector<int>& rows) {
        if (m_syncingParticleSelection) {
            return;
        }
        const Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
        if (session == nullptr || rows.empty()) {
            m_selectedParticleId.reset();
            if (m_particleDetailsLabel) {
                m_particleDetailsLabel->setText("Select a particle to inspect its live attributes.");
            }
            return;
        }
        const VFX::VfxInstance* const instance =
            session->previewWorld.TryGetInstance(session->previewHandle);
        const int row = rows.front();
        if (instance == nullptr || row < 0 ||
            session->selectedEmitter >= instance->GetEmitterCount()) {
            m_selectedParticleId.reset();
            return;
        }
        const VFX::VfxEmitterState& state = instance->GetEmitterState(session->selectedEmitter);
        const std::size_t particle = static_cast<std::size_t>(row);
        if (particle >= state.liveCount || particle >= state.id.size()) {
            m_selectedParticleId.reset();
            return;
        }
        m_selectedParticleId = state.id[particle];
        m_particleSelectionEmitter = session->selectedEmitter;
        if (m_particleDetailsLabel) {
            m_particleDetailsLabel->setText(
                "Selected particle ID " + std::to_string(*m_selectedParticleId) +
                "  |  Slot " + std::to_string(particle));
        }
    };
    m_attributeTable->setRowCount(0);
    m_attributeTable->setVisible(false);

    m_particleDetailsLabel = prism::make<prism::TextBlock>(
        "Select a particle to inspect its live attributes.", prism::FontRole::Small);
    m_particleDetailsLabel->setColor(prism::ThemeColor(&prism::Theme::textDim));
    m_particleDetailsLabel->setVisible(false);

    m_vfxProfiler = prism::make<prism::Profiler>();
    m_vfxProfiler->setVisible(false);
    m_vfxProfileMetrics.clear();
    for (const auto* initial : {"CPU tick: —", "GPU sim: pending", "GPU sample: —", "Event readback: —", "Particle budget: —"}) {
        auto metric = prism::make<prism::Label>(initial, prism::FontRole::Small);
        metric->setColor(prism::ThemeColor(&prism::Theme::textDim));
        metric->setVisible(false);
        m_vfxProfileMetrics.push_back(std::move(metric));
    }

    m_vfxProfilerTable = prism::make<prism::TableView>();
    m_vfxProfilerTable->addColumn(prism::TableColumn{"emitter", "Emitter", 150.0F, 90.0F, true, true});
    m_vfxProfilerTable->addColumn(prism::TableColumn{"live", "CPU live", 70.0F});
    m_vfxProfilerTable->addColumn(prism::TableColumn{"capacity", "Authored cap", 92.0F});
    m_vfxProfilerTable->addColumn(prism::TableColumn{"cpu_ms", "CPU ms", 80.0F});
    m_vfxProfilerTable->addColumn(prism::TableColumn{"cpu_share", "CPU %", 75.0F});
    m_vfxProfilerTable->cellText = [this](const int row, const int column) -> std::string {
        const Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
        if (session == nullptr || row < 0) {
            return {};
        }
        const std::size_t emitterIndex = static_cast<std::size_t>(row);
        const VFX::VfxInstance* const instance =
            session->previewWorld.TryGetInstance(session->previewHandle);
        const std::size_t emitterCount =
            instance != nullptr ? instance->GetEmitterCount() : session->system.emitters.size();
        if (emitterIndex >= emitterCount) {
            return {};
        }
        std::size_t liveCount = 0U;
        std::uint32_t capacity = 0U;
        if (instance != nullptr) {
            liveCount = instance->GetEmitterState(emitterIndex).liveCount;
            capacity = instance->GetProgram(emitterIndex).maxParticles;
        } else {
            capacity = session->system.emitters[emitterIndex].maxParticles;
        }
        const bool hasCpuSample = emitterIndex < session->lastEmitterCpuMs.size();
        const float cpuMs = hasCpuSample ? session->lastEmitterCpuMs[emitterIndex] : 0.0F;
        float totalCpuMs = 0.0F;
        for (const float value : session->lastEmitterCpuMs) totalCpuMs += value;
        const auto format = [](const char* pattern, const double value) {
            char buffer[32];
            std::snprintf(buffer, sizeof(buffer), pattern, value);
            return std::string(buffer);
        };
        switch (column) {
            case 0:
                return instance != nullptr ? instance->GetProgram(emitterIndex).emitterName
                                           : session->system.emitters[emitterIndex].name;
            case 1: return std::to_string(liveCount);
            case 2: return std::to_string(capacity);
            case 3: return hasCpuSample ? format("%.3f", static_cast<double>(cpuMs)) : std::string("—");
            case 4: return hasCpuSample && totalCpuMs > 0.0F
                                ? format("%.1f", static_cast<double>(cpuMs / totalCpuMs * 100.0F))
                                : std::string("—");
            default: return {};
        }
    };
    m_vfxProfilerTable->setRowCount(0);
    m_vfxProfilerTable->setVisible(false);

    auto compileBox = prism::vbox(0.0F);
    compileBox->add(viewSwitcher);
    compileBox->add(MakeSectionHeader(std::move(compileHeader)));
    auto body=prism::vbox(0.F);
    body->add(m_particleDetailsLabel);
    body->add(m_compileTable, prism::Slot{1.0F});
    body->add(m_attributeTable, prism::Slot{1.0F});
    for (const auto& metric : m_vfxProfileMetrics) body->add(metric);
    body->add(m_vfxProfiler, prism::Slot{1.0F});
    body->add(m_vfxProfilerTable);
    auto drawer=prism::make<prism::SizeBox>();
    drawer->setHeightOverride(245.F);drawer->setContent(body);
    m_diagnosticsBody=drawer;
    drawer->setVisible(false);
    compileBox->add(drawer);

    // The lower workspace pairs the module stack with diagnostics. Both are views over the
    // same session/asset; the graph remains authoritative for execution order and connections.
    auto stackHeader = prism::hbox(6.0F);
    stackHeader->setPadding(prism::Margin(8.0F, 4.0F, 8.0F, 4.0F));
    stackHeader->add(prism::make<prism::Label>("Emitter Stack", prism::FontRole::Medium), CentreSlot());
    stackHeader->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});
    stackHeader->add(prism::make<prism::Label>("Execution order", prism::FontRole::Small), CentreSlot());
    m_stackScroll = prism::make<prism::ScrollBox>();
    m_stackScroll->setFitContentWidth(true);
    auto stackBox = prism::vbox(0.0F);
    stackBox->add(MakeSectionHeader(std::move(stackHeader)));
    stackBox->add(m_stackScroll, prism::Slot{1.0F});

    m_graphPane=m_graph;
    m_stackPane=Panel(stackBox);
    m_stackPane->setVisible(false);
    graphBox->add(m_graphPane,prism::Slot{1.F});
    graphBox->add(m_stackPane,prism::Slot{1.F});
    m_lowerSplit=Panel(compileBox);
    graphBox->add(m_lowerSplit);
    return Panel(graphBox);
}

prism::Ref<prism::Widget> EditorVfxEditor::BuildRightColumn() {
    // Top pane: Inspector. Bottom pane: User Parameters (+ Add).
    auto inspectorHeader = prism::hbox(4.0F);
    inspectorHeader->setPadding(prism::Margin(8.0F, 4.0F, 8.0F, 4.0F));
    auto inspectorTitle = prism::make<prism::Label>("Inspector", prism::FontRole::Medium);
    inspectorHeader->add(inspectorTitle, CentreSlot());

    m_inspectorScroll = prism::make<prism::ScrollBox>();
    m_inspectorScroll->setFitContentWidth(true);
    auto inspectorBox = prism::vbox(0.0F);
    inspectorBox->add(MakeSectionHeader(std::move(inspectorHeader)));
    inspectorBox->add(m_inspectorScroll, prism::Slot{1.0F});

    auto paramsHeader = prism::hbox(4.0F);
    paramsHeader->setPadding(prism::Margin(8.0F, 4.0F, 6.0F, 4.0F));
    auto paramsTitle = prism::make<prism::Label>("User Parameters", prism::FontRole::Medium);
    paramsHeader->add(paramsTitle, CentreSlot());
    paramsHeader->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});
    auto addParamBtn = prism::make<prism::Button>("Add", prism::Icon::Plus, prism::ButtonStyle::Default);
    addParamBtn->onClick = [this] {
        m_editor.EditVfxSystem([](Asset::ParticleSystemAsset& sys) {
            if (sys.parameters.size() >= Asset::kMaximumParticleUserParameters) {
                return;
            }
            Asset::ParticleUserParameter param{};
            param.name = MakeUniqueParameterName(sys, "Param");
            param.type = Asset::ParticleUserParameterType::Float;
            param.value = Math::Vector3{1.0F, 0.0F, 0.0F};
            param.alpha = 1.0F;
            sys.parameters.push_back(std::move(param));
        });
    };
    paramsHeader->add(addParamBtn, CentreSlot());

    m_parametersScroll = prism::make<prism::ScrollBox>();
    m_parametersScroll->setFitContentWidth(true);
    auto paramsBox = prism::vbox(0.0F);
    paramsBox->add(MakeSectionHeader(std::move(paramsHeader)));
    paramsBox->add(m_parametersScroll, prism::Slot{1.0F});

    auto right=prism::vbox(2.F);
    right->add(Panel(inspectorBox),prism::Slot{4.F});
    right->add(Panel(paramsBox),prism::Slot{1.F});
    return right;
}

void EditorVfxEditor::ShowAddEmitterMenu(const prism::Rect anchor) {
    std::vector<prism::MenuItem> items;
    static constexpr std::array<std::pair<VFX::ParticleTemplateKind, const char*>, 5> kTemplates{{
        {VFX::ParticleTemplateKind::Empty, "Empty Emitter"},
        {VFX::ParticleTemplateKind::Fountain, "Fountain Preset"},
        {VFX::ParticleTemplateKind::Sparks, "Sparks Preset"},
        {VFX::ParticleTemplateKind::Fire, "Fire Preset"},
        {VFX::ParticleTemplateKind::Smoke, "Smoke Preset"},
    }};
    for (const auto& [kind, label] : kTemplates) {
        items.push_back(prism::MenuItem::Item(label, [this, kind] {
            m_editor.EditVfxSystem([this, kind](Asset::ParticleSystemAsset& sys) {
                if (sys.emitters.size() >= Asset::kMaximumParticleEmitters) {
                    return;
                }
                Asset::ParticleSystemAsset tpl = VFX::CreateParticleTemplate(kind);
                if (tpl.emitters.empty()) {
                    return;
                }
                Asset::ParticleEmitterAsset em = std::move(tpl.emitters.front());
                em.name = MakeUniqueEmitterName(sys, em.name.empty() ? "Emitter" : em.name);
                std::uint32_t nextId = NextFreeModuleIdInSystem(sys);
                for (auto* stageVec : {&em.emitterUpdate, &em.particleSpawn, &em.particleUpdate, &em.render, &em.detached}) {
                    for (Asset::ParticleModule& mod : *stageVec) {
                        mod.id = nextId++;
                    }
                }
                sys.emitters.push_back(std::move(em));
                if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                    s->selectedEmitter = sys.emitters.size() - 1U;
                }
                m_selectedModuleId = 0U;
            });
        }, "", prism::Icon::Light));
    }
    prism::showMenu(std::move(items), anchor, prism::PopupPlacement::Below);
}

void EditorVfxEditor::RebuildSystemOverview() {
    if (!m_hierarchyTree) {
        return;
    }
    m_hierarchyModuleSelection.clear();
    const Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
    if (session == nullptr) {
        m_hierarchyTree->clear();
        return;
    }

    m_hierarchyTree->clear();
    int nextModuleNodeId = std::numeric_limits<int>::max();
    const std::string systemName = session->path.stem().empty()
                                       ? "Particle System"
                                       : session->path.stem().string();
    prism::TreeNode* const root = m_hierarchyTree->addNode(nullptr, systemName, prism::Icon::VfxGraph, -500);
    root->toggles = false;
    root->expanded = true;

    const auto addStage = [this, &nextModuleNodeId](prism::TreeNode* emitterNode, const std::size_t emitterIndex,
                                 const std::size_t stageIndex, const char* label, prism::Icon stageIcon,
                                 const std::vector<Asset::ParticleModule>& modules) {
        const int stageId = -2000 - static_cast<int>(emitterIndex * 5U + stageIndex);
        prism::TreeNode* const stageNode = m_hierarchyTree->addNode(
            emitterNode, label, stageIcon, stageId);
        stageNode->toggles = false;
        stageNode->badge = std::to_string(modules.size());
        stageNode->expanded = false;
        for (const Asset::ParticleModule& module : modules) {
            const Asset::ParticleModuleDescriptor* const descriptor =
                Asset::FindParticleModuleDescriptor(module.type);
            const std::string moduleName = descriptor != nullptr
                                               ? std::string(descriptor->displayName)
                                               : "Unknown Module";
            if (module.id == 0U || module.id > static_cast<std::uint32_t>(std::numeric_limits<int>::max())) {
                continue;
            }
            const int moduleNodeId = nextModuleNodeId--;
            m_hierarchyModuleSelection.emplace(moduleNodeId, std::pair{emitterIndex, module.id});
            prism::TreeNode* const moduleNode = m_hierarchyTree->addNode(
                stageNode, moduleName, prism::Icon::VfxGraph, moduleNodeId);
            moduleNode->toggles = false;
            moduleNode->badge = module.enabled ? ("#" + std::to_string(module.id))
                                               : ("OFF  #" + std::to_string(module.id));
        }
    };

    for (std::size_t i = 0U; i < session->system.emitters.size(); ++i) {
        const Asset::ParticleEmitterAsset& emitter = session->system.emitters[i];
        const std::string emitterName = emitter.name.empty()
                                            ? ("Emitter " + std::to_string(i + 1U))
                                            : emitter.name;
        prism::TreeNode* const emitterNode = m_hierarchyTree->addNode(
            root, emitterName, prism::Icon::NodeEmitter, -1 - static_cast<int>(i));
        emitterNode->toggles = false;
        emitterNode->badge = emitter.enabled ? "ON" : "OFF";
        emitterNode->expanded = i == session->selectedEmitter;
        addStage(emitterNode, i, 0U, "Emitter Update", prism::Icon::NodeTick, emitter.emitterUpdate);
        addStage(emitterNode, i, 1U, "Particle Spawn", prism::Icon::NodeSpawn, emitter.particleSpawn);
        addStage(emitterNode, i, 2U, "Particle Update", prism::Icon::NodeLoop, emitter.particleUpdate);
        addStage(emitterNode, i, 3U, "Render", prism::Icon::Shaded, emitter.render);
        addStage(emitterNode, i, 4U, "Detached", prism::Icon::NodeBranch, emitter.detached);
    }

    int selectedId = -1 - static_cast<int>(session->selectedEmitter);
    if (m_selectedModuleId != 0U) {
        for (const auto& [nodeId, selection] : m_hierarchyModuleSelection) {
            if (selection.first == session->selectedEmitter && selection.second == m_selectedModuleId) {
                selectedId = nodeId;
                break;
            }
        }
    }
    m_hierarchyTree->setSelection({selectedId});
    m_hierarchyTree->refresh();
}

void EditorVfxEditor::RebuildEmittersList() {
    if (!m_emittersScroll) {
        return;
    }
    Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
    if (session == nullptr) {
        return;
    }
    auto list = prism::vbox(4.0F);
    list->setPadding(prism::Margin(6.0F));

    for (std::size_t i = 0U; i < session->system.emitters.size(); ++i) {
        const Asset::ParticleEmitterAsset& emitter = session->system.emitters[i];
        const bool selected = (i == session->selectedEmitter);
        const bool solo = (session->soloEmitter.has_value() && *session->soloEmitter == i);

        auto card = prism::make<prism::Border>();
        card->setRadius(5.0F);
        card->setBackground(selected ? prism::ThemeColor(&prism::Theme::rowSelected)
                                     : prism::ThemeColor(&prism::Theme::panel));
        card->setBorder(selected ? prism::ThemeColor(&prism::Theme::highlight)
                                 : prism::ThemeColor(&prism::Theme::border),
                        prism::Margin(1.0F));
        card->setPadding(prism::Margin(6.0F, 4.0F, 6.0F, 4.0F));

        auto topRow = prism::hbox(4.0F);

        auto enToggle = prism::make<prism::CheckBox>("", emitter.enabled);
        enToggle->setTooltip("Enable or disable this emitter");
        enToggle->onChange = [this, i](const bool v) {
            m_editor.EditVfxSystem([i, v](Asset::ParticleSystemAsset& sys) {
                if (i < sys.emitters.size()) {
                    sys.emitters[i].enabled = v;
                }
            });
        };
        topRow->add(enToggle, CentreSlot());

        auto selectBtn = prism::make<prism::Button>(
            emitter.name.empty() ? ("Emitter " + std::to_string(i + 1U)) : emitter.name,
            prism::Icon::Light,
            selected ? prism::ButtonStyle::Primary : prism::ButtonStyle::Flat);
        selectBtn->onClick = [this, i] {
            if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                if (s->selectedEmitter != i) {
                    s->selectedEmitter = i;
                    m_selectedModuleId = 0U;
                }
            }
        };
        topRow->add(selectBtn, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});

        auto soloBtn = prism::make<prism::Button>("S", prism::Icon::None,
                                                  solo ? prism::ButtonStyle::Primary : prism::ButtonStyle::Toolbar);
        soloBtn->setTooltip("Solo this emitter in the preview");
        soloBtn->onClick = [this, i] {
            if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                if (s->soloEmitter.has_value() && *s->soloEmitter == i) {
                    s->soloEmitter.reset();
                } else {
                    s->soloEmitter = i;
                }
                static_cast<void>(m_editor.RequestCompileVfxEditor());
            }
        };
        topRow->add(soloBtn, CentreSlot());
        auto upBtn = prism::make<prism::Button>("", prism::Icon::ChevronUp, prism::ButtonStyle::Flat);
        upBtn->setTooltip("Move emitter up");
        upBtn->setEnabled(i > 0U);
        upBtn->onClick = [this, i] {
            m_editor.EditVfxSystem([this, i](Asset::ParticleSystemAsset& sys) {
                if (i > 0U && i < sys.emitters.size()) {
                    std::swap(sys.emitters[i - 1U], sys.emitters[i]);
                    if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                        s->selectedEmitter = i - 1U;
                    }
                }
            });
        };
        auto downBtn = prism::make<prism::Button>("", prism::Icon::ChevronDown, prism::ButtonStyle::Flat);
        downBtn->setTooltip("Move emitter down");
        downBtn->setEnabled(i + 1U < session->system.emitters.size());
        downBtn->onClick = [this, i] {
            m_editor.EditVfxSystem([this, i](Asset::ParticleSystemAsset& sys) {
                if (i + 1U < sys.emitters.size()) {
                    std::swap(sys.emitters[i], sys.emitters[i + 1U]);
                    if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                        s->selectedEmitter = i + 1U;
                    }
                }
            });
        };
        auto dupBtn = prism::make<prism::Button>("", prism::Icon::Duplicate, prism::ButtonStyle::Flat);
        dupBtn->setTooltip("Duplicate emitter");
        dupBtn->onClick = [this, i] {
            m_editor.EditVfxSystem([this, i](Asset::ParticleSystemAsset& sys) {
                if (i >= sys.emitters.size() || sys.emitters.size() >= Asset::kMaximumParticleEmitters) {
                    return;
                }
                Asset::ParticleEmitterAsset copy = sys.emitters[i];
                copy.name = MakeUniqueEmitterName(sys, copy.name + "_Copy");
                std::unordered_map<std::uint32_t, std::uint32_t> idRemap;
                std::uint32_t nextId = NextFreeModuleIdInSystem(sys);
                for (auto* stageVec : {&copy.emitterUpdate, &copy.particleSpawn, &copy.particleUpdate, &copy.render, &copy.detached}) {
                    for (Asset::ParticleModule& mod : *stageVec) {
                        const std::uint32_t newId = nextId++;
                        idRemap[mod.id] = newId;
                        mod.id = newId;
                    }
                }
                for (Asset::ParticleMathNode& mathNode : copy.mathNodes) {
                    const std::uint32_t newId = nextId++;
                    idRemap[mathNode.id] = newId;
                    mathNode.id = newId;
                }
                const auto remapId = [&idRemap](std::uint32_t& id) {
                    if (id != 0U) {
                        if (const auto it = idRemap.find(id); it != idRemap.end()) {
                            id = it->second;
                        }
                    }
                };
                for (auto* stageVec : {&copy.emitterUpdate, &copy.particleSpawn, &copy.particleUpdate, &copy.render, &copy.detached}) {
                    for (Asset::ParticleModule& mod : *stageVec) {
                        for (auto& [pin, in] : mod.floats) {
                            remapId(in.wireNode);
                        }
                        for (auto& [pin, in] : mod.vectors) {
                            remapId(in.wireNode);
                        }
                    }
                }
                for (Asset::ParticleMathNode& mathNode : copy.mathNodes) {
                    for (std::uint32_t& inputId : mathNode.inputs) {
                        remapId(inputId);
                    }
                }
                for (Asset::ParticleDetachedLink& link : copy.detachedLinks) {
                    remapId(link.fromModuleId);
                    remapId(link.toModuleId);
                }
                sys.emitters.insert(sys.emitters.begin() + static_cast<std::ptrdiff_t>(i + 1U), std::move(copy));
                if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                    s->selectedEmitter = i + 1U;
                }
                m_selectedModuleId = 0U;
            });
        };
        auto delBtn = prism::make<prism::Button>("", prism::Icon::Trash, prism::ButtonStyle::Flat);
        delBtn->setTooltip("Delete emitter");
        delBtn->setEnabled(session->system.emitters.size() > 1U);
        delBtn->onClick = [this, i] {
            m_editor.EditVfxSystem([this, i](Asset::ParticleSystemAsset& sys) {
                if (sys.emitters.size() <= 1U || i >= sys.emitters.size()) {
                    return;
                }
                sys.emitters.erase(sys.emitters.begin() + static_cast<std::ptrdiff_t>(i));
                if (Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                    if (s->selectedEmitter >= sys.emitters.size()) {
                        s->selectedEmitter = sys.emitters.size() - 1U;
                    }
                    if (s->soloEmitter.has_value() && *s->soloEmitter >= sys.emitters.size()) {
                        s->soloEmitter.reset();
                    }
                }
                m_selectedModuleId = 0U;
            });
        };

        topRow->add(upBtn, CentreSlot());
        topRow->add(downBtn, CentreSlot());
        topRow->add(dupBtn, CentreSlot());
        topRow->add(delBtn, CentreSlot());
        card->setChild(topRow);
        list->add(card);
    }

    m_emittersScroll->setContent(prism::make<FitWidth>(list));
}

void EditorVfxEditor::RebuildStackList() {
    if (!m_stackScroll) {
        return;
    }
    Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
    if (session == nullptr || session->selectedEmitter >= session->system.emitters.size()) {
        m_stackScroll->setContent(prism::make<prism::Label>("No emitter selected.", prism::FontRole::Small));
        return;
    }

    const std::size_t emitterIndex = session->selectedEmitter;
    const Asset::ParticleEmitterAsset& emitter = session->system.emitters[emitterIndex];
    auto list = prism::vbox(3.0F);
    list->setPadding(prism::Margin(6.0F));

    const auto addStage = [this, &list, emitterIndex](
                              const char* stageName,
                              const std::vector<Asset::ParticleModule>& modules,
                              const bool allowReorder) {
        if (modules.empty()) {
            return;
        }
        auto header = prism::hbox();
        auto label = prism::make<prism::Label>(stageName, prism::FontRole::Small);
        label->setColor(prism::ThemeColor(&prism::Theme::textDim));
        header->add(label, CentreSlot());
        header->add(prism::make<prism::Spacer>(), prism::Slot{1.0F});
        header->add(prism::make<prism::Label>(std::to_string(modules.size()), prism::FontRole::Mono), CentreSlot());
        list->add(MakeSectionHeader(std::move(header)));

        for (std::size_t moduleIndex = 0U; moduleIndex < modules.size(); ++moduleIndex) {
            const Asset::ParticleModule& module = modules[moduleIndex];
            const Asset::ParticleModuleDescriptor* const descriptor =
                Asset::FindParticleModuleDescriptor(module.type);
            const std::string moduleName = descriptor != nullptr
                                               ? std::string(descriptor->displayName)
                                               : "Unknown Module";
            auto row = prism::hbox(4.0F);
            row->setPadding(prism::Margin(2.0F, 1.0F, 2.0F, 1.0F));

            auto enabled = prism::make<prism::CheckBox>("", module.enabled);
            enabled->setTooltip("Enable or disable this module");
            enabled->onChange = [this, emitterIndex, moduleId = module.id](const bool value) {
                m_editor.EditVfxSystem([emitterIndex, moduleId, value](Asset::ParticleSystemAsset& system) {
                    if (emitterIndex >= system.emitters.size()) {
                        return;
                    }
                    Asset::ParticleEmitterAsset& target = system.emitters[emitterIndex];
                    const auto setEnabled = [moduleId, value](std::vector<Asset::ParticleModule>& stage) {
                        for (Asset::ParticleModule& candidate : stage) {
                            if (candidate.id == moduleId) {
                                candidate.enabled = value;
                                return;
                            }
                        }
                    };
                    setEnabled(target.emitterUpdate);
                    setEnabled(target.particleSpawn);
                    setEnabled(target.particleUpdate);
                    setEnabled(target.render);
                    setEnabled(target.detached);
                });
            };
            row->add(enabled, CentreSlot());

            const bool selected = module.id == m_selectedModuleId;
            auto select = prism::make<prism::Button>(
                moduleName, prism::Icon::VfxGraph,
                selected ? prism::ButtonStyle::Primary : prism::ButtonStyle::Flat);
            select->setTooltip(descriptor != nullptr ? std::string(descriptor->description)
                                                     : "Unknown VFX module");
            select->onClick = [this, moduleId = module.id] {
                SelectModuleId(moduleId);
                if (m_graph) {
                    m_graph->frameSelection();
                }
            };
            row->add(select, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});

            if (allowReorder) {
                auto moveUp = prism::make<prism::Button>("", prism::Icon::ChevronUp, prism::ButtonStyle::Flat);
                moveUp->setTooltip("Move module earlier in this stage");
                moveUp->setEnabled(moduleIndex > 0U);
                moveUp->onClick = [this, emitterIndex, moduleId = module.id]() {
                    m_editor.EditVfxSystem([emitterIndex, moduleId](Asset::ParticleSystemAsset& system) {
                        if (emitterIndex >= system.emitters.size()) {
                            return;
                        }
                        Asset::ParticleEmitterAsset& target = system.emitters[emitterIndex];
                        for (auto* stage : {&target.emitterUpdate, &target.particleSpawn,
                                            &target.particleUpdate, &target.render}) {
                            const auto it = std::find_if(stage->begin(), stage->end(),
                                [moduleId](const Asset::ParticleModule& candidate) { return candidate.id == moduleId; });
                            if (it != stage->end() && it != stage->begin()) {
                                std::iter_swap(it, std::prev(it));
                                return;
                            }
                        }
                    });
                };
                auto moveDown = prism::make<prism::Button>("", prism::Icon::ChevronDown, prism::ButtonStyle::Flat);
                moveDown->setTooltip("Move module later in this stage");
                moveDown->setEnabled(moduleIndex + 1U < modules.size());
                moveDown->onClick = [this, emitterIndex, moduleId = module.id]() {
                    m_editor.EditVfxSystem([emitterIndex, moduleId](Asset::ParticleSystemAsset& system) {
                        if (emitterIndex >= system.emitters.size()) {
                            return;
                        }
                        Asset::ParticleEmitterAsset& target = system.emitters[emitterIndex];
                        for (auto* stage : {&target.emitterUpdate, &target.particleSpawn,
                                            &target.particleUpdate, &target.render}) {
                            const auto it = std::find_if(stage->begin(), stage->end(),
                                [moduleId](const Asset::ParticleModule& candidate) { return candidate.id == moduleId; });
                            if (it != stage->end() && std::next(it) != stage->end()) {
                                std::iter_swap(it, std::next(it));
                                return;
                            }
                        }
                    });
                };
                row->add(moveUp, CentreSlot());
                row->add(moveDown, CentreSlot());
            }

            auto idLabel = prism::make<prism::Label>("#" + std::to_string(module.id), prism::FontRole::Mono);
            idLabel->setColor(prism::ThemeColor(&prism::Theme::textDim));
            row->add(idLabel, CentreSlot());
            list->add(row);
        }
    };

    addStage("EMITTER UPDATE", emitter.emitterUpdate, true);
    addStage("PARTICLE SPAWN", emitter.particleSpawn, true);
    addStage("PARTICLE UPDATE", emitter.particleUpdate, true);
    addStage("RENDER", emitter.render, true);
    addStage("DETACHED", emitter.detached, false);

    if (emitter.emitterUpdate.empty() && emitter.particleSpawn.empty() &&
        emitter.particleUpdate.empty() && emitter.render.empty() && emitter.detached.empty()) {
        auto empty = prism::make<prism::Label>("This emitter has no modules yet. Add modules from the PRISM graph.",
                                               prism::FontRole::Small);
        empty->setColor(prism::ThemeColor(&prism::Theme::textDim));
        list->add(empty);
    }

    m_stackScroll->setContent(prism::make<FitWidth>(list));
}

void EditorVfxEditor::RebuildParametersList() {
    if (!m_parametersScroll) {
        return;
    }
    Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
    if (session == nullptr) {
        return;
    }
    auto list = prism::vbox(4.0F);
    list->setPadding(prism::Margin(6.0F));

    if (session->system.parameters.empty()) {
        auto emptyLabel = prism::make<prism::Label>(
            "No user parameters.\nClick + Add to expose a parameter to scripts and modules.",
            prism::FontRole::Small);
        emptyLabel->setColor(prism::ThemeColor(&prism::Theme::textDim));
        list->add(emptyLabel);
    }

    for (std::size_t i = 0U; i < session->system.parameters.size(); ++i) {
        const Asset::ParticleUserParameter& param = session->system.parameters[i];
        auto card = prism::make<prism::Border>();
        card->setRadius(5.0F);
        card->setBackground(prism::ThemeColor(&prism::Theme::panel));
        card->setBorder(prism::ThemeColor(&prism::Theme::border), prism::Margin(1.0F));
        card->setPadding(prism::Margin(6.0F, 4.0F, 6.0F, 4.0F));

        auto col = prism::vbox(3.0F);
        auto topRow = prism::hbox(4.0F);

        auto nameField = prism::make<prism::TextInput>(param.name, "Name");
        nameField->onCommit = [this, i](const std::string& newName) {
            if (newName.empty()) return;
            m_editor.EditVfxSystem([i, newName](Asset::ParticleSystemAsset& sys) {
                static_cast<void>(RenameVfxUserParameter(sys, i, newName));
            });
        };
        topRow->add(nameField, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});

        auto typeCombo = prism::make<prism::ComboBox>(
            std::vector<std::string>{"Float", "Vector", "Color", "Bool", "Int"},
            static_cast<int>(param.type));
        typeCombo->onChange = [this, i](const int typeIdx) {
            m_editor.EditVfxSystem([i, typeIdx](Asset::ParticleSystemAsset& sys) {
                if (i < sys.parameters.size() && typeIdx >= 0 && typeIdx <= 4) {
                    static_cast<void>(ChangeVfxUserParameterType(
                        sys, i, static_cast<Asset::ParticleUserParameterType>(typeIdx)));
                }
            });
        };
        auto typeBox = prism::make<prism::SizeBox>();
        typeBox->setWidthOverride(78.0F);
        typeBox->setContent(typeCombo);
        topRow->add(typeBox, CentreSlot());

        auto delBtn = prism::make<prism::Button>("", prism::Icon::Trash, prism::ButtonStyle::Flat);
        delBtn->onClick = [this, i] {
            m_editor.EditVfxSystem([i](Asset::ParticleSystemAsset& sys) {
                static_cast<void>(DeleteVfxUserParameter(sys, i));
            });
        };
        topRow->add(delBtn, CentreSlot());
        col->add(topRow);

        // Default value editor based on parameter type.
        switch (param.type) {
            case Asset::ParticleUserParameterType::Float: {
                auto nf = prism::make<prism::NumberField>(param.value.x, 0.05F, 3);
                nf->onChange = [this, i](const float v) {
                    m_editor.EditVfxSystem([i, v](Asset::ParticleSystemAsset& sys) {
                        if (i < sys.parameters.size()) {
                            sys.parameters[i].value.x = static_cast<float>(v);
                        }
                    });
                };
                col->add(nf);
                break;
            }
            case Asset::ParticleUserParameterType::Int: {
                auto nf = prism::make<prism::NumberField>(
                    std::round(param.value.x), 1.0F, 0);
                nf->onChange = [this, i](const float v) {
                    m_editor.EditVfxSystem([i, v](Asset::ParticleSystemAsset& sys) {
                        if (i < sys.parameters.size()) {
                            sys.parameters[i].value.x = static_cast<float>(std::llround(static_cast<double>(v)));
                        }
                    });
                };
                col->add(nf);
                break;
            }
            case Asset::ParticleUserParameterType::Bool: {
                auto cb = prism::make<prism::CheckBox>("Enabled by default", param.value.x >= 0.5F);
                cb->onChange = [this, i](const bool v) {
                    m_editor.EditVfxSystem([i, v](Asset::ParticleSystemAsset& sys) {
                        if (i < sys.parameters.size()) {
                            sys.parameters[i].value.x = v ? 1.0F : 0.0F;
                        }
                    });
                };
                col->add(cb);
                break;
            }
            case Asset::ParticleUserParameterType::Vector: {
                auto vf = prism::make<prism::Vec3Field>(0.05F, 3);
                vf->setValue(param.value.x, param.value.y, param.value.z);
                prism::Vec3Field* const rawVf = vf.get();
                vf->onChange = [this, i, rawVf](const int, const float) {
                    const float x = rawVf->get(0);
                    const float y = rawVf->get(1);
                    const float z = rawVf->get(2);
                    m_editor.EditVfxSystem([i, x, y, z](Asset::ParticleSystemAsset& sys) {
                        if (i < sys.parameters.size()) {
                            sys.parameters[i].value =
                                Math::Vector3{x, y, z};
                        }
                    });
                };
                col->add(vf);
                break;
            }
            case Asset::ParticleUserParameterType::Color: {
                const auto toByte = [](const float c) -> std::uint8_t {
                    return static_cast<std::uint8_t>(std::clamp(std::lround(c * 255.0F), 0L, 255L));
                };
                auto swatch = prism::make<prism::ColorField>(prism::Color(
                    toByte(param.value.x),
                    toByte(param.value.y),
                    toByte(param.value.z),
                    toByte(param.alpha)));
                swatch->onChange = [this, i](const prism::Color c) {
                    m_editor.EditVfxSystem([i, c](Asset::ParticleSystemAsset& sys) {
                        if (i < sys.parameters.size()) {
                            sys.parameters[i].value = Math::Vector3{
                                static_cast<float>(c.r) / 255.0F,
                                static_cast<float>(c.g) / 255.0F,
                                static_cast<float>(c.b) / 255.0F};
                            sys.parameters[i].alpha = static_cast<float>(c.a) / 255.0F;
                        }
                    });
                };
                col->add(swatch);
                break;
            }
        }

        card->setChild(col);
        list->add(card);
    }

    m_parametersScroll->setContent(prism::make<FitWidth>(list));
}

void EditorVfxEditor::RebuildGraphFromAsset() {
    if (!m_graph) {
        return;
    }
    const Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
    if (session == nullptr || session->selectedEmitter >= session->system.emitters.size()) {
        return;
    }
    m_syncingGraph = true;
    m_graph->setNodeLibrary(BuildVfxGraphNodeLibrary(session->system, true));
    BuildEmitterGraph(session->system, session->selectedEmitter, *m_graph);
    RefreshGraphAssetBodies();
    // Sync BlueprintGraph::m_lastSnapshot against the freshly rebuilt graph so future drags/edits
    // always detect a diff and emit onChanged(). Must run BEFORE ApplyVfxCompileMessagesToGraph
    // because commit() clears BlueprintGraph::m_compiled.
    m_graph->commit("Sync");
    ApplyVfxCompileMessagesToGraph(*m_graph, session->compileMessages);
    if (m_selectedModuleId != 0U) {
        m_graph->select(static_cast<int>(m_selectedModuleId));
    }
    m_syncingGraph = false;
}

void EditorVfxEditor::RefreshGraphAssetBodies() {
    const auto* session=m_editor.VfxEditSessionPtr();
    if (!m_graph || !session || session->selectedEmitter>=session->system.emitters.size()) return;
    m_graph->clearNodeBodies();
    const auto index=session->selectedEmitter;
    const auto& em=session->system.emitters[index];
    for(const auto* modules:{&em.emitterUpdate,&em.particleSpawn,&em.particleUpdate,&em.render,&em.detached}) {
        for(const auto& module:*modules) {
            const auto* desc=Asset::FindParticleModuleDescriptor(module.type);
            if(!desc || !m_graph->findNode(static_cast<int>(module.id))) continue;
            auto body=prism::vbox(4.F);
            bool has=false;
            // Prefer material, then texture, then mesh; label each slot consistently.
            for(const auto* slot:{"Material","Texture","Mesh"}) if(desc->defaultStrings.contains(slot)) {
                has=true;
                body->add(BuildVfxAssetSlot(m_editor,index,module.id,slot,[this]{
                    RebuildGraphFromAsset();
                    RebuildInspector();
                    RebuildCompileTable();
                },true));
            }
            if(has)m_graph->setNodeBody(static_cast<int>(module.id),body);
        }
    }
}

void EditorVfxEditor::SyncGraphToAsset() {
    if (m_syncingGraph || !m_graph) {
        return;
    }
    Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
    if (session == nullptr || session->selectedEmitter >= session->system.emitters.size()) {
        return;
    }
    const std::size_t emitterIdx = session->selectedEmitter;
    Asset::ParticleEmitterAsset extracted{};
    if (!ExtractEmitterFromGraph(*m_graph, session->system, emitterIdx, extracted)) {
        return;
    }
    m_syncingGraph = true;
    m_editor.EditVfxSystem([emitterIdx, &extracted](Asset::ParticleSystemAsset& sys) {
        if (emitterIdx < sys.emitters.size()) {
            sys.emitters[emitterIdx] = extracted;
        }
    });
    if (const Editor::VfxEditSession* const updated = m_editor.VfxEditSessionPtr()) {
        m_shownSystem = updated->system;
        m_shownCompileCount = updated->compileMessages.size();
        ApplyVfxCompileMessagesToGraph(*m_graph, updated->compileMessages);
        bool missingBody=false;
        const auto& emitter=updated->system.emitters[emitterIdx];
        for(const auto* modules:{&emitter.emitterUpdate,&emitter.particleSpawn,&emitter.particleUpdate,&emitter.render,&emitter.detached})
            for(const auto& module:*modules) {
                const auto* desc=Asset::FindParticleModuleDescriptor(module.type);
                const auto* node=m_graph->findNode(static_cast<int>(module.id));
                if(desc && node && node->bodyH<=0.F)
                    for(const auto& [name,value]:desc->defaultStrings)
                        if(IsVfxAssetSlot(name))missingBody=true;
            }
        if(missingBody)RebuildGraphFromAsset();
        else RefreshGraphAssetBodies();
    }
    RebuildEmittersList();
    RebuildSystemOverview();
    RebuildStackList();
    RebuildCompileTable();
    RebuildInspector();
    m_syncingGraph = false;
}

void EditorVfxEditor::RebuildInspector() {
    if (!m_inspectorScroll) {
        return;
    }
    const Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
    if (session == nullptr) {
        return;
    }
    m_inspectorScroll->setContent(BuildVfxInspectorContent(
        m_editor, session->selectedEmitter, m_selectedModuleId, [this] {
            if (const Editor::VfxEditSession* const s = m_editor.VfxEditSessionPtr()) {
                m_shownSystem = s->system;
                m_shownCompileCount = s->compileMessages.size();
            }
            RebuildGraphFromAsset();
            RebuildCompileTable();
            RebuildEmittersList();
        }));
}

void EditorVfxEditor::RebuildCompileTable() {
    const Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
    const std::size_t count = session != nullptr ? session->compileMessages.size() : 0U;
    if (m_compileTable) {
        m_compileTable->setRowCount(static_cast<int>(count));
        m_compileTable->invalidate();
    }
    if (m_compileSummaryLabel && session != nullptr) {
        std::size_t errorCount = 0U;
        std::size_t warnCount = 0U;
        for (const VFX::ParticleCompileMessage& msg : session->compileMessages) {
            if (msg.severity == VFX::ParticleCompileMessage::Severity::Error) {
                ++errorCount;
            } else {
                ++warnCount;
            }
        }
        std::string summary;
        prism::ThemeColor summaryColor(&prism::Theme::success);
        if (errorCount > 0U) {
            summary = std::to_string(errorCount) + (errorCount == 1U ? " error" : " errors");
            if (warnCount > 0U) {
                summary += ", " + std::to_string(warnCount) + (warnCount == 1U ? " warning" : " warnings");
            }
            summaryColor = prism::ThemeColor(&prism::Theme::error);
        } else if (warnCount > 0U) {
            summary = std::to_string(warnCount) + (warnCount == 1U ? " warning" : " warnings");
            summaryColor = prism::ThemeColor(&prism::Theme::warning);
        } else {
            summary = "Ready (0 issues)";
        }
        if (m_compileSummaryLabel->text() != summary) {
            m_compileSummaryLabel->setText(summary);
        }
        m_compileSummaryLabel->setColor(summaryColor);
    }
}

void EditorVfxEditor::Refresh() {
    Editor::VfxEditSession* const session = m_editor.VfxEditSessionPtr();
    if (session == nullptr) {
        return;
    }
    if (m_showProfiler && m_vfxProfiler &&
        session->vfxProfileFrameSerial != m_lastProfilerFrameSerial) {
        const VFX::VfxInstance* const instance =
            session->previewWorld.TryGetInstance(session->previewHandle);
        if (instance != nullptr) {
            prism::ProfileFrame frame;
            frame.cpuMs = static_cast<float>(std::max(0.0, session->lastVfxTickCpuMs));
            // Timestamp results arrive asynchronously and are displayed with age below;
            // do not attach an older GPU duration to the current CPU timeline sample.
            frame.gpuMs = -1.0F;
            frame.drawCalls = -1;
            frame.triangles = -1;
            frame.hasFrameRate = false;
            const auto& samples = instance->GetEmitterProfileSamples();
            frame.scopes.reserve(samples.size() + 1U);
            frame.scopes.push_back(prism::ProfileScope{
                "VFX World Tick", 0, 0, 0.0F, frame.cpuMs});
            for (const VFX::VfxEmitterProfileSample& sample : samples) {
                if (sample.emitterIndex >= instance->GetEmitterCount()) {
                    continue;
                }
                const std::string& emitterName = instance->GetProgram(sample.emitterIndex).emitterName;
                frame.scopes.push_back(prism::ProfileScope{
                    emitterName.empty() ? "Emitter" : emitterName,
                    0,
                    1,
                    sample.startMs,
                    sample.durationMs});
            }
            m_vfxProfiler->pushFrame(std::move(frame));
        }
        m_lastProfilerFrameSerial = session->vfxProfileFrameSerial;
    }
    if (m_showProfiler && m_vfxProfilerTable) {
        const VFX::VfxInstance* const instance =
            session->previewWorld.TryGetInstance(session->previewHandle);
        const std::size_t emitterCount =
            instance != nullptr ? instance->GetEmitterCount() : session->system.emitters.size();
        const int emitterRows = static_cast<int>(emitterCount);
        if (m_vfxProfilerTable->rowCount() != emitterRows) {
            m_vfxProfilerTable->setRowCount(emitterRows);
        }
        m_vfxProfilerTable->invalidate();
        if (m_vfxProfileMetrics.size() == 5U && (!m_vfxProfiler || !m_vfxProfiler->paused())) {
            const auto profile = session->gpuStore ? session->gpuStore->GetProfileSample() : Render::VfxGpuProfileSample{};
            const auto& stats = session->previewWorld.GetStats();
            char line[128];
            std::snprintf(line,sizeof(line),"CPU world tick: %.3f ms",session->lastVfxTickCpuMs);
            m_vfxProfileMetrics[0]->setText(line);
            if (profile.simulationMs >= 0.F && profile.resolvedFrame <= profile.observedFrame) {
                std::snprintf(line,sizeof(line),"GPU simulation: %.3f ms",profile.simulationMs);
                m_vfxProfileMetrics[1]->setText(line);
                std::snprintf(line,sizeof(line),"%zu dispatches | %llu frame age",profile.timedDispatches,
                    static_cast<unsigned long long>(profile.observedFrame-profile.resolvedFrame));
                m_vfxProfileMetrics[2]->setText(line);
            } else {
                m_vfxProfileMetrics[1]->setText("GPU simulation: unavailable/pending");
                m_vfxProfileMetrics[2]->setText("No complete timestamp sample");
            }
            std::snprintf(line,sizeof(line),"Events %.3f ms | %zu calls / %zu records",profile.eventReadbackMs,
                profile.eventReadbacks,profile.eventRecords);
            m_vfxProfileMetrics[3]->setText(line);
            std::snprintf(line,sizeof(line),"Budget %zu/%zu | denied %llu",stats.chargedParticles,stats.effectiveBudget,
                static_cast<unsigned long long>(stats.budgetDeniedBirths));
            m_vfxProfileMetrics[4]->setText(line);
        }
    }
    if (m_attributeTable) {
        const VFX::VfxInstance* const instance =
            session->previewWorld.TryGetInstance(session->previewHandle);
        const VFX::VfxEmitterState* state = nullptr;
        if (instance != nullptr && session->selectedEmitter < instance->GetEmitterCount()) {
            state = &instance->GetEmitterState(session->selectedEmitter);
        }
        const std::size_t liveCount = state != nullptr ? state->liveCount : 0U;
        const std::size_t visibleCount = std::min(liveCount, kVfxAttributeSpreadsheetRowLimit);
        const int rowCount = static_cast<int>(visibleCount);
        if (m_attributeTable->rowCount() != rowCount) m_attributeTable->setRowCount(rowCount);
        const auto setParticleTableSelection = [this](const std::vector<int>& rows) {
            m_syncingParticleSelection = true;
            m_attributeTable->select(rows);
            m_syncingParticleSelection = false;
        };
        if (m_particleSelectionEmitter != session->selectedEmitter) {
            m_particleSelectionEmitter = session->selectedEmitter;
            m_selectedParticleId.reset();
            setParticleTableSelection({});
        }
        if (m_selectedParticleId.has_value() && state != nullptr) {
            const auto selectedIndex = FindVfxParticleIndexById(state->id, liveCount, *m_selectedParticleId);
            if (!selectedIndex.has_value()) {
                m_selectedParticleId.reset();
                setParticleTableSelection({});
                if (m_particleDetailsLabel) m_particleDetailsLabel->setText("Selected particle is no longer alive.");
            } else if (*selectedIndex < visibleCount) {
                const int selectedRow = static_cast<int>(*selectedIndex);
                const auto& selectedRows = m_attributeTable->selection();
                if (selectedRows.size() != 1U || *selectedRows.begin() != selectedRow) {
                    setParticleTableSelection({selectedRow});
                }
                if (m_particleDetailsLabel) {
                    const std::size_t p = *selectedIndex;
                    const auto value = [p](const std::vector<float>& values) {
                        if (p >= values.size()) return std::string("—");
                        char buffer[32];
                        std::snprintf(buffer, sizeof(buffer), "%.4g", static_cast<double>(values[p]));
                        return std::string(buffer);
                    };
                    m_particleDetailsLabel->setText("ID " + std::to_string(*m_selectedParticleId) +
                        " | Position " + value(state->posX) + ", " + value(state->posY) + ", " + value(state->posZ) +
                        " | Velocity " + value(state->velX) + ", " + value(state->velY) + ", " + value(state->velZ) +
                        " | Age " + value(state->age) + " / " + value(state->lifetime));
                }
            } else {
                m_attributeTable->select({});
                if (m_particleDetailsLabel) {
                    m_particleDetailsLabel->setText(
                        "Selected particle ID " + std::to_string(*m_selectedParticleId) +
                        " is outside the first " + std::to_string(visibleCount) + " visible rows.");
                }
            }
        } else if (m_selectedParticleId.has_value()) {
            m_selectedParticleId.reset();
            m_attributeTable->select({});
            if (m_particleDetailsLabel) {
                m_particleDetailsLabel->setText("No live particle data is available for this emitter.");
            }
        } else if (m_particleDetailsLabel && !m_selectedParticleId.has_value()) {
            m_particleDetailsLabel->setText("Select a particle to inspect its live attributes.");
        }
        if (m_showAttributeSpreadsheet) {
            if (m_compileSummaryLabel) {
                std::string summary = std::to_string(liveCount) + " live particles";
                if (liveCount > visibleCount) summary += " • showing first " + std::to_string(visibleCount);
                m_compileSummaryLabel->setText(summary);
                m_compileSummaryLabel->setColor(prism::ThemeColor(&prism::Theme::textDim));
            }
            m_attributeTable->invalidate();
        }
    }
    if (m_tab) {
        m_tab->setDirty(m_editor.IsVfxEditorDirty());
    }
    if (m_playButton && (!m_shownPlayingInit || m_shownPlaying != session->playing)) {
        m_shownPlaying = session->playing;
        m_shownPlayingInit = true;
        if (session->playing) {
            m_playButton->setText("Pause");
            m_playButton->setIcon(prism::Icon::Pause);
            m_playButton->setStyle(prism::ButtonStyle::Primary);
        } else {
            m_playButton->setText("Play");
            m_playButton->setIcon(prism::Icon::Play);
            m_playButton->setStyle(prism::ButtonStyle::Primary);
        }
    }
    if (m_previewStateBadge && m_previewStatePill) {
        const std::uint8_t nextState = session->playing
                                           ? kPreviewStatePlaying
                                           : (session->playhead > 1.0e-4 ? kPreviewStatePaused : kPreviewStateStopped);
        if (nextState != m_shownPreviewState) {
            m_shownPreviewState = nextState;
            const prism::Theme& t = prism::theme();
            if (nextState == kPreviewStatePlaying) {
                m_previewStateBadge->setText("PLAYING");
                m_previewStateBadge->setColor(prism::ThemeColor(&prism::Theme::success));
                m_previewStatePill->setBackground(t.panel.mix(t.success, 0.18F));
                m_previewStatePill->setBorder(t.success.withAlpha(165), prism::Margin(1.0F));
            } else if (nextState == kPreviewStatePaused) {
                m_previewStateBadge->setText("PAUSED");
                m_previewStateBadge->setColor(prism::ThemeColor(&prism::Theme::warning));
                m_previewStatePill->setBackground(t.panel.mix(t.warning, 0.18F));
                m_previewStatePill->setBorder(t.warning.withAlpha(165), prism::Margin(1.0F));
            } else {
                m_previewStateBadge->setText("STOPPED");
                m_previewStateBadge->setColor(prism::ThemeColor(&prism::Theme::textDim));
                m_previewStatePill->setBackground(prism::ThemeColor(&prism::Theme::control));
                m_previewStatePill->setBorder(prism::ThemeColor(&prism::Theme::borderStrong), prism::Margin(1.0F));
            }
        }
    }
    if (m_loopButton) {
        m_loopButton->setChecked(session->loop);
    }
    if (m_seedButton) {
        m_seedButton->setChecked(session->fixedSeed);
    }
    if (m_gridButton) {
        m_gridButton->setChecked(session->showGrid);
    }
    if (m_boundsButton) {
        m_boundsButton->setChecked(session->showBounds);
    }
    if (m_timecodeLabel) {
        const std::string tc = SecondsText(session->playhead) + " / " +
                               SecondsText(static_cast<double>(session->system.duration)) + "s";
        if (m_timecodeLabel->text() != tc) {
            m_timecodeLabel->setText(tc);
        }
    }
    if (m_statsOverlayLabel) {
        const std::string stats = FormatVfxPreviewStatsText(m_editor);
        if (m_statsOverlayLabel->text() != stats) {
            m_statsOverlayLabel->setText(stats);
        }
    }
    if (m_status) {
        std::size_t errorCount = 0U;
        for (const VFX::ParticleCompileMessage& msg : session->compileMessages) {
            if (msg.severity == VFX::ParticleCompileMessage::Severity::Error) {
                ++errorCount;
            }
        }
        std::string text;
        if (errorCount > 0U) {
            text = std::to_string(errorCount) + " compile error(s) (preview holding last good program)";
        } else if (!session->status.empty()) {
            text = session->status;
        } else {
            text = "Ready";
        }
        if (m_status->text() != text) {
            m_status->setText(text);
        }
    }
    if (m_timeline) {
        m_timeline->invalidate();
    }

    const bool emitterChanged = !m_shownValid || m_shownEmitterIndex != session->selectedEmitter;
    const bool assetChanged =
        !m_shownValid || !(m_shownSystem == session->system) ||
        emitterChanged ||
        m_shownSoloEmitter != session->soloEmitter;
    const bool selectionChanged = !m_shownValid || m_shownModuleId != m_selectedModuleId;
    if (assetChanged) {
        m_shownSystem = session->system;
        m_shownEmitterIndex = session->selectedEmitter;
        m_shownSoloEmitter = session->soloEmitter;
        m_shownModuleId = m_selectedModuleId;
        m_shownCompileCount = session->compileMessages.size();
        m_shownValid = true;
        RebuildEmittersList();
        RebuildSystemOverview();
        RebuildStackList();
        RebuildParametersList();
        RebuildGraphFromAsset();
        if (emitterChanged && m_graph) {
            m_graph->frameAll();
        }
        RebuildInspector();
        RebuildCompileTable();
    } else {
        if (selectionChanged) {
            // Selection changes update only the Inspector; never rebuild the graph mid-drag.
            m_shownModuleId = m_selectedModuleId;
            RebuildSystemOverview();
            RebuildStackList();
            RebuildInspector();
        }
        if (m_shownCompileCount != session->compileMessages.size()) {
            m_shownCompileCount = session->compileMessages.size();
            if (m_graph) {
                ApplyVfxCompileMessagesToGraph(*m_graph, session->compileMessages);
            }
            RebuildCompileTable();
        }
    }
}

void EditorVfxEditor::Render() {
    if (m_window == 0 || m_editor.VfxEditSessionPtr() == nullptr) {
        return;
    }
    m_host.RenderWindowWithViews(m_window, [this](auto& views) { CollectPreviewViews(views); });
}

void EditorVfxEditor::CollectPreviewViews(std::vector<EditorHost::ViewImage>& views) {
    if (!m_graphFocused && m_viewport && m_viewport->visible()) {
        const prism::Rect rect = m_viewport->rect();
        if (rect.w >= 1.0F && rect.h >= 1.0F) {
            if (m_editor.VfxEditSessionPtr()->playing) m_host.RequestLivePreview();
            EditorViewportInput input = m_host.CaptureViewInput(m_window, rect);
            const float dpiScale = PixelsPerUnit(input.dpiScale);
            Math::Vector2 used{0.0F, 0.0F};
            const std::uint64_t texture = m_editor.RenderVfxPreview(
                EditorHost::PreviewSize(rect, dpiScale, &input),
                used, input);
            m_host.ApplyViewCursor(m_window, input);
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
    }
}

} // namespace AE::Editor
