// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "asset_doctor_scan.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ae_file_envelope.h"
#include "editor.h"
#include "mesh_component.h"
#include "name_component.h"
#include "plugin_host_context.h"
#include "plugin_services_editor.h"
#include "plugin_services_internal.h"
#include "prefab_instance_component.h"
#include "primitive_mesh_component.h"
#include "ui_image_component.h"

namespace AE::PluginServices {
namespace {

using AssetDoctor::Issue;
using AssetDoctor::Resolution;
constexpr std::uint64_t kMaxSceneBytes = 16U * 1024U * 1024U;

struct LatestScan final {
    std::uint64_t id = 0U;
    const Plugins::PluginHostContext* owner = nullptr;
    Editor::Editor* editor = nullptr;
    const Core::EngineServices* services = nullptr;
    std::filesystem::path path;
    std::filesystem::file_time_type savedAt;
    std::vector<Issue> rows;
};

LatestScan g_latest;
std::uint64_t g_sequence = 0U;

AeResult CheckAccess(const AeHost* host, const Plugins::PluginHostContext*& context, Editor::Editor*& editor) {
    context = Plugins::PluginHostContext::From(host);
    if (context == nullptr || !context->HasCapability(AE_CAPABILITY_EDITOR_ASSET_DOCTOR)) {
        return AE_ERR_DENIED;
    }
    if (context->IsShuttingDown()) {
        return AE_ERR_SHUTTING_DOWN;
    }
    if (std::this_thread::get_id() != BoundUiThread()) {
        return AE_ERR_WRONG_THREAD;
    }
    editor = BoundEditor();
    return editor == nullptr ? AE_ERR_NOT_FOUND : AE_OK;
}

std::string Utf8(const std::filesystem::path& path) {
    const auto bytes = path.generic_u8string();
    return {bytes.begin(), bytes.end()};
}

template<std::size_t N>
void CopyText(char (&destination)[N], std::string_view text) {
    std::size_t count = std::min(N - 1U, text.size());
    while (count < text.size() && count > 0U && (static_cast<unsigned char>(text[count]) & 0xc0U) == 0x80U) {
        --count; // don't cut a UTF-8 character in half
    }
    std::copy_n(text.begin(), count, destination);
    destination[count] = '\0';
}

bool IsEditingLevel(Editor::Editor& editor) {
    return !editor.IsEntityDocumentActive() && editor.GetPlayModeState() == Editor::EditorPlayModeState::Edit;
}

Resolution Resolve(const Asset::IAssetDatabase& database, const std::uint64_t guid) {
    const auto path = database.Resolve(Asset::AssetGuid{guid});
    if (path.empty()) {
        return {AE_ASSET_DOCTOR_UNREGISTERED, {}};
    }
    std::error_code error;
    const auto realPath = path.is_absolute() ? path : BoundProjectRoot() / path;
    const auto status = std::filesystem::status(realPath, error);
    if (error == std::errc::no_such_file_or_directory || (!error && !std::filesystem::exists(status))) {
        return {AE_ASSET_DOCTOR_MISSING_FILE, Utf8(path)};
    }
    if (error || !std::filesystem::is_regular_file(status)) {
        return {AE_ASSET_DOCTOR_UNREADABLE_FILE, Utf8(path)};
    }
    return {};
}

AeResult ScanSavedLevel(const AeHost* host, AeAssetDoctorSummary* out, AeAssetDoctorIssue* rows,
                        const std::uint32_t capacity) {
    const Plugins::PluginHostContext* context = nullptr;
    Editor::Editor* editor = nullptr;
    if (const AeResult access = CheckAccess(host, context, editor); access != AE_OK) {
        return access;
    }
    if (out == nullptr || out->structSize < sizeof(*out) || (capacity != 0U && rows == nullptr)) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    g_latest = {};
    if (!IsEditingLevel(*editor)) {
        return AE_ERR_BUSY;
    }
    try {
        AeAssetDoctorSummary info{};
        info.structSize = sizeof(info);
        const auto path = editor->GetActiveScenePath();
        CopyText(info.levelName, Utf8(path.filename()));
        info.unsavedEdits = editor->IsSceneDirty() ? 1U : 0U;
        const auto finish = [&](const std::uint32_t state) {
            info.state = state;
            *out = info;
            return AE_OK;
        };
        if (path.empty()) {
            return finish(AE_ASSET_DOCTOR_NO_SAVED_LEVEL);
        }
        std::error_code error;
        const auto status = std::filesystem::status(path, error);
        if (error == std::errc::no_such_file_or_directory || (!error && !std::filesystem::exists(status))) {
            return finish(AE_ASSET_DOCTOR_NO_SAVED_LEVEL);
        }
        if (error || !std::filesystem::is_regular_file(status)) {
            return finish(AE_ASSET_DOCTOR_UNREADABLE_LEVEL);
        }
        const auto savedAt = std::filesystem::last_write_time(path, error);
        if (error) {
            return finish(AE_ASSET_DOCTOR_UNREADABLE_LEVEL);
        }
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            return finish(AE_ASSET_DOCTOR_UNREADABLE_LEVEL);
        }
        std::uint64_t size = 0U;
        const auto header = Asset::ReadAeFileHeader(in, size);
        if (!header || header->assetType != Asset::AssetKind::Scene) {
            return finish(AE_ASSET_DOCTOR_UNSUPPORTED_LEVEL);
        }
        if (size > kMaxSceneBytes) {
            return finish(AE_ASSET_DOCTOR_LEVEL_TOO_LARGE);
        }
        std::string bytes(static_cast<std::size_t>(size), '\0');
        if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
            return finish(AE_ASSET_DOCTOR_UNREADABLE_LEVEL);
        }
        const auto payload = AssetDoctor::ParseScene(bytes);
        auto& services = editor->GetActiveServices();
        auto report = AssetDoctor::ScanJson(payload, std::min(capacity, AE_ASSET_DOCTOR_MAX_ROWS),
            [&](const std::uint64_t guid) { return Resolve(services.GetAssetDatabase(), guid); });
        if (!report) {
            return finish(AE_ASSET_DOCTOR_UNSUPPORTED_LEVEL);
        }
        if (std::filesystem::last_write_time(path, error) != savedAt || error) {
            return finish(AE_ASSET_DOCTOR_UNREADABLE_LEVEL);
        }
        info.scanId = ++g_sequence;
        info.referenceCount = report->references;
        info.issueCount = report->issues;
        info.writtenRows = static_cast<std::uint32_t>(report->rows.size());
        for (std::uint32_t i = 0; i < info.writtenRows; ++i) {
            const Issue& issue = report->rows[i];
            auto& row = rows[i];
            row = {};
            row.assetGuid = issue.guid;
            row.localId = issue.localId;
            row.reason = issue.resolution.reason;
            CopyText(row.objectName, issue.name);
            CopyText(row.slot, AssetDoctor::kFields[issue.field].label);
            CopyText(row.assetPath, issue.resolution.path);
        }
        g_latest = {info.scanId, context, editor, &services, path, savedAt, std::move(report->rows)};
        return finish(AE_ASSET_DOCTOR_SCANNED);
    } catch (...) {
        g_latest = {};
        return AE_ERR_FAILED;
    }
}

template<class T>
std::uint64_t LiveGuid(Scene::IEntityManager& entities, const Scene::Entity entity, Asset::AssetGuid T::* member) {
    return entities.HasComponent<T>(entity) ? (entities.GetComponent<T>(entity).*member).value : 0U;
}

std::uint64_t ReadLiveSlot(Scene::IEntityManager& entities, const Scene::Entity entity, const std::size_t field) {
    const auto& slot = AssetDoctor::kFields[field];
    if (slot.component == "MeshComponent") {
        return LiveGuid(entities, entity, slot.key == "meshGuid" ? &Scene::MeshComponent::meshGuid
                                                             : &Scene::MeshComponent::materialGuid);
    }
    if (slot.component == "PrimitiveMeshComponent") {
        return LiveGuid(entities, entity, &Scene::PrimitiveMeshComponent::materialGuid);
    }
    if (slot.component == "UIImageComponent") {
        return LiveGuid(entities, entity, &Scene::UIImageComponent::textureAssetGuid);
    }
    return LiveGuid(entities, entity, &Scene::PrefabInstanceComponent::sourcePrefabGuid);
}

AeResult SelectIssueObject(const AeHost* host, const std::uint64_t id, const std::uint32_t row) {
    const Plugins::PluginHostContext* context = nullptr;
    Editor::Editor* editor = nullptr;
    if (const AeResult access = CheckAccess(host, context, editor); access != AE_OK) {
        return access;
    }
    if (id == 0U || id != g_latest.id || context != g_latest.owner || editor != g_latest.editor ||
        row >= g_latest.rows.size()) {
        return AE_ERR_NOT_FOUND;
    }
    if (!IsEditingLevel(*editor) || editor->IsSceneDirty() || &editor->GetActiveServices() != g_latest.services ||
        editor->GetActiveScenePath() != g_latest.path) {
        return AE_ERR_BUSY;
    }
    try {
        std::error_code error;
        if (std::filesystem::last_write_time(g_latest.path, error) != g_latest.savedAt || error) {
            return AE_ERR_BUSY;
        }
        const Issue& issue = g_latest.rows[row];
        if (issue.name.empty()) {
            return AE_ERR_NOT_FOUND;
        }
        auto& entities = editor->GetActiveServices().GetEntityManager();
        auto& graph = editor->GetActiveServices().GetSceneGraph();
        auto queue = editor->GetDocumentRoots();
        std::unordered_set<Scene::Entity> seen;
        Scene::Entity found = Scene::kInvalidEntity;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const auto entity = queue[i];
            if (!entities.IsAlive(entity) || !seen.emplace(entity).second) {
                continue;
            }
            if (entities.HasComponent<Scene::NameComponent>(entity) &&
                entities.GetComponent<Scene::NameComponent>(entity).name == issue.name &&
                ReadLiveSlot(entities, entity, issue.field) == issue.guid) {
                if (found != Scene::kInvalidEntity) {
                    return AE_ERR_NOT_FOUND; // duplicated name and reference: don't guess
                }
                found = entity;
            }
            const auto children = graph.GetChildren(entities, entity);
            queue.insert(queue.end(), children.begin(), children.end());
        }
        if (found == Scene::kInvalidEntity) {
            return AE_ERR_NOT_FOUND;
        }
        editor->SelectEntity(found);
        return AE_OK;
    } catch (...) {
        return AE_ERR_FAILED;
    }
}

const AeAssetDoctorService kService{
    {sizeof(AeAssetDoctorService), 1U}, &ScanSavedLevel, &SelectIssueObject,
};

} // namespace

const AeAssetDoctorService* AssetDoctorServiceTable() noexcept { return &kService; }
void ResetAssetDoctorScan() noexcept { g_latest = {}; }

} // namespace AE::PluginServices
