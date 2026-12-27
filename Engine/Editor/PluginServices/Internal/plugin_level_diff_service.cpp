// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "level_diff_model.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>
#include <unordered_set>

#include "ae_file_envelope.h"
#include "editor.h"
#include "name_component.h"
#include "plugin_host_context.h"
#include "plugin_services_editor.h"
#include "plugin_services_internal.h"

namespace AE::PluginServices {
namespace {
namespace LD = LevelDiff;
namespace fs = std::filesystem;
constexpr std::uint64_t kMaxBytes = 16 * 1024 * 1024;

enum class Operation { Capture, Pick, Compare };
struct Stamp {
    fs::file_time_type time{};
    std::uintmax_t bytes{};
    bool operator==(const Stamp&) const = default;
};
struct Source {
    std::shared_ptr<const LD::Snapshot> snapshot;
    std::string label;
};
struct Work {
    std::atomic_bool done{};
    Operation operation{};
    std::uint64_t token{};
    Source source;
    std::optional<LD::Report> report;
    std::optional<Stamp> stamp;
    std::string error = "Could not read this saved Level.";
};
struct Session {
    const Plugins::PluginHostContext* owner{};
    const void* services{};
    fs::path level;
    Source baseline;
    std::optional<LD::Report> report;
    std::optional<Stamp> compared;
    std::string message;
    bool error{};
    std::uint64_t token{};
};
Session g_session;
std::shared_ptr<Work> g_work;
std::jthread g_worker;
std::uint64_t g_token{};

void Reset() noexcept {
    g_worker.request_stop();
    g_session = {};
    g_session.token = ++g_token;
}
bool EditLevel(Editor::Editor& editor) {
    return !editor.IsEntityDocumentActive() && editor.GetPlayModeState() == Editor::EditorPlayModeState::Edit;
}
AeResult Access(const AeHost* host, Editor::Editor*& editor) {
    const auto* owner = Plugins::PluginHostContext::From(host);
    if (!owner || !owner->HasCapability(AE_CAPABILITY_EDITOR_LEVEL_DIFF)) return AE_ERR_DENIED;
    if (owner->IsShuttingDown()) return AE_ERR_SHUTTING_DOWN;
    if (std::this_thread::get_id() != BoundUiThread()) return AE_ERR_WRONG_THREAD;
    editor = BoundEditor();
    if (!editor) return AE_ERR_NOT_FOUND;
    if (EditLevel(*editor) && (g_session.owner != owner || g_session.services != &editor->GetActiveServices() ||
                               g_session.level != editor->GetActiveScenePath())) {
        Reset();
        g_session.owner = owner;
        g_session.services = &editor->GetActiveServices();
        g_session.level = editor->GetActiveScenePath();
    }
    return AE_OK;
}
std::optional<Stamp> FileStamp(const fs::path& path) {
    std::error_code error;
    const auto bytes = fs::file_size(path, error);
    if (error) return std::nullopt;
    const auto time = fs::last_write_time(path, error);
    if (error) return std::nullopt;
    return Stamp{time, bytes};
}
std::string Name(const fs::path& path) {
    const auto utf8 = path.filename().generic_u8string();
    return std::string(utf8.begin(), utf8.end());
}
std::string SavedTime(const Stamp& stamp) {
    using namespace std::chrono;
    const auto time = floor<seconds>(file_clock::to_sys(stamp.time));
    const auto day = floor<days>(time);
    const year_month_day date{day};
    const hh_mm_ss clock{time - day};
    char text[48]{};
    std::snprintf(text, sizeof(text), "%04d-%02u-%02u %02d:%02d:%02d UTC", int(date.year()), unsigned(date.month()),
                  unsigned(date.day()), int(clock.hours().count()), int(clock.minutes().count()), int(clock.seconds().count()));
    return text;
}
template<std::size_t N> void Copy(char (&out)[N], std::string_view in) {
    auto end = std::min(N - 1, in.size());
    while (end && end < in.size() && (static_cast<unsigned char>(in[end]) & 0xc0U) == 0x80U) --end;
    std::copy_n(in.data(), end, out);
    out[end] = '\0';
}
bool Busy() { return g_work && !g_work->done.load(std::memory_order_acquire); }
bool Stale() { return g_session.compared && FileStamp(g_session.level) != g_session.compared; }

void Read(Work& work, const fs::path& path, const std::shared_ptr<const LD::Snapshot>& baseline, std::stop_token stop) {
    std::error_code error;
    if (!fs::is_regular_file(path, error)) {
        work.error = "No saved Level found. Save your Level, then try again.";
        return;
    }
    work.stamp = FileStamp(path);
    if (!work.stamp) return;
    std::ifstream stream(path, std::ios::binary);
    std::uint64_t bytes = 0;
    const auto header = stream ? Asset::ReadAeFileHeader(stream, bytes) : std::nullopt;
    if (!header || header->assetType != Asset::AssetKind::Scene) {
        work.error = "Not a supported Level asset.";
        return;
    }
    if (bytes > kMaxBytes) {
        work.error = "This saved Level exceeds the 16 MiB comparison limit.";
        return;
    }
    std::string content(static_cast<std::size_t>(bytes), '\0');
    if (!stream.read(content.data(), static_cast<std::streamsize>(content.size())) || stop.stop_requested()) return;
    auto parsed = LD::Parse(content, stop);
    if (!parsed) {
        work.error = "Invalid or unsupported Level data. Nothing was compared.";
        return;
    }
    if (work.operation == Operation::Compare && baseline) {
        work.report = LD::Compare(*baseline, *parsed, stop);
        if (!work.report) return;
    } else {
        work.source.snapshot = std::make_shared<const LD::Snapshot>(std::move(*parsed));
        work.source.label = Name(path) + "  |  " + SavedTime(*work.stamp) +
            (work.operation == Operation::Capture ? "  (captured)" : "  (picked copy)");
    }
    if (FileStamp(path) != work.stamp) {
        work.source = {};
        work.report.reset();
        work.error = "The file changed during the read. Try again after saving.";
        return;
    }
    work.error.clear();
}
void Publish() {
    if (!g_work || Busy()) return;
    if (g_work->token == g_session.token) {
        g_session.error = !g_work->error.empty();
        g_session.message = std::move(g_work->error);
        if (g_work->source.snapshot) g_session.baseline = std::move(g_work->source);
        g_session.report = std::move(g_work->report);
        g_session.compared = g_session.report ? g_work->stamp : std::nullopt;
    }
    g_work.reset();
}
AeResult Begin(const Operation operation, fs::path path) {
    if (Busy()) return AE_ERR_BUSY;
    Publish();
    if (operation == Operation::Compare && !g_session.baseline.snapshot) return AE_ERR_NOT_FOUND;
    if (path.empty()) return AE_ERR_NOT_FOUND;
    auto work = std::make_shared<Work>();
    work->operation = operation;
    work->token = ++g_token;
    if (g_worker.joinable()) g_worker.join(); // only after done was published
    g_worker = std::jthread([work, path = std::move(path), baseline = g_session.baseline.snapshot](std::stop_token stop) {
        try { Read(*work, path, baseline, stop); }
        catch (...) { work->report.reset(); work->source = {}; }
        work->done.store(true, std::memory_order_release);
    });
    g_session.token = work->token;
    g_session.error = false;
    g_session.report.reset();
    g_session.compared.reset();
    g_session.message = operation == Operation::Compare ? "Comparing saved Level versions..." : "Reading baseline...";
    g_work = std::move(work);
    return AE_OK;
}
template<Operation Op> AeResult Start(const AeHost* host) try {
    Editor::Editor* editor{};
    if (const auto result = Access(host, editor); result != AE_OK) return result;
    if (!EditLevel(*editor)) return AE_ERR_BUSY;
    return Begin(Op, g_session.level);
} catch (...) { return AE_ERR_FAILED; }

AeResult Choose(const AeHost* host) try {
    Editor::Editor* editor{};
    if (const auto result = Access(host, editor); result != AE_OK) return result;
    if (!EditLevel(*editor) || Busy() || g_session.level.empty()) return AE_ERR_BUSY;
    Publish();
    Editor::FilePickerRequest request;
    request.title = "Choose older saved Level";
    request.extensions = {".alevel", ".asset", ".aescene"};
    // Scenes are not ordinary registered asset suffixes. The worker verifies the envelope
    // kind after the user picks a file, without making directory browsing read any scene bytes.
    const auto root = editor->GetActiveServices().GetProjectFileIndex().GetSnapshot().contentRoot;
    const auto relative = g_session.level.parent_path().lexically_relative(root);
    if (!relative.empty() && *relative.begin() != "..") request.startDirectory = relative;
    const auto owner = g_session.owner;
    const auto token = g_session.token;
    request.onPick = [owner, token](const fs::path& path) {
        auto* active = BoundEditor();
        if (!active || !EditLevel(*active) || g_session.token != token || g_session.owner != owner ||
            &active->GetActiveServices() != g_session.services || active->GetActiveScenePath() != g_session.level) return;
        try { static_cast<void>(Begin(Operation::Pick, path)); }
        catch (...) { g_session.error = true; g_session.message = "Could not read the chosen Level."; }
    };
    editor->OpenFilePicker(std::move(request));
    return AE_OK;
} catch (...) { return AE_ERR_FAILED; }

AeResult Cancel(const AeHost* host) try {
    Editor::Editor* editor{};
    if (const auto result = Access(host, editor); result != AE_OK) return result;
    g_worker.request_stop();
    g_session.token = ++g_token;
    g_session.report.reset();
    g_session.compared.reset();
    g_session.error = false;
    g_session.message = "Comparison cleared.";
    return AE_OK;
} catch (...) { return AE_ERR_FAILED; }

AeResult State(const AeHost* host, AeLevelDiffState* out) try {
    if (!out || out->structSize < sizeof(*out)) return AE_ERR_INVALID_ARGUMENT;
    Editor::Editor* editor{};
    if (const auto result = Access(host, editor); result != AE_OK) return result;
    *out = {};
    out->structSize = sizeof(*out);
    if (!EditLevel(*editor)) {
        Copy(out->message, "Return to the Level in Edit mode to compare.");
        return AE_OK;
    }
    Publish();
    out->revision = g_session.token;
    out->dirty = editor->IsSceneDirty();
    out->canRead = !g_session.level.empty();
    out->stale = Stale();
    if (g_work && g_work->token == g_session.token) out->phase = AE_LEVEL_DIFF_LOADING;
    else if (g_session.error) out->phase = AE_LEVEL_DIFF_ERROR;
    else if (g_session.report) out->phase = AE_LEVEL_DIFF_DONE;
    else if (g_session.baseline.snapshot) out->phase = AE_LEVEL_DIFF_READY;
    Copy(out->current, g_session.level.empty() ? "Untitled Level" : Name(g_session.level) +
         (g_session.compared ? "  |  " + SavedTime(*g_session.compared) : ""));
    Copy(out->baseline, g_session.baseline.label);
    Copy(out->message, g_session.message);
    if (const auto& report = g_session.report) {
        out->added = report->added;
        out->removed = report->removed;
        out->changed = report->changed;
        out->unmatched = report->unmatched;
        out->rows = static_cast<std::uint32_t>(report->rows.size());
    }
    return AE_OK;
} catch (...) { return AE_ERR_FAILED; }

const LD::Row* Find(std::uint64_t revision, std::uint32_t row) {
    return g_session.report && g_session.token == revision && row < g_session.report->rows.size()
        ? &g_session.report->rows[row] : nullptr;
}
bool Selectable(const LD::Row& row) {
    return row.kind == AE_LEVEL_DIFF_CHANGED || row.kind == AE_LEVEL_DIFF_ADDED;
}
AeResult Row(const AeHost* host, std::uint64_t rev, std::uint32_t index, AeLevelDiffRow* out) try {
    if (!out || out->structSize < sizeof(*out)) return AE_ERR_INVALID_ARGUMENT;
    Editor::Editor* editor{};
    if (const auto result = Access(host, editor); result != AE_OK) return result;
    const auto* value = EditLevel(*editor) ? Find(rev, index) : nullptr;
    if (!value) return AE_ERR_NOT_FOUND;
    *out = {};
    out->structSize = sizeof(*out);
    out->kind = value->kind;
    out->fields = static_cast<std::uint32_t>(value->fields.size());
    out->omitted = value->omitted;
    out->canSelect = Selectable(*value);
    Copy(out->name, value->name);
    Copy(out->components, value->components);
    return AE_OK;
} catch (...) { return AE_ERR_FAILED; }
AeResult Field(const AeHost* host, std::uint64_t rev, std::uint32_t index, std::uint32_t field, AeLevelDiffField* out) try {
    if (!out || out->structSize < sizeof(*out)) return AE_ERR_INVALID_ARGUMENT;
    Editor::Editor* editor{};
    if (const auto result = Access(host, editor); result != AE_OK) return result;
    const auto* value = EditLevel(*editor) ? Find(rev, index) : nullptr;
    if (!value || field >= value->fields.size()) return AE_ERR_NOT_FOUND;
    const auto& item = value->fields[field];
    *out = {};
    out->structSize = sizeof(*out);
    Copy(out->property, item.property);
    Copy(out->before, item.before);
    Copy(out->after, item.after);
    return AE_OK;
} catch (...) { return AE_ERR_FAILED; }

AeResult Select(const AeHost* host, std::uint64_t rev, std::uint32_t index) try {
    Editor::Editor* editor{};
    if (const auto result = Access(host, editor); result != AE_OK) return result;
    if (!EditLevel(*editor) || editor->IsSceneDirty() || Stale()) return AE_ERR_BUSY;
    const auto* row = Find(rev, index);
    if (!row || !Selectable(*row)) return AE_ERR_NOT_FOUND;
    auto& services = editor->GetActiveServices();
    auto& entities = services.GetEntityManager();
    auto& graph = services.GetSceneGraph();
    auto queue = editor->GetDocumentRoots();
    std::unordered_set<Scene::Entity> seen;
    auto match = Scene::kInvalidEntity;
    for (std::size_t index = 0; index < queue.size(); ++index) {
        const auto entity = queue[index];
        if (!entities.IsAlive(entity) || !seen.emplace(entity).second) continue;
        if (entities.HasComponent<Scene::NameComponent>(entity) &&
            entities.GetComponent<Scene::NameComponent>(entity).name == row->name) {
            if (match != Scene::kInvalidEntity) return AE_ERR_NOT_FOUND;
            match = entity;
        }
        const auto children = graph.GetChildren(entities, entity);
        queue.insert(queue.end(), children.begin(), children.end());
    }
    if (match == Scene::kInvalidEntity) return AE_ERR_NOT_FOUND;
    editor->SelectEntity(match);
    return AE_OK;
} catch (...) { return AE_ERR_FAILED; }

const AeLevelDiffService kLevelDiff{
    {sizeof(AeLevelDiffService), AE_LEVEL_DIFF_INTERFACE},
    &Start<Operation::Capture>, &Choose, &Start<Operation::Compare>, &Cancel, &State, &Row, &Field, &Select
};
} // namespace

const AeLevelDiffService* LevelDiffServiceTable() noexcept { return &kLevelDiff; }
void ResetLevelDiff() noexcept { Reset(); }
} // namespace AE::PluginServices
