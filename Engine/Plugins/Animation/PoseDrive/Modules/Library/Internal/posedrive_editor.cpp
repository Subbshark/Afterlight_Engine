// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "posedrive_editor.h"

#include "ae_plugin.hpp"
#include "posedrive_database_editor.h"
#include "posedrive_editor_io.h"
#include "posedrive_environment_editor.h"
#include "posedrive_router_editor.h"
#include "posedrive_schema_editor.h"
#include "posedrive_pose_search_editor.h"
#include "posedrive_interaction_editor.h"
#include "posedrive_takedown_editor.h"
#include "posedrive_traversal_editor.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace AE::PoseDrive {

namespace {

// ------------------------------------------------------------------------------------------------ windows

/// A Pose Database in a window of its own. One window per database; opening one that is open brings its window forward.
struct OpenWindow final {
    std::shared_ptr<DatabaseEditor> editor;
    ae::Window window;
};

std::map<std::string, OpenWindow>& Windows() {
    static std::map<std::string, OpenWindow> windows;
    return windows;
}

/// Editors that were closed from inside one of their own callbacks: they go at the next opening or at shutdown.
std::vector<std::shared_ptr<DatabaseEditor>>& Closed() {
    static std::vector<std::shared_ptr<DatabaseEditor>> closed;
    return closed;
}

void CloseWindow(const std::string& path) {
    const auto found = Windows().find(path);
    if (found == Windows().end()) {
        return;
    }
    found->second.window.Close();
    Closed().push_back(std::move(found->second.editor));
    Windows().erase(found);
}

bool OpenInWindow(const std::string& path) {
    if (const auto open = Windows().find(path); open != Windows().end()) {
        open->second.window.Focus();
        return true;
    }
    Closed().clear();
    auto editor = std::make_shared<DatabaseEditor>(path);
    if (!editor->Start()) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", editor->Error());
        return false;
    }
    ae::WindowSpec spec;
    spec.title = "Pose Database - " + PathToUtf8(PathFromUtf8(path).filename());
    spec.tabName = PathToUtf8(PathFromUtf8(path).stem());
    spec.icon = "pose_database";
    spec.width = 1280;
    spec.height = 760;
    spec.body = editor->Body(false);
    spec.toolbar = editor->Toolbar();
    spec.menus = editor->Menus();
    const std::weak_ptr<DatabaseEditor> weak = editor;
    spec.onFrame = [weak] {
        if (const auto self = weak.lock()) {
            self->Frame();
        }
    };
    spec.onCloseRequested = [weak, path] {
        if (const auto self = weak.lock()) {
            self->RequestClose([path] { CloseWindow(path); });
        }
    };
    ae::Window window = ae::Window::Open(std::move(spec));
    if (!window) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", "The Pose Database window could not be opened.");
        return false;
    }
    editor->OnDirtyChanged([weak, path](const bool dirty) {
        if (const auto self = weak.lock()) {
            const auto found = Windows().find(path);
            if (found != Windows().end()) {
                found->second.window.SetDirty(dirty);
            }
        }
    });
    Windows()[path] = OpenWindow{std::move(editor), window};
    window.Focus();
    return true;
}

/// A Pose Router in a window of its own, the same way.
struct OpenRouterWindow final {
    std::shared_ptr<RouterEditor> editor;
    ae::Window window;
};

std::map<std::string, OpenRouterWindow>& RouterWindows() {
    static std::map<std::string, OpenRouterWindow> windows;
    return windows;
}

std::vector<std::shared_ptr<RouterEditor>>& ClosedRouters() {
    static std::vector<std::shared_ptr<RouterEditor>> closed;
    return closed;
}

void CloseRouterWindow(const std::string& path) {
    const auto found = RouterWindows().find(path);
    if (found == RouterWindows().end()) {
        return;
    }
    found->second.window.Close();
    ClosedRouters().push_back(std::move(found->second.editor));
    RouterWindows().erase(found);
}

bool OpenRouterInWindow(const std::string& path) {
    if (const auto open = RouterWindows().find(path); open != RouterWindows().end()) {
        open->second.window.Focus();
        return true;
    }
    ClosedRouters().clear();
    auto editor = std::make_shared<RouterEditor>(path);
    if (!editor->Start()) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", editor->Error());
        return false;
    }
    ae::WindowSpec spec;
    spec.title = "Pose Router - " + PathToUtf8(PathFromUtf8(path).filename());
    spec.tabName = PathToUtf8(PathFromUtf8(path).stem());
    spec.icon = "pose_router";
    spec.width = 1180;
    spec.height = 720;
    spec.body = editor->Body();
    spec.toolbar = editor->Toolbar();
    spec.menus = editor->Menus();
    const std::weak_ptr<RouterEditor> weak = editor;
    spec.onFrame = [weak] {
        if (const auto self = weak.lock()) {
            self->Frame();
        }
    };
    spec.onCloseRequested = [weak, path] {
        if (const auto self = weak.lock()) {
            self->RequestClose([path] { CloseRouterWindow(path); });
        }
    };
    ae::Window window = ae::Window::Open(std::move(spec));
    if (!window) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", "The Pose Router window could not be opened.");
        return false;
    }
    editor->OnDirtyChanged([weak, path](const bool dirty) {
        if (const auto self = weak.lock()) {
            const auto found = RouterWindows().find(path);
            if (found != RouterWindows().end()) {
                found->second.window.SetDirty(dirty);
            }
        }
    });
    RouterWindows()[path] = OpenRouterWindow{std::move(editor), window};
    window.Focus();
    return true;
}

/// Traversal Rules in a window of their own, the same way.
struct OpenTraversalWindow final {
    std::shared_ptr<TraversalEditor> editor;
    ae::Window window;
};

std::map<std::string, OpenTraversalWindow>& TraversalWindows() {
    static std::map<std::string, OpenTraversalWindow> windows;
    return windows;
}

std::vector<std::shared_ptr<TraversalEditor>>& ClosedTraversals() {
    static std::vector<std::shared_ptr<TraversalEditor>> closed;
    return closed;
}

void CloseTraversalWindow(const std::string& path) {
    const auto found = TraversalWindows().find(path);
    if (found == TraversalWindows().end()) {
        return;
    }
    found->second.window.Close();
    ClosedTraversals().push_back(std::move(found->second.editor));
    TraversalWindows().erase(found);
}

bool OpenTraversalInWindow(const std::string& path) {
    if (const auto open = TraversalWindows().find(path); open != TraversalWindows().end()) {
        open->second.window.Focus();
        return true;
    }
    ClosedTraversals().clear();
    auto editor = std::make_shared<TraversalEditor>(path);
    if (!editor->Start()) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", editor->Error());
        return false;
    }
    ae::WindowSpec spec;
    spec.title = "Traversal Rules - " + PathToUtf8(PathFromUtf8(path).filename());
    spec.tabName = PathToUtf8(PathFromUtf8(path).stem());
    spec.icon = "pose_traversal";
    spec.width = 1180;
    spec.height = 720;
    spec.body = editor->Body();
    spec.toolbar = editor->Toolbar();
    spec.menus = editor->Menus();
    const std::weak_ptr<TraversalEditor> weak = editor;
    spec.onFrame = [weak] {
        if (const auto self = weak.lock()) {
            self->Frame();
        }
    };
    spec.onCloseRequested = [weak, path] {
        if (const auto self = weak.lock()) {
            self->RequestClose([path] { CloseTraversalWindow(path); });
        }
    };
    ae::Window window = ae::Window::Open(std::move(spec));
    if (!window) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", "The Traversal Rules window could not be opened.");
        return false;
    }
    editor->OnDirtyChanged([weak, path](const bool dirty) {
        if (const auto self = weak.lock()) {
            const auto found = TraversalWindows().find(path);
            if (found != TraversalWindows().end()) {
                found->second.window.SetDirty(dirty);
            }
        }
    });
    TraversalWindows()[path] = OpenTraversalWindow{std::move(editor), window};
    window.Focus();
    return true;
}

/// Legacy Interaction assets open in the compatibility editor.
struct OpenLegacyInteractionWindow final {
    std::shared_ptr<LegacyInteractionEditor> editor;
    ae::Window window;
};

std::map<std::string, OpenLegacyInteractionWindow>& LegacyInteractionWindows() {
    static std::map<std::string, OpenLegacyInteractionWindow> windows;
    return windows;
}

std::vector<std::shared_ptr<LegacyInteractionEditor>>& ClosedLegacyInteractions() {
    static std::vector<std::shared_ptr<LegacyInteractionEditor>> closed;
    return closed;
}

void CloseLegacyInteractionWindow(const std::string& path) {
    const auto found = LegacyInteractionWindows().find(path);
    if (found == LegacyInteractionWindows().end()) {
        return;
    }
    found->second.window.Close();
    ClosedLegacyInteractions().push_back(std::move(found->second.editor));
    LegacyInteractionWindows().erase(found);
}

bool OpenLegacyInteractionInWindow(const std::string& path) {
    if (const auto open = LegacyInteractionWindows().find(path); open != LegacyInteractionWindows().end()) {
        open->second.window.Focus();
        return true;
    }
    ClosedLegacyInteractions().clear();
    auto editor = std::make_shared<LegacyInteractionEditor>(path);
    if (!editor->Start()) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", editor->Error());
        return false;
    }
    ae::WindowSpec spec;
    spec.title = "Legacy Interaction - " + PathToUtf8(PathFromUtf8(path).filename());
    spec.tabName = PathToUtf8(PathFromUtf8(path).stem());
    spec.icon = "pose_router";
    spec.width = 1360;
    spec.height = 860;
    spec.body = editor->Body();
    spec.toolbar = editor->Toolbar();
    spec.menus = editor->Menus();
    const std::weak_ptr<LegacyInteractionEditor> weak = editor;
    spec.onFrame = [weak] {
        if (const auto self = weak.lock()) {
            self->Frame();
        }
    };
    spec.onCloseRequested = [weak, path] {
        if (const auto self = weak.lock()) {
            self->RequestClose([path] { CloseLegacyInteractionWindow(path); });
        }
    };
    ae::Window window = ae::Window::Open(std::move(spec));
    if (!window) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", "The Legacy Interaction window could not be opened.");
        return false;
    }
    editor->OnDirtyChanged([weak, path](const bool dirty) {
        if (const auto self = weak.lock()) {
            const auto found = LegacyInteractionWindows().find(path);
            if (found != LegacyInteractionWindows().end()) {
                found->second.window.SetDirty(dirty);
            }
        }
    });
    LegacyInteractionWindows()[path] = OpenLegacyInteractionWindow{std::move(editor), window};
    window.Focus();
    return true;
}

/// Interactions in a window of their own, the same way.
struct OpenInteractionWindow final {
    std::shared_ptr<InteractionEditor> editor;
    ae::Window window;
};

std::map<std::string, OpenInteractionWindow>& InteractionWindows() {
    static std::map<std::string, OpenInteractionWindow> windows;
    return windows;
}

std::vector<std::shared_ptr<InteractionEditor>>& ClosedInteractions() {
    static std::vector<std::shared_ptr<InteractionEditor>> closed;
    return closed;
}

void CloseInteractionWindow(const std::string& path) {
    const auto found = InteractionWindows().find(path);
    if (found == InteractionWindows().end()) {
        return;
    }
    found->second.window.Close();
    ClosedInteractions().push_back(std::move(found->second.editor));
    InteractionWindows().erase(found);
}

bool OpenInteractionInWindow(const std::string& path) {
    if (const auto open = InteractionWindows().find(path); open != InteractionWindows().end()) {
        open->second.window.Focus();
        return true;
    }
    ClosedInteractions().clear();
    auto editor = std::make_shared<InteractionEditor>(path);
    if (!editor->Start()) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", editor->Error());
        return false;
    }
    ae::WindowSpec spec;
    spec.title = "Interactions - " + PathToUtf8(PathFromUtf8(path).filename());
    spec.tabName = PathToUtf8(PathFromUtf8(path).stem());
    spec.icon = "pose_router";
    spec.width = 1360;
    spec.height = 860;
    spec.body = editor->Body();
    spec.toolbar = editor->Toolbar();
    spec.menus = editor->Menus();
    const std::weak_ptr<InteractionEditor> weak = editor;
    spec.onFrame = [weak] {
        if (const auto self = weak.lock()) {
            self->Frame();
        }
    };
    spec.onCloseRequested = [weak, path] {
        if (const auto self = weak.lock()) {
            self->RequestClose([path] { CloseInteractionWindow(path); });
        }
    };
    ae::Window window = ae::Window::Open(std::move(spec));
    if (!window) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", "The Interactions window could not be opened.");
        return false;
    }
    editor->OnDirtyChanged([weak, path](const bool dirty) {
        if (const auto self = weak.lock()) {
            const auto found = InteractionWindows().find(path);
            if (found != InteractionWindows().end()) {
                found->second.window.SetDirty(dirty);
            }
        }
    });
    InteractionWindows()[path] = OpenInteractionWindow{std::move(editor), window};
    window.Focus();
    return true;
}

/// Environment Profile in a window of their own, the same way.
struct OpenEnvironmentWindow final {
    std::shared_ptr<EnvironmentEditor> editor;
    ae::Window window;
};

std::map<std::string, OpenEnvironmentWindow>& EnvironmentWindows() {
    static std::map<std::string, OpenEnvironmentWindow> windows;
    return windows;
}

std::vector<std::shared_ptr<EnvironmentEditor>>& ClosedEnvironments() {
    static std::vector<std::shared_ptr<EnvironmentEditor>> closed;
    return closed;
}

void CloseEnvironmentWindow(const std::string& path) {
    const auto found = EnvironmentWindows().find(path);
    if (found == EnvironmentWindows().end()) {
        return;
    }
    found->second.window.Close();
    ClosedEnvironments().push_back(std::move(found->second.editor));
    EnvironmentWindows().erase(found);
}

bool OpenEnvironmentInWindow(const std::string& path) {
    if (const auto open = EnvironmentWindows().find(path); open != EnvironmentWindows().end()) {
        open->second.window.Focus();
        return true;
    }
    ClosedEnvironments().clear();
    auto editor = std::make_shared<EnvironmentEditor>(path);
    if (!editor->Start()) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", editor->Error());
        return false;
    }
    ae::WindowSpec spec;
    spec.title = "Environment Profile - " + PathToUtf8(PathFromUtf8(path).filename());
    spec.tabName = PathToUtf8(PathFromUtf8(path).stem());
    spec.icon = "pose_environment";
    spec.width = 1180;
    spec.height = 720;
    spec.body = editor->Body();
    spec.toolbar = editor->Toolbar();
    spec.menus = editor->Menus();
    const std::weak_ptr<EnvironmentEditor> weak = editor;
    spec.onFrame = [weak] {
        if (const auto self = weak.lock()) {
            self->Frame();
        }
    };
    spec.onCloseRequested = [weak, path] {
        if (const auto self = weak.lock()) {
            self->RequestClose([path] { CloseEnvironmentWindow(path); });
        }
    };
    ae::Window window = ae::Window::Open(std::move(spec));
    if (!window) {
        ae::Plugin::Log(AE_LOG_ERROR, "PoseDrive", "The Environment Profile window could not be opened.");
        return false;
    }
    editor->OnDirtyChanged([weak, path](const bool dirty) {
        if (const auto self = weak.lock()) {
            const auto found = EnvironmentWindows().find(path);
            if (found != EnvironmentWindows().end()) {
                found->second.window.SetDirty(dirty);
            }
        }
    });
    EnvironmentWindows()[path] = OpenEnvironmentWindow{std::move(editor), window};
    window.Focus();
    return true;
}

// ------------------------------------------------------------------------------------------------ search launcher

std::string ContentPath(const std::string& relative) {
    return ae::ContentRoot() + "/" + relative;
}

// The Level Editor opens Search directly, without first opening a Database editor. Files are
// enumerated by asset kind: .asset also contains unrelated material, model and schema files.
void LaunchPoseSearch() {
    auto files = ae::ListAssets(kPoseDatabaseKind);
    // ListAssets indexes GUID-backed assets; newly created or copied databases may not yet
    // have a GUID. Probe only those unregistered generic files and require a typed payload.
    const auto* project = ae::Plugin::Project();
    if (project && project->readAssetFile) {
        for (const auto& file : ae::ListFiles(".asset")) {
            if (file.guid == 0 && project->readAssetFile(ae::Plugin::Host(), ContentPath(file.path).c_str(),
                                                        kPoseDatabaseKind, nullptr, 0U) != 0U)
                files.push_back(file);
        }
    }
    if (files.empty()) {
        ae::ShowDialog("Pose Search", ae::Label("No Pose Database found. Create one in + Add > Animation."),
                       {{"Close", true, {}}});
        return;
    }
    std::vector<std::string> paths;
    for (const auto& file : files) paths.push_back(file.path);
    std::sort(paths.begin(), paths.end());
    const auto open = [](const std::string& relative) {
        const auto path = ContentPath(relative);
        const auto database = Windows().find(path);
        const bool dirty = database != Windows().end() && database->second.editor->Dirty();
        if (dirty) {
            ae::ShowDialog("Pose Search", ae::Label("Save your open Pose Database before opening it in Pose Search."),
                           {{"Close", true, {}}});
        } else if (!OpenPoseSearchInWindow(path)) {
            ae::ShowDialog("Pose Search", ae::Label("Could not open " + relative + ". Check the Output Log."),
                           {{"Close", true, {}}});
        }
    };
    if (paths.size() == 1) { open(paths.front()); return; }
    auto form = ae::VBox(6.0);
    form.Add(ae::Label("Choose the Pose Database to inspect:"));
    auto chooser = ae::Combo(paths, 0);
    form.Add(chooser);
    ae::ShowDialog("Open Pose Search", form, {{"Cancel", false, {}}, {"Open", true,
        [open, chooser, paths = std::move(paths)] {
            const int index = chooser.SelectedIndex();
            if (index >= 0 && static_cast<std::size_t>(index) < paths.size()) open(paths[index]);
        }}});
}

} // namespace

// ------------------------------------------------------------------------------------------------ registration

bool RegisterEditor() {
    ae::AssetType type;
    type.extension = std::string(kPoseDatabaseExtension);
    type.assetKind = kPoseDatabaseKind;
    type.label = "Pose Database";
    type.group = "Animation";
    type.create = [](const std::string& path) { return CreateStarterPoseDatabase(MakeEditorIo(), PathFromUtf8(path)); };
    type.open = [](const std::string& path) { return OpenInWindow(path); };
    if (!ae::RegisterAssetType(std::move(type))) {
        return false;
    }
    ae::AssetType schema;
    schema.extension = std::string(kPoseSchemaExtension);
    schema.assetKind = kPoseSchemaKind;
    schema.label = "Pose Schema";
    schema.group = "Animation";
    schema.create = [](const std::string& path) { return CreateStarterPoseSchema(MakeEditorIo(), PathFromUtf8(path)); };
    schema.open = [](const std::string& path) { return OpenSchemaInWindow(path); };
    if (!ae::RegisterAssetType(std::move(schema))) {
        return false;
    }
    ae::AssetType router;
    router.extension = std::string(kPoseRouterExtension);
    router.assetKind = kPoseRouterKind;
    router.label = "Pose Router";
    router.group = "Animation";
    router.create = [](const std::string& path) { return CreateStarterPoseRouter(MakeEditorIo(), PathFromUtf8(path)); };
    router.open = [](const std::string& path) { return OpenRouterInWindow(path); };
    if (!ae::RegisterAssetType(std::move(router))) {
        return false;
    }
    ae::AssetType traversal;
    traversal.extension = std::string(kPoseTraversalExtension);
    traversal.assetKind = kPoseTraversalKind;
    traversal.label = "Traversal Rules";
    traversal.group = "Animation";
    traversal.create = [](const std::string& path) { return CreateStarterTraversalRules(MakeEditorIo(), PathFromUtf8(path)); };
    traversal.open = [](const std::string& path) { return OpenTraversalInWindow(path); };
    if (!ae::RegisterAssetType(std::move(traversal))) {
        return false;
    }
    ae::AssetType legacyInteraction;
    legacyInteraction.extension = std::string(kLegacyInteractionExtension);
    legacyInteraction.assetKind = kPoseTakedownKind;
    legacyInteraction.label = "Legacy Interaction";
    legacyInteraction.group = "Animation";
    legacyInteraction.hideFromAdd = true;
    legacyInteraction.create = [](const std::string& path) { return CreateStarterTakedownSet(MakeEditorIo(), PathFromUtf8(path)); };
    legacyInteraction.open = [](const std::string& path) { return OpenLegacyInteractionInWindow(path); };
    if (!ae::RegisterAssetType(std::move(legacyInteraction))) {
        return false;
    }

    ae::AssetType interaction;
    interaction.extension = std::string(kPoseInteractionExtension);
    interaction.assetKind = kPoseInteractionKind;
    interaction.label = "Interaction";
    interaction.group = "Animation";
    interaction.create = [](const std::string& path) { return CreateStarterInteractionSet(MakeEditorIo(), PathFromUtf8(path)); };
    interaction.open = [](const std::string& path) { return OpenInteractionInWindow(path); };
    if (!ae::RegisterAssetType(std::move(interaction))) {
        return false;
    }
    ae::AssetType environment;
    environment.extension = std::string(kPoseEnvironmentExtension);
    environment.assetKind = kPoseEnvironmentKind;
    environment.label = "Environment Profile";
    environment.group = "Animation";
    environment.create = [](const std::string& path) { return CreateStarterEnvironmentProfile(MakeEditorIo(), PathFromUtf8(path)); };
    environment.open = [](const std::string& path) { return OpenEnvironmentInWindow(path); };
    if (!ae::RegisterAssetType(std::move(environment))) {
        return false;
    }
    // Database and router are standalone, reusable assets; the Animation Graph owns its asset
    // selections. Do not add duplicate workspaces or slots to Entity Editor sessions.
    return ae::AddMenuItem("Window/Pose Search...", LaunchPoseSearch, {}, "search");
}

void ShutdownEditor() {
    ShutdownPoseSearchEditor();
    ShutdownSchemaEditor();
    for (auto& [path, open] : Windows()) {
        open.window.Close();
    }
    Windows().clear();
    for (auto& [path, open] : RouterWindows()) {
        open.window.Close();
    }
    RouterWindows().clear();
    ClosedRouters().clear();
    for (auto& [path, open] : TraversalWindows()) {
        open.window.Close();
    }
    TraversalWindows().clear();
    ClosedTraversals().clear();
    for (auto& [path, open] : LegacyInteractionWindows()) {
        open.window.Close();
    }
    LegacyInteractionWindows().clear();
    ClosedLegacyInteractions().clear();
    for (auto& [path, open] : InteractionWindows()) {
        open.window.Close();
    }
    InteractionWindows().clear();
    ClosedInteractions().clear();
    for (auto& [path, open] : EnvironmentWindows()) {
        open.window.Close();
    }
    EnvironmentWindows().clear();
    ClosedEnvironments().clear();
    Closed().clear();
}

} // namespace AE::PoseDrive
