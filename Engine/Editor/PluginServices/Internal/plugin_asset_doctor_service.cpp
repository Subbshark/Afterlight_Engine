// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "asset_doctor_scan.h"
#include "level_asset_metrics.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ae_file_envelope.h"
#include "jpeg_metadata.h"
#include "png_metadata.h"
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
constexpr std::uint64_t kMaxMaterialBytes = 512U * 1024U;
constexpr std::uint64_t kMaterialBudget = 64U * 1024U * 1024U;

struct Job final {
    std::atomic<bool> done{false};
    std::uint32_t state = AE_ASSET_DOCTOR_SCAN_FAILED;
    std::filesystem::file_time_type savedAt{};
    AssetDoctor::Scan report;
    std::vector<LevelAssetMetrics> metrics;
    bool budget = false;
};

struct LatestScan final {
    std::uint64_t id = 0U;
    const Plugins::PluginHostContext* owner = nullptr;
    Editor::Editor* editor = nullptr;
    const Core::EngineServices* services = nullptr;
    std::filesystem::path path;
    std::filesystem::file_time_type savedAt;
};

LatestScan g_latest;
std::shared_ptr<Job> g_job;
std::jthread g_worker;
std::uint64_t g_sequence = 0U;

AeResult CheckAccess(const AeHost* host, const Plugins::PluginHostContext*& context, Editor::Editor*& editor,
                     const bool budget = false) {
    context = Plugins::PluginHostContext::From(host);
    if (context == nullptr || !context->HasCapability(budget ? AE_CAPABILITY_EDITOR_LEVEL_ASSETS : AE_CAPABILITY_EDITOR_ASSET_DOCTOR)) {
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

std::filesystem::path FromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

using Registry = std::unordered_map<Asset::AssetGuid, std::filesystem::path>;

std::filesystem::path RealPath(const std::filesystem::path& root, const std::filesystem::path& path) {
    return path.is_absolute() ? path : root / path;
}

Resolution Resolve(const Registry& registry, const std::filesystem::path& root, const std::uint64_t guid) {
    const auto found = registry.find(Asset::AssetGuid{guid});
    if (found == registry.end() || found->second.empty()) {
        return {AE_ASSET_DOCTOR_UNREGISTERED, {}};
    }
    const auto& path = found->second;
    std::error_code error;
    const auto status = std::filesystem::status(RealPath(root, path), error);
    if (error == std::errc::no_such_file_or_directory || (!error && !std::filesystem::exists(status))) {
        return {AE_ASSET_DOCTOR_MISSING_FILE, Utf8(path)};
    }
    if (error || !std::filesystem::is_regular_file(status)) {
        return {AE_ASSET_DOCTOR_UNREADABLE_FILE, Utf8(path)};
    }
    return {0U, Utf8(path)};
}

std::optional<std::vector<AssetDoctor::Texture>> ReadMaterial(
    const std::filesystem::path& path, std::uint64_t& budget, std::stop_token stop) {
    if (stop.stop_requested() || budget == 0U) {
        return std::nullopt;
    }
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    std::uint64_t size = 0U;
    const auto header = in ? Asset::ReadAeFileHeader(in, size) : std::nullopt;
    if (!header || header->assetType != Asset::AssetKind::Material || size > kMaxMaterialBytes || size > budget) {
        return std::nullopt;
    }
    budget -= size;
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) || stop.stop_requested()) {
        return std::nullopt;
    }
    return AssetDoctor::ReadMaterialTextures(AssetDoctor::ParseScene(bytes));
}

LevelAssetMetrics MeasureAsset(const AssetDoctor::AssetUse& use, const std::filesystem::path& root,
                               std::uint64_t& imageReadBudget) {
    if (use.owner.resolution.reason != 0U) return {};
    const auto path = RealPath(root, FromUtf8(use.owner.resolution.path));
    std::error_code error;
    const auto status = std::filesystem::status(path, error);
    if (error || !std::filesystem::is_regular_file(status)) return {};
    const auto size = std::filesystem::file_size(path, error);
    if (error || size == 0U) return {};
    std::ifstream in(path, std::ios::binary);
    if (!in) return {size};

    std::uint64_t payloadBytes = 0;
    const auto header = Asset::ReadAeFileHeader(in, payloadBytes);
    if (header) {
        if (static_cast<std::uint32_t>(header->assetType) != use.kind) return {size};
        auto result = ReadNativeLevelAssetMetrics(in, use.kind, payloadBytes);
        result.bytes = size;
        return result;
    }
    if (use.kind != AE_ASSET_KIND_TEXTURE) return {size};
    auto ext = path.extension().string();
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    const bool png = ext == ".png";
    if (!png && ext != ".jpg" && ext != ".jpeg") return {size};
    const std::uint64_t readSize = std::min<std::uint64_t>({size, png ? 33ULL : 65536ULL, imageReadBudget});
    if (readSize == 0U) return {size};
    imageReadBudget -= readSize;
    std::vector<std::byte> prefix(static_cast<std::size_t>(readSize));
    in.clear();
    if (!in.seekg(0) || !in.read(reinterpret_cast<char*>(prefix.data()),
                                 static_cast<std::streamsize>(prefix.size()))) return {size};
    if (png) {
        if (const auto info = Asset::ParsePngMetadata(prefix)) return {size, 0, info->width, info->height, true};
    } else if (const auto info = Asset::ParseJpegMetadata(prefix)) {
        return {size, 0, info->width, info->height, true};
    }
    return {size};
}

void RunScan(Job& job, const std::filesystem::path& path, const std::filesystem::path& root,
             std::vector<Asset::AssetRecord> records, std::stop_token stop) {
    if (path.empty()) {
        job.state = AE_ASSET_DOCTOR_NO_SAVED_LEVEL;
        return;
    }
    std::error_code error;
    const auto status = std::filesystem::status(path, error);
    if (error == std::errc::no_such_file_or_directory || (!error && !std::filesystem::exists(status))) {
        job.state = AE_ASSET_DOCTOR_NO_SAVED_LEVEL;
        return;
    }
    if (error || !std::filesystem::is_regular_file(status)) {
        job.state = AE_ASSET_DOCTOR_UNREADABLE_LEVEL;
        return;
    }
    job.savedAt = std::filesystem::last_write_time(path, error);
    if (error) {
        job.state = AE_ASSET_DOCTOR_UNREADABLE_LEVEL;
        return;
    }
    std::ifstream in(path, std::ios::binary);
    std::uint64_t size = 0U;
    const auto header = in ? Asset::ReadAeFileHeader(in, size) : std::nullopt;
    if (!in && !header) {
        job.state = AE_ASSET_DOCTOR_UNREADABLE_LEVEL;
        return;
    }
    if (!header || header->assetType != Asset::AssetKind::Scene) {
        job.state = AE_ASSET_DOCTOR_UNSUPPORTED_LEVEL;
        return;
    }
    if (size > kMaxSceneBytes) {
        job.state = AE_ASSET_DOCTOR_LEVEL_TOO_LARGE;
        return;
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
        job.state = AE_ASSET_DOCTOR_UNREADABLE_LEVEL;
        return;
    }
    Registry registry;
    registry.reserve(records.size());
    for (auto& record : records) {
        if (stop.stop_requested()) {
            return;
        }
        registry.emplace(record.guid, std::move(record.path));
    }
    std::uint64_t budget = kMaterialBudget;
    const auto payload = AssetDoctor::ParseScene(bytes);
    auto report = AssetDoctor::ScanJson(payload, job.budget ? 0U : AE_ASSET_DOCTOR_MAX_ROWS,
        [&](const std::uint64_t guid) { return Resolve(registry, root, guid); },
        [&](const std::string& assetPath) { return ReadMaterial(RealPath(root, FromUtf8(assetPath)), budget, stop); },
        stop, job.budget);
    if (!report) {
        job.state = AE_ASSET_DOCTOR_UNSUPPORTED_LEVEL;
        return;
    }
    if (std::filesystem::last_write_time(path, error) != job.savedAt || error) {
        job.state = AE_ASSET_DOCTOR_UNREADABLE_LEVEL;
        return;
    }
    if (job.budget) {
        std::uint64_t imageReadBudget = 16ULL * 1024ULL * 1024ULL;
        job.metrics.reserve(report->uses.size());
        for (const auto& use : report->uses) {
            if (stop.stop_requested()) return;
            job.metrics.push_back(MeasureAsset(use, root, imageReadBudget));
        }
        if (std::filesystem::last_write_time(path, error) != job.savedAt || error) {
            job.state = AE_ASSET_DOCTOR_UNREADABLE_LEVEL;
            return;
        }
    }
    job.report = std::move(*report);
    job.state = AE_ASSET_DOCTOR_SCANNED;
}

AeResult BeginScanMode(const AeHost* host, std::uint64_t* id, const bool budget) {
    const Plugins::PluginHostContext* context = nullptr;
    Editor::Editor* editor = nullptr;
    if (const AeResult access = CheckAccess(host, context, editor, budget); access != AE_OK) {
        return access;
    }
    if (id == nullptr) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    if (!IsEditingLevel(*editor) || (g_job && !g_job->done.load(std::memory_order_acquire))) {
        return AE_ERR_BUSY;
    }
    try {
        if (g_worker.joinable()) {
            g_worker.join(); // only a worker that has published completion
        }
        auto& services = editor->GetActiveServices();
        auto path = editor->GetActiveScenePath();
        const auto root = BoundProjectRoot();
        auto records = services.GetAssetDatabase().GetRegisteredAssets();
        auto job = std::make_shared<Job>();
        job->budget = budget;
        g_latest = {++g_sequence, context, editor, &services, path, {}};
        g_worker = std::jthread([job, path = std::move(path), root, records = std::move(records)](std::stop_token stop) mutable {
            try {
                RunScan(*job, path, root, std::move(records), stop);
            } catch (...) {
                job->state = AE_ASSET_DOCTOR_SCAN_FAILED;
            }
            job->done.store(true, std::memory_order_release);
        });
        g_job = std::move(job);
        *id = g_latest.id;
        return AE_OK;
    } catch (...) {
        g_latest = {};
        return AE_ERR_FAILED;
    }
}

AeResult BeginScan(const AeHost* host, std::uint64_t* id) { return BeginScanMode(host, id, false); }
AeResult BeginBudget(const AeHost* host, std::uint64_t* id) { return BeginScanMode(host, id, true); }

AeResult PollScan(const AeHost* host, const std::uint64_t id, AeAssetDoctorSummary* out,
                  AeAssetDoctorIssue* rows, const std::uint32_t capacity) {
    const Plugins::PluginHostContext* context = nullptr;
    Editor::Editor* editor = nullptr;
    if (const AeResult access = CheckAccess(host, context, editor); access != AE_OK) {
        return access;
    }
    if (out == nullptr || out->structSize < sizeof(*out) || (capacity != 0U && rows == nullptr)) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    if (!g_job || g_job->budget || id == 0U || id != g_latest.id || context != g_latest.owner || editor != g_latest.editor) {
        return AE_ERR_NOT_FOUND;
    }
    if (!IsEditingLevel(*editor) || &editor->GetActiveServices() != g_latest.services ||
        editor->GetActiveScenePath() != g_latest.path) {
        g_worker.request_stop();
        g_latest = {};
        return AE_ERR_NOT_FOUND;
    }
    if (!g_job->done.load(std::memory_order_acquire)) {
        return AE_ERR_BUSY;
    }

    try {
        AeAssetDoctorSummary info{};
        info.structSize = sizeof(info);
        info.state = g_job->state;
        info.scanId = id;
        info.unsavedEdits = editor->IsSceneDirty() ? 1U : 0U;
        CopyText(info.levelName, Utf8(g_latest.path.filename()));
        if (info.state == AE_ASSET_DOCTOR_SCANNED) {
            std::error_code error;
            if (std::filesystem::last_write_time(g_latest.path, error) != g_job->savedAt || error) {
                g_latest = {};
                return AE_ERR_NOT_FOUND;
            }
            const auto& report = g_job->report;
            info.referenceCount = report.references;
            info.issueCount = report.issues;
            info.materialCount = report.materials;
            info.textureReferenceCount = report.textures;
            info.writtenRows = static_cast<std::uint32_t>(std::min(report.rows.size(), static_cast<std::size_t>(capacity)));
            for (std::uint32_t i = 0; i < info.writtenRows; ++i) {
                const auto& issue = report.rows[i];
                auto& row = rows[i];
                row = {};
                row.assetGuid = issue.guid;
                row.localId = issue.localId;
                row.reason = issue.resolution.reason;
                CopyText(row.objectName, issue.name);
                CopyText(row.slot, AssetDoctor::kFields[issue.field].label);
                CopyText(row.assetPath, issue.resolution.path);
                CopyText(row.materialPath, issue.materialPath);
                if (!issue.materialPath.empty()) {
                    CopyText(row.materialName, Utf8(FromUtf8(issue.materialPath).filename()));
                }
                CopyText(row.textureSlot, issue.textureSlot);
            }
            g_latest.savedAt = g_job->savedAt;
        }
        *out = info;
        return AE_OK;
    } catch (...) {
        return AE_ERR_FAILED;
    }
}

AeResult PollBudget(const AeHost* host, const std::uint64_t id, AeLevelAssetReport* out,
                    AeLevelAssetRow* rows, const std::uint32_t capacity) {
    const Plugins::PluginHostContext* context = nullptr;
    Editor::Editor* editor = nullptr;
    if (const AeResult access = CheckAccess(host, context, editor, true); access != AE_OK) return access;
    if (out == nullptr || out->structSize < sizeof(*out) || (capacity != 0U && rows == nullptr)) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    if (!g_job || !g_job->budget || id == 0U || id != g_latest.id ||
        context != g_latest.owner || editor != g_latest.editor) return AE_ERR_NOT_FOUND;
    if (!IsEditingLevel(*editor) || &editor->GetActiveServices() != g_latest.services ||
        editor->GetActiveScenePath() != g_latest.path) {
        g_worker.request_stop();
        g_latest = {};
        return AE_ERR_NOT_FOUND;
    }
    if (!g_job->done.load(std::memory_order_acquire)) return AE_ERR_BUSY;
    try {
        AeLevelAssetReport info{};
        info.structSize = sizeof(info);
        info.state = g_job->state;
        info.scanId = id;
        info.unsavedEdits = editor->IsSceneDirty() ? 1U : 0U;
        CopyText(info.levelName, Utf8(g_latest.path.filename()));
        if (info.state == AE_ASSET_DOCTOR_SCANNED) {
            std::error_code error;
            if (std::filesystem::last_write_time(g_latest.path, error) != g_job->savedAt || error) {
                g_latest = {};
                return AE_ERR_NOT_FOUND;
            }
            const auto& report = g_job->report;
            info.uniqueAssets = static_cast<std::uint32_t>(report.uses.size());
            info.writtenRows = std::min(info.uniqueAssets, capacity);
            info.uninspectedMaterials = report.uninspectedMaterials;
            for (std::uint32_t i = 0U; i < info.writtenRows; ++i) {
                const auto& use = report.uses[i];
                const auto& metric = g_job->metrics[i];
                auto& row = rows[i];
                row = {};
                row.guid = use.owner.guid;
                row.kind = use.kind;
                row.references = use.references;
                row.storedBytes = metric.bytes;
                row.triangles = metric.triangles;
                row.width = metric.width;
                row.height = metric.height;
                if (metric.known) row.flags |= AE_LEVEL_ASSETS_HAS_METRICS;
                if (!info.unsavedEdits && !use.owner.name.empty()) row.flags |= AE_LEVEL_ASSETS_CAN_SELECT;
                CopyText(row.name, use.owner.name);
                CopyText(row.path, use.owner.resolution.path);
            }
            g_latest.savedAt = g_job->savedAt;
        }
        *out = info;
        return AE_OK;
    } catch (...) {
        return AE_ERR_FAILED;
    }
}

AeResult CancelMode(const AeHost* host, const std::uint64_t id, const bool budget) {
    const Plugins::PluginHostContext* context = nullptr;
    Editor::Editor* editor = nullptr;
    if (const AeResult access = CheckAccess(host, context, editor, budget); access != AE_OK) {
        return access;
    }
    if (!g_job || g_job->budget != budget || id == 0U || id != g_latest.id || context != g_latest.owner || editor != g_latest.editor) {
        return AE_ERR_NOT_FOUND;
    }
    g_worker.request_stop();
    g_latest = {};
    return AE_OK;
}

AeResult CancelScan(const AeHost* host, std::uint64_t id) { return CancelMode(host, id, false); }
AeResult CancelBudget(const AeHost* host, std::uint64_t id) { return CancelMode(host, id, true); }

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

AeResult SelectMode(const AeHost* host, const std::uint64_t id, const std::uint32_t row, const bool budget) {
    const Plugins::PluginHostContext* context = nullptr;
    Editor::Editor* editor = nullptr;
    if (const AeResult access = CheckAccess(host, context, editor, budget); access != AE_OK) {
        return access;
    }
    if (id == 0U || id != g_latest.id || context != g_latest.owner || editor != g_latest.editor ||
        !g_job || g_job->budget != budget || !g_job->done.load(std::memory_order_acquire) ||
        row >= (budget ? g_job->report.uses.size() : g_job->report.rows.size())) {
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
        const Issue& issue = budget ? g_job->report.uses[row].owner : g_job->report.rows[row];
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
                ReadLiveSlot(entities, entity, issue.field) == issue.ownerGuid) {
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

AeResult SelectIssueObject(const AeHost* host, std::uint64_t id, std::uint32_t row) {
    return SelectMode(host, id, row, false);
}
AeResult SelectAssetOwner(const AeHost* host, std::uint64_t id, std::uint32_t row) {
    return SelectMode(host, id, row, true);
}

const AeLevelAssetsService kLevelAssets{
    {sizeof(AeLevelAssetsService), 1U}, &BeginBudget, &PollBudget, &CancelBudget, &SelectAssetOwner,
};

const AeAssetDoctorService kService{
    {sizeof(AeAssetDoctorService), 1U}, &BeginScan, &PollScan, &CancelScan, &SelectIssueObject,
};

} // namespace

const AeAssetDoctorService* AssetDoctorServiceTable() noexcept { return &kService; }
const AeLevelAssetsService* LevelAssetsServiceTable() noexcept { return &kLevelAssets; }
void ResetAssetDoctorScan() noexcept {
    g_worker.request_stop();
    g_latest = {};
}

} // namespace AE::PluginServices
