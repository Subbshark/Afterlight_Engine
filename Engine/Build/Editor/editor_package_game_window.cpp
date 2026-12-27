// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_package_game_window.h"

#include "android_game_packager.h"
#include "desktop_game_packager.h"
#include "editor.h"
#include "editor_blueprint_panel.h"
#include "editor_chrome.h"
#include "editor_project_package.h"
#include "i_project_file_index.h"
#include "editor_host.h"
#include "editor_material_graph_editor.h"
#include "editor_package_game_plan.h"
#include "editor_package_game_targets.h"
#include "engine_services.h"
#include "engine_core.h"
#include "export_templates.h"
#include "application_runtime.h"
#include "input_map_document.h"
#include "process_launcher.h"
#include "settings_document.h"

#include "prism/Application.h"
#include "prism/Cards.h"
#include "prism/Containers.h"
#include "prism/Controls.h"
#include "prism/Icons.h"
#include "prism/Layouts.h"
#include "prism/Theme.h"
#include "prism/Widget.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace AE::Editor {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::string Utf8(const fs::path& path) {
    const auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}

[[nodiscard]] std::vector<fs::path> SavedMapPaths(Editor& editor) {
    std::vector<fs::path> paths;
    const auto snapshot = editor.GetActiveServices().GetProjectFileIndex().GetSnapshot();
    for (const auto& entry : snapshot.entries) {
        if (entry.sceneLevel) paths.push_back(entry.relativePath);
    }
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    return paths;
}

[[nodiscard]] prism::Ref<prism::Label> Heading(const std::string& text) {
    auto label = prism::make<prism::Label>(text, prism::FontRole::Semibold);
    label->setColor(&prism::Theme::textBright);
    return label;
}

struct PackageResult final {
    Pack::DesktopGamePackageCode code = Pack::DesktopGamePackageCode::Failed;
    std::string message;
    fs::path artifact;
    std::string androidApplicationIdentifier;
};

struct TemplateInstall final {
    fs::path zip;
    fs::path store;
    std::string version;
};
using PackageOptions = std::variant<Pack::DesktopGamePackageOptions, Pack::AndroidGamePackageOptions, TemplateInstall>;

// Only plain values cross the worker boundary. Neither a project document nor any PRISM
// objects are retained by the job. Destruction requests a stop and joins before releasing data.
struct PackageJob final {
    std::mutex mutex;
    std::string phase = "Starting the build";
    std::string log;
    std::optional<PackageResult> result;
    std::jthread worker;

    explicit PackageJob(PackageOptions options)
        : worker([this, options = std::move(options)](std::stop_token stop) {
            PackageResult finished;
            try {
                const auto progress = [this](std::string_view message) {
                    const std::lock_guard lock(mutex);
                    phase = message;
                    log.append(message).append("\n");
                };
                if (const auto* android = std::get_if<Pack::AndroidGamePackageOptions>(&options)) {
                    auto result = Pack::PackageAndroidGame(*android, progress, stop);
                    finished = {result.code, std::move(result.message), std::move(result.artifactPath),
                                std::move(result.applicationIdentifier)};
                } else if (const auto* install = std::get_if<TemplateInstall>(&options)) {
                    progress("Installing export templates");
                    finished.message = Pack::InstallExportTemplates(install->zip, install->store, install->version, stop);
                    finished.code = finished.message.empty() ? Pack::DesktopGamePackageCode::Success
                        : stop.stop_requested() ? Pack::DesktopGamePackageCode::Cancelled
                                               : Pack::DesktopGamePackageCode::Failed;
                } else {
                    auto result = Pack::PackageDesktopGame(
                        std::get<Pack::DesktopGamePackageOptions>(options), progress, stop);
                    finished = {result.code, std::move(result.message), std::move(result.launcherPath), {}};
                }
            } catch (const std::exception& error) {
                finished.message = error.what();
            } catch (...) {
                finished.message = "Packaging stopped unexpectedly.";
            }
            const std::lock_guard lock(mutex);
            result = std::move(finished);
        }) {}
};

} // namespace

std::shared_ptr<prism::Widget> BuildProjectMainLevelSettings(Editor& editor) {
    auto panel = prism::make<prism::Border>();
    auto group = prism::vbox(5.0F);
    panel->setChild(group).setPadding(prism::Margin(10.0F, 6.0F))
        .setBackground(&prism::Theme::panel).setBorder(&prism::Theme::borderSoft);
    group->add(Heading("Main Level"));
    auto hint = prism::make<prism::TextBlock>("First map in the exported game. Changing it does not switch your viewport.");
    hint->setColor(&prism::Theme::textDim);
    group->add(hint);
    const auto projectPath = editor.GetProjectFilePath();
    const auto loaded = Platform::EditorProjectPackageCodec::Load(projectPath);
    if (!loaded.IsAccepted()) {
        hint->setText("Open a saved project to set its Main Level.");
        return panel;
    }
    auto paths = std::make_shared<std::vector<fs::path>>(SavedMapPaths(editor));
    if (paths->empty()) {
        hint->setText("No saved levels found. Create one in Asset Table and reopen Project Settings.");
        return panel;
    }

    auto row = prism::hbox(8.0F);
    auto picker = prism::make<prism::ComboBox>();
    picker->setAccessName("Main Level");
    picker->setMinSize(0.0F, 32.0F);
    std::vector<std::string> labels;
    labels.reserve(paths->size());
    for (const auto& path : *paths) labels.push_back(Utf8(path));
    picker->setItems(std::move(labels));
    const auto current = std::find(paths->begin(), paths->end(), loaded.package->startupScenePath);
    if (current != paths->end()) picker->setSelected(static_cast<int>(current - paths->begin()));
    else hint->setText("No valid Main Level is set. Pick a saved level and press Set Main Level.");
    auto save = prism::make<prism::Button>("Set Main Level", prism::Icon::Save);
    save->setMinSize(0.0F, 32.0F);
    const std::weak_ptr<prism::ComboBox> weakPicker = picker;
    const std::weak_ptr<prism::TextBlock> weakHint = hint;
    save->onClick = [&editor, paths, weakPicker, weakHint, projectPath, revision = loaded.package->revision]() mutable {
        const auto choice = weakPicker.lock();
        const auto message = weakHint.lock();
        if (!choice || !message || editor.GetProjectFilePath() != projectPath) return;
        if (editor.GetPlayModeState() != EditorPlayModeState::Edit) {
            message->setText("Stop Play before changing the Main Level.");
            return;
        }
        const int idx = choice->selected();
        if (idx < 0 || static_cast<std::size_t>(idx) >= paths->size()) return;
        const auto& path = (*paths)[static_cast<std::size_t>(idx)];
        const auto failure = SaveProjectMainLevel(projectPath, path, revision);
        if (!failure.empty()) {
            message->setText(failure);
            message->setColor(&prism::Theme::warning);
            return;
        }
        const auto updated = Platform::EditorProjectPackageCodec::Load(projectPath);
        if (updated.IsAccepted()) revision = updated.package->revision;
        message->setText("Main Level saved: " + Utf8(path));
        message->setColor(&prism::Theme::success);
    };
    row->add(picker, prism::Slot{1.0F});
    row->add(save);
    group->add(row);
    return panel;
}

struct EditorPackageGameWindow::Session final : std::enable_shared_from_this<Session> {
    explicit Session(Editor& owner) : editor(owner) {}

    Editor& editor;
    PackageGame::PlatformId selectedTarget = PackageGame::kNative;
    std::string androidProblem;
    bool androidAvailable = false;
    bool androidBundle = false;
    fs::path destination;
    fs::path launcher;
    PackageGamePlan plan;
    std::unique_ptr<PackageJob> job;
    bool installing = false;
    bool settingsWereOpen = false;
    bool refresh = true;
    bool start = false;
    bool closing = false;
    int columns = 5;
    std::string reportedProblem;

    prism::Ref<prism::Label> game = Heading("");
    prism::Ref<prism::Label> source = prism::make<prism::Label>("", prism::FontRole::Small);
    prism::Ref<prism::UniformGrid> targets = prism::make<prism::UniformGrid>(columns, 8.F);
    std::array<prism::Ref<PackageGame::TargetTile>, PackageGame::kTargets.size()> tiles;
    prism::Ref<prism::TextBlock> targetNote = prism::make<prism::TextBlock>();
    prism::Ref<prism::ComboBox> androidFormat = prism::make<prism::ComboBox>();
    prism::Ref<prism::TextBlock> mainLevel = prism::make<prism::TextBlock>();
    prism::Ref<prism::TextBlock> mapPreview = prism::make<prism::TextBlock>();
    prism::Ref<prism::Expander> maps = prism::make<prism::Expander>("Saved maps found", false);
    prism::Ref<prism::Button> projectSettings = prism::make<prism::Button>("Project Settings", prism::Icon::Settings);
    prism::Ref<prism::Label> output = prism::make<prism::Label>();
    prism::Ref<prism::StatusDot> indicator = prism::make<prism::StatusDot>();
    prism::Ref<prism::Label> status = Heading("");
    prism::Ref<prism::TextBlock> detail = prism::make<prism::TextBlock>();
    prism::Ref<prism::TextBlock> history = prism::make<prism::TextBlock>();
    prism::Ref<prism::Button> logButton = prism::make<prism::Button>(
        "Build Log", prism::Icon::OutputLog, prism::ButtonStyle::Flat);
    prism::Ref<prism::Button> refreshButton = prism::make<prism::Button>("Refresh", prism::Icon::Refresh);
    prism::Ref<prism::Button> installTemplates = prism::make<prism::Button>("Install Export Templates…", prism::Icon::Bundle);
    prism::Ref<prism::TextBlock> templateStatus = prism::make<prism::TextBlock>();
    prism::Ref<prism::Button> browse = prism::make<prism::Button>("Browse...", prism::Icon::Folder);
    prism::Ref<prism::Button> package = prism::make<prism::Button>(
        "Package Game", prism::Icon::Bundle, prism::ButtonStyle::Primary);
    prism::Ref<prism::Button> cancel = prism::make<prism::Button>("Cancel Build", prism::Icon::Stop);
    prism::Ref<prism::Button> open = prism::make<prism::Button>("Open Folder", prism::Icon::FolderOpen);
    prism::Ref<prism::Button> run = prism::make<prism::Button>(
        "Run Game", prism::Icon::Play, prism::ButtonStyle::Primary);

    [[nodiscard]] prism::Ref<prism::Widget> Build() {
        constexpr prism::Slot stretch{1.F, {}, prism::HAlign::Fill, prism::VAlign::Center};
        auto window = prism::vbox();
        window->add(BuildToolWindowTitleBar("Package Game", prism::Icon::Bundle, [this] { closing = true; }));
        auto body = prism::vbox(14.F);
        body->setPadding(prism::Margin(18.F));
        auto heading = prism::hbox(12.F);
        auto project = prism::vbox(3.F);
        project->add(game);
        source->setColor(&prism::Theme::textDim);
        project->add(source);
        heading->add(project, stretch);
        refreshButton->onClick = [this] { refresh = true; };
        refreshButton->setTooltip("Read the saved project and check the output folder again.");
        heading->add(refreshButton, prism::Slot{0.F, {}, prism::HAlign::Fill, prism::VAlign::Center});
        body->add(heading);

        auto platforms = prism::vbox(7.F);
        auto targetHeader = prism::hbox(8.F);
        targetHeader->add(Heading("Target platform"), stretch);
        installTemplates->onClick = [this] { ChooseTemplates(); };
        installTemplates->setTooltip("Install a matching .atemp or .aetemplates bundle for all available targets.");
        targetHeader->add(installTemplates);
        platforms->add(targetHeader);
        templateStatus->setVisible(false);
        platforms->add(templateStatus);
        for (std::size_t index = 0; index < tiles.size(); ++index) {
            const auto target = PackageGame::kTargets[index];
            auto tile = tiles[index] = prism::make<PackageGame::TargetTile>(target);
            tile->onSelect = [this, target] {
                if (!job && launcher.empty() && selectedTarget != target.id) {
                    selectedTarget = target.id;
                    refresh = true;
                }
            };
            targets->add(tile);
        }
        platforms->add(targets);
        androidFormat->setAccessName("Android package format");
        androidFormat->setItems({"Test APK (sideload)", "App Bundle (unsigned .aab)"});
        androidFormat->setMinSize(0.F, 30.F);
        androidFormat->setVisible(false);
        androidFormat->onChange = [this](int index) {
            androidBundle = index == 1;
            refresh = true;
        };
        platforms->add(androidFormat);
        targetNote->setColor(&prism::Theme::textDim);
        targetNote->setVisible(false);
        platforms->add(targetNote);
        body->add(platforms);
        auto scope = prism::make<prism::Border>();
        auto level = prism::vbox(5.F);
        auto levelHeader = prism::hbox(8.F);
        levelHeader->add(Heading("Project contents"), stretch);
        projectSettings->onClick = [this] { editor.OpenProjectSettings(); };
        projectSettings->setTooltip("Set the first map once for the entire project.");
        levelHeader->add(projectSettings);
        level->add(levelHeader);
        level->add(mainLevel);
        auto note = prism::make<prism::TextBlock>(
            "Exports the saved project and supported game assets. The open viewport does not change the build.");
        note->setColor(&prism::Theme::textDim);
        level->add(note);
        mapPreview->setColor(&prism::Theme::textDim);
        maps->setContent(mapPreview);
        level->add(maps);
        scope->setChild(level).setPadding(prism::Margin(10.F)).setBackground(&prism::Theme::panel)
            .setBorder(&prism::Theme::borderSoft).setRadius(prism::theme().radiusCard);
        body->add(scope);
        auto folder = prism::vbox(6.F);
        folder->add(Heading("Output folder"));
        auto location = prism::hbox(10.F);
        auto pathBox = prism::make<prism::Border>();
        pathBox->setChild(output).setPadding(prism::Margin(9.F, 6.F, 9.F, 6.F))
            .setBorder(&prism::Theme::borderSoft).setRadius(prism::theme().radiusCard);
        location->add(pathBox, prism::Slot{1.F});
        browse->onClick = [this] { Browse(); };
        browse->setTooltip("Choose a parent folder. Each build gets its own new folder.");
        location->add(browse);
        folder->add(location);
        body->add(folder);

        auto state = prism::vbox(5.F);
        auto line = prism::hbox(7.F);
        line->add(indicator, prism::Slot{0.F, {}, prism::HAlign::Fill, prism::VAlign::Center});
        line->add(status, stretch);
        logButton->setCheckable(true);
        logButton->onToggle = [this](bool show) { history->setVisible(show); };
        line->add(logButton, prism::Slot{0.F, {}, prism::HAlign::Right, prism::VAlign::Center});
        state->add(line);
        state->add(detail);
        history->setColor(&prism::Theme::textDim);
        state->add(history);
        auto panel = prism::make<prism::Border>();
        panel->setChild(state).setPadding(prism::Margin(12.F)).setBackground(&prism::Theme::panel)
             .setBorder(&prism::Theme::borderSoft).setRadius(prism::theme().radiusCard);
        body->add(panel);
        auto scroll = prism::make<prism::ScrollView>();
        scroll->setContent(body);
        window->add(Panel(scroll), prism::Slot{1.F});

        auto footer = prism::hbox(8.F);
        footer->add(prism::make<prism::Spacer>(), prism::Slot{1.F});
        package->onClick = [this] { start = true; };
        cancel->onClick = [this] { if (job) job->worker.request_stop(); };
        open->onClick = [this] { Launch(false); };
        run->onClick = [this] { Launch(true); };
        for (const auto& action : {open, run, cancel, package}) {
            action->setMinSize(110.F, 31.F);
            footer->add(action);
        }
        window->add(WindowFooter(footer));
        return window;
    }

    void ChooseTemplates() {
        FilePickerRequest request;
        request.title = "Install Export Templates";
        request.extensions = {".atemp", ".aetemplates"};
        const auto downloads = Platform::ResolveUserDownloadsDirectory();
        if (downloads.success) request.startDirectory = downloads.directory;
        request.onPick = [weak = weak_from_this()](const fs::path& chosen) {
            if (const auto self = weak.lock(); self && !self->job && !self->closing && self->launcher.empty()) {
                try {
                    const auto version = Core::EngineCore::GetEngineVersion().ToString();
                    self->job = std::make_unique<PackageJob>(TemplateInstall{
                        chosen, Pack::ExportTemplateStore(version), version});
                    self->installing = true;
                    self->templateStatus->setVisible(false);
                } catch (const std::exception& error) {
                    self->templateStatus->setText(error.what());
                    self->templateStatus->setVisible(true);
                }
            }
        };
        editor.OpenFilePicker(std::move(request));
    }

    void Browse() {
        FilePickerRequest request;
        request.title = "Choose Parent Folder";
        request.mode = FilePickerMode::OpenFolder;
        request.startDirectory = plan.output.empty() ? destination : plan.output.parent_path();
        request.onPick = [weak = weak_from_this()](const fs::path& chosen) {
            if (const auto self = weak.lock(); self && !self->job && !self->closing && self->launcher.empty()) {
                self->destination = chosen;
                self->refresh = true;
            }
        };
        editor.OpenFilePicker(std::move(request));
    }

    void Display(const char* title, const std::string& message, prism::ThemeColor colour) {
        status->setText(title);
        indicator->setColour(colour);
        detail->setText(message);
    }

    void Launch(bool play) {
        if (launcher.empty() || job || (play && plan.android)) return;
        std::error_code error;
        const auto folder = launcher.parent_path();
        if (!fs::is_directory(folder, error) ||
            (play && (!fs::is_regular_file(launcher, error) ||
                      !fs::is_regular_file(folder / Pack::DesktopGameBootFile, error)))) {
            Display("Package unavailable", "The game moved or is incomplete. Make a new build.", &prism::Theme::warning);
            return;
        }
        Platform::ProcessLaunchResult result;
        try {
            result = play ? Platform::LaunchDetachedProcess({launcher, {}, folder})
                          : Platform::RevealInFileManager(folder);
        } catch (const std::exception& failure) {
            result.message = failure.what();
        }
        if (!result.launched) {
            Display(play ? "Cannot launch the game" : "Cannot open the folder", result.message, &prism::Theme::warning);
        } else {
            Display("Package ready", play ? "Sent a launch request to the packaged game." :
                                           "Sent the folder to your file manager.", &prism::Theme::success);
        }
    }

    [[nodiscard]] std::string Blocker(const EditorMaterialGraphEditor& materials,
                                      const EditorBlueprintPanel& level) const {
        if (!plan.problem.empty()) return plan.problem;
        if (plan.android && !androidAvailable) return androidProblem;
        if (plan.androidBundle && plan.applicationIdentifier.empty()) {
            return "Set the Android application ID in Project Settings before exporting an App Bundle.";
        }
        if (editor.GetPlayModeState() != EditorPlayModeState::Edit) return "Stop Play before packaging.";
        if (editor.IsSceneDirty() || (level.IsOpen() && level.Dirty())) {
            return "Save the level and its Blueprint before packaging.";
        }
        if (editor.HasEntityEditorUnsavedChanges() || editor.IsVfxEditorDirty() ||
            editor.IsMontageEditorDirty() || materials.IsDirty()) {
            return "Save your open asset changes before packaging.";
        }
        auto& services = editor.GetActiveServices();
        if (services.GetProjectSettings().IsDirty() || services.GetInputMap().IsDirty()) {
            return "Save Project Settings and Input Map changes before packaging.";
        }
        return {};
    }

    void Preview() {
        launcher.clear();
        reportedProblem.clear();
        history->setText("");
        history->setVisible(false);
        logButton->setChecked(false);
        logButton->setVisible(false);
        const bool android = selectedTarget == PackageGame::PlatformId::Android;
        const auto executable = Platform::CurrentExecutablePath();
        const auto androidTemplate = ResolveAndroidGameTemplate(executable);
        androidProblem.clear();
        const auto format = android && androidBundle ? Pack::AndroidGameFormat::AppBundle
                                                     : Pack::AndroidGameFormat::TestApk;
        androidAvailable = !androidTemplate.empty() &&
                            Pack::IsAndroidGameExportAvailable(androidTemplate, androidProblem, format);
        if (androidProblem.empty() && !androidAvailable) {
            androidProblem = "Android export needs a matching desktop editor and Android template.";
        }
        const auto runtime = android ? androidTemplate : ResolveDesktopGameRuntime(executable);
        plan = InspectPackageGame(editor.GetProjectFilePath(), runtime, destination, android, androidBundle);
        androidFormat->setVisible(android);
        targetNote->setVisible(android);
        if (android) {
            targetNote->setText(std::string(plan.androidBundle
                                ? "ARM64 App Bundle, unsigned. Cannot be sideloaded. "
                                : "ARM64 test APK, signed for sideloading only. ") +
                                (plan.applicationIdentifier.empty()
                                 ? (plan.androidBundle ? std::string("Requires a saved application ID.")
                                                       : std::string("Uses a project-specific test ID."))
                                 : "Application ID: " + plan.applicationIdentifier));
        }
        game->setText(plan.game.empty() ? "Current project" : plan.game +
                      (plan.version.empty() ? "" : "   /   " + plan.version));
        source->setText(Utf8(plan.project));
        source->setTooltip(source->text());
        mainLevel->setText(plan.projectLevelAvailable ? "First map on launch: " + Utf8(plan.StartupLevel())
                                                       : "Main Level not set. Open Project Settings to choose one.");
        mainLevel->setColor(plan.projectLevelAvailable ? &prism::Theme::textBright : &prism::Theme::warning);
        const auto savedMaps = plan.project.empty() ? std::vector<fs::path>{} : SavedMapPaths(editor);
        maps->setTitle("Saved maps found (" + std::to_string(savedMaps.size()) + ")");
        std::string mapNames;
        constexpr std::size_t limit = 8;
        for (std::size_t i = 0; i < std::min(limit, savedMaps.size()); ++i) {
            if (!mapNames.empty()) mapNames += "\n";
            mapNames += Utf8(savedMaps[i]);
        }
        if (savedMaps.size() > limit) mapNames += "\n+" + std::to_string(savedMaps.size() - limit) + " more";
        mapPreview->setText(mapNames.empty() ? "No saved maps in the project index." : mapNames);

        output->setText(plan.output.empty() ? "Choose another parent folder" : Utf8(plan.output));
        output->setTooltip(output->text());
    }

    void Poll() {
        if (closing) job->worker.request_stop();
        const bool stopping = job->worker.get_stop_token().stop_requested();
        std::optional<PackageResult> finished;
        std::string phase;
        std::string log;
        {
            const std::lock_guard lock(job->mutex);
            finished = std::move(job->result);
            phase = job->phase;
            log = job->log;
        }
        if (finished) log += finished->message;
        logButton->setVisible(!log.empty());
        history->setText(std::move(log));
        if (!finished) {
            cancel->setEnabled(!stopping);
            Display(stopping ? (installing ? "Cancelling install" : "Cancelling build")
                             : (installing ? "Installing templates" : "Packaging game"), phase, &prism::Theme::warning);
            return;
        }
        job.reset();
        if (std::exchange(installing, false)) {
            const bool success = finished->code == Pack::DesktopGamePackageCode::Success;
            templateStatus->setColor(success ? &prism::Theme::success : &prism::Theme::warning);
            templateStatus->setText(success ? "Export templates installed for this engine version." : finished->message);
            templateStatus->setVisible(true);
            refresh = true;
            return;
        }
        if (finished->code == Pack::DesktopGamePackageCode::Success) {
            launcher = std::move(finished->artifact);
            if (plan.androidBundle) {
                Display("App Bundle ready", Utf8(launcher.filename()) + " (" +
                        finished->androidApplicationIdentifier +
                        "). Unsigned; sign with the upload key before submitting to Google Play.", &prism::Theme::success);
            } else if (plan.android) {
                Display("Test APK ready", "For sideloading: " + Utf8(launcher.filename()) +
                        " (" + finished->androidApplicationIdentifier + "). Not Play Store signed.",
                        &prism::Theme::success);
            } else {
                Display("Package ready", "Share the entire folder. Start the game with " +
                        Utf8(launcher.filename()) + ".", &prism::Theme::success);
            }
        } else {
            reportedProblem = finished->message;
            Display(finished->code == Pack::DesktopGamePackageCode::Cancelled ? "Build cancelled" : "Packaging failed",
                    reportedProblem, &prism::Theme::warning);
        }
    }

    void Tick(const EditorMaterialGraphEditor& materials, const EditorBlueprintPanel& level) {
        const auto width = targets->rect().w;
        const int count = width >= 620.F ? 5 : width >= 382.F ? 3 : width >= 250.F ? 2 : 1;
        if (width > 0.F && count != columns) targets->setColumns(columns = count);

        const bool settingsOpen = editor.IsProjectSettingsOpen();
        if (std::exchange(settingsWereOpen, settingsOpen) && !settingsOpen && !job && launcher.empty()) refresh = true;
        const bool requested = std::exchange(start, false);
        if (!job && (std::exchange(refresh, false) || requested)) {
            const auto shown = plan;
            Preview();
            if (requested && plan != shown) {
                reportedProblem = "The saved inputs or output path changed. Check the new preview before packaging.";
                Display("Review changes", reportedProblem, &prism::Theme::warning);
            } else if (requested && Blocker(materials, level).empty()) {
                try {
                    if (plan.android) {
                        job = std::make_unique<PackageJob>(Pack::AndroidGamePackageOptions{
                            plan.project, plan.runtimeSource, plan.output, {}, plan.applicationIdentifier,
                            plan.androidBundle ? Pack::AndroidGameFormat::AppBundle : Pack::AndroidGameFormat::TestApk});
                    } else {
                        job = std::make_unique<PackageJob>(Pack::DesktopGamePackageOptions{
                            plan.project, plan.runtimeSource, plan.output, {}});
                    }
                } catch (const std::exception& error) {
                    reportedProblem = error.what();
                    Display("Could not start packaging", reportedProblem, &prism::Theme::error);
                }
            }
        }
        if (job) Poll();
        const bool ready = !launcher.empty();
        const auto problem = job || ready ? std::string{} : Blocker(materials, level);
        if (!job && !ready) {
            if (!problem.empty()) {
                reportedProblem.clear();
                Display("Action required", problem, &prism::Theme::warning);
            } else if (reportedProblem.empty()) {
                Display("Ready to package", plan.androidBundle ? "Build an unsigned ARM64 App Bundle in a new folder."
                        : plan.android ? "Build a signed ARM64 test APK in a new folder."
                        : "Build a standalone game in a new folder. Existing builds are kept.", &prism::Theme::success);
            }
        }
        for (std::size_t index = 0; index < tiles.size(); ++index) {
            const auto target = PackageGame::kTargets[index];
            const bool native = target.id == PackageGame::kNative;
            const bool android = target.id == PackageGame::PlatformId::Android && PackageGame::kNative != PackageGame::PlatformId::None;
            tiles[index]->SetState(target.id == selectedTarget, (native || android) && !job && !ready,
                native ? "Desktop game" : (android ? (androidAvailable ? "ARM64 export" : "Setup needed") : target.reason),
                native ? "Build a native game folder for this computer."
                       : (android ? (androidAvailable ? "Build an ARM64 test APK or App Bundle." : androidProblem) : target.help));
        }
        refreshButton->setEnabled(!job);
        refreshButton->setText(ready ? "New Build" : "Refresh");
        browse->setEnabled(!job && !ready);
        installTemplates->setEnabled(!job && !ready);
        cancel->setText(installing ? "Cancel Install" : "Cancel Build");
        androidFormat->setEnabled(!job && !ready);
        projectSettings->setEnabled(!job && !ready);
        package->setText(plan.android ? (plan.androidBundle ? "Export AAB" : "Export Test APK") : "Package Game");
        cancel->setVisible(job != nullptr);
        package->setVisible(!job && !ready);
        package->setEnabled(problem.empty() && !ready && !job);
        open->setVisible(ready);
        run->setVisible(ready && !plan.android);
    }
};

EditorPackageGameWindow::EditorPackageGameWindow(Editor& editor, EditorHost& host) : m_editor(editor), m_host(host) {}
EditorPackageGameWindow::~EditorPackageGameWindow() = default;

void EditorPackageGameWindow::Shutdown() {
    if (m_window != 0) m_host.CloseWindow(std::exchange(m_window, 0));
    m_session.reset();
}

void EditorPackageGameWindow::Frame(const EditorMaterialGraphEditor& materials, const EditorBlueprintPanel& level) {
    if (std::exchange(m_editor.m_packageGameRequested, false)) {
        if (!m_session) {
            m_session = std::make_shared<Session>(m_editor);
            m_window = m_host.OpenWindow(m_session->Build(), "Package Game", 780, 530);
            if (m_window == 0) {
                m_session.reset();
                return;
            }
        }
        m_host.FocusWindow(m_window);
    }
    if (!m_session) return;
    if (m_host.WindowCloseRequested(m_window)) {
        m_host.ClearCloseRequest(m_window);
        m_session->closing = true;
    }
    if (m_session->closing && !m_session->job) {
        Shutdown();
        return;
    }
    m_host.App().runInWindow(m_window, [&] { m_session->Tick(materials, level); });
    m_host.RenderWindow(m_window, {});
}

} // namespace AE::Editor
