// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "plugin_services_editor.h"

#include "ae_file_envelope.h"
#include "application_runtime.h"
#include "editor.h"
#include "plugin_host_context.h"
#include "plugin_services_internal.h"

#include <algorithm>
#include <cstring>

namespace AE::PluginServices {
namespace {
namespace fs = std::filesystem;
void* g_user{};
LevelCameraAccess g_access{};

template<std::size_t N>
bool CopyPath(char (&out)[N], const fs::path& path) {
    const auto bytes = path.generic_u8string();
    if (bytes.empty() || bytes.size() >= N) return false;
    std::copy(bytes.begin(), bytes.end(), out);
    out[bytes.size()] = 0;
    return true;
}

AeResult Capture(const AeHost* host, AeLevelCamera* out) try {
    const auto* owner = Plugins::PluginHostContext::From(host);
    if (!owner || !owner->HasCapability(AE_CAPABILITY_EDITOR_LEVEL_CAMERA)) return AE_ERR_DENIED;
    if (owner->IsShuttingDown()) return AE_ERR_SHUTTING_DOWN;
    if (std::this_thread::get_id() != BoundUiThread()) return AE_ERR_WRONG_THREAD;
    if (!out || out->structSize < sizeof(*out)) return AE_ERR_INVALID_ARGUMENT;
    const auto* editor = BoundEditor();
    if (!editor || !g_access || editor->IsGameWorkspaceActive() || editor->IsEntityDocumentActive() ||
        editor->GetPlayModeState() != Editor::EditorPlayModeState::Edit ||
        editor->GetPreviewCamera() != Scene::kInvalidEntity) return AE_ERR_BUSY;
    const auto& scene = editor->GetActiveScenePath();
    std::error_code error;
    if (!editor->HasSavedLevel() || !fs::is_regular_file(scene, error)) return AE_ERR_NOT_FOUND;
    // Both startup .aescene files and the Asset Table's .asset Levels carry a Scene envelope.
    const auto header = Asset::ReadAeFileHeader(scene);
    if (!header || header->assetType != Asset::AssetKind::Scene) return AE_ERR_NOT_FOUND;

    // Standalone --scene sessions use the working directory for their asset registry.
    const auto& file = editor->GetProjectFilePath();
    const auto project = file.empty() ? fs::current_path() : fs::canonical(file);
    const auto root = Platform::ResolvePerUserDataRoot();
    if (!root.success || !root.directory.is_absolute()) return AE_ERR_FAILED;
    const auto directory = fs::weakly_canonical(root.directory / "Afterlight" / "LevelBookmarks");
    const auto relative = directory.lexically_relative(file.empty() ? project : project.parent_path());
    if (!relative.empty() && *relative.begin() != "..") return AE_ERR_FAILED;
    AeLevelCamera camera{};
    camera.structSize = sizeof(camera);
    if (!CopyPath(camera.project, project) || !CopyPath(camera.level, fs::canonical(scene)) ||
        !CopyPath(camera.userData, directory)) return AE_ERR_FAILED;
    if (!g_access(g_user, camera.pose, false)) return AE_ERR_BUSY;
    if (!AeValidLevelPose(camera.pose)) return AE_ERR_INVALID_ARGUMENT;
    *out = camera;
    return AE_OK;
} catch (...) { return AE_ERR_FAILED; }

AeResult Restore(const AeHost* host, const AeLevelCamera* view) try {
    AeLevelCamera current{};
    current.structSize = sizeof(current);
    const auto result = Capture(host, &current);
    if (result != AE_OK) return result;
    if (!view || view->structSize < sizeof(*view) || !AeValidLevelPose(view->pose)) return AE_ERR_INVALID_ARGUMENT;
    if (std::strncmp(view->project, current.project, sizeof(current.project)) ||
        std::strncmp(view->level, current.level, sizeof(current.level))) return AE_ERR_NOT_FOUND;
    auto pose = view->pose;
    return g_access(g_user, pose, true) ? AE_OK : AE_ERR_BUSY;
} catch (...) { return AE_ERR_FAILED; }

const AeLevelCameraService kCamera{{sizeof(AeLevelCameraService), AE_LEVEL_CAMERA_INTERFACE}, Capture, Restore};
} // namespace

const AeLevelCameraService* LevelCameraServiceTable() noexcept { return &kCamera; }
void BindLevelCamera(void* user, LevelCameraAccess access) noexcept {
    g_user = user;
    g_access = access;
}
} // namespace AE::PluginServices
