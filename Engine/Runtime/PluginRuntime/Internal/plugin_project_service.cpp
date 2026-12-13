// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "plugin_runtime_internal.h"

#include "ae_file_envelope.h"
#include "asset_type_registry.h"
#include "i_asset_database.h"
#include "i_project_file_index.h"
#include "plugin_services_runtime.h"
#include "plugin_host_context.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <thread>
#include <mutex>
#include <optional>
#include <string>

namespace AE::PluginRuntime {

namespace {

struct Bound final {
    Asset::IProjectFileIndex* index = nullptr;
    const Asset::IAssetDatabase* database = nullptr;
    bool initializedByEnumeration = false;
    std::thread::id hostThread{};
};

std::mutex g_mutex;
Bound g_bound;

Bound Current() {
    std::scoped_lock lock(g_mutex);
    return g_bound;
}

std::optional<Asset::ProjectFileSnapshot> EnumerationSnapshot() {
    std::scoped_lock lock(g_mutex);
    if (g_bound.index == nullptr) {
        return std::nullopt;
    }
    // The editor normally refreshes its project snapshot. Standalone (including Android) does not
    // have an editor tick: let the first explicit enumeration take one read-only snapshot if needed.
    // A failed walk is not retried on every SDK query; an editor can still refresh it independently.
    if (!g_bound.initializedByEnumeration && g_bound.database != nullptr) {
        g_bound.initializedByEnumeration = true;
        if (g_bound.index->GetRefreshGeneration() == 0U) {
            static_cast<void>(g_bound.index->Refresh(*g_bound.database));
        }
    }
    return g_bound.index->GetSnapshot();
}

/// Copies `text` to `buffer` (NUL-terminated, cut to `capacity`); the size it needs, NUL included.
std::uint32_t CopyOut(const std::string& text, char* buffer, const std::uint32_t capacity) {
    const std::uint32_t needed = static_cast<std::uint32_t>(text.size() + 1U);
    if (buffer != nullptr && capacity > 0U) {
        const std::uint32_t count = std::min<std::uint32_t>(capacity - 1U, static_cast<std::uint32_t>(text.size()));
        std::memcpy(buffer, text.data(), count);
        buffer[count] = '\0';
    }
    return needed;
}

std::string Utf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path FromUtf8(const char* text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text)));
}

std::uint32_t CopyContentRoot(const AeHost*, char* buffer, const std::uint32_t capacity) {
    const Bound bound = Current();
    if (bound.index == nullptr) {
        return 0U;
    }
    const std::filesystem::path root = bound.index->GetContentRoot();
    return root.empty() ? 0U : CopyOut(Utf8(root), buffer, capacity);
}

std::uint32_t ListFiles(const AeHost*, const char* extension, AeProjectFileFn callback, void* user) {
    if (callback == nullptr) {
        return 0U;
    }
    const auto snapshot = EnumerationSnapshot();
    if (!snapshot) {
        return 0U;
    }
    std::uint32_t count = 0U;
    for (const Asset::ProjectFileEntry& entry : snapshot->entries) {
        if (entry.kind != Asset::ProjectFileEntryKind::File) {
            continue;
        }
        if (extension != nullptr && entry.relativePath.extension() != extension) {
            continue;
        }
        callback(user, Utf8(entry.relativePath).c_str(), entry.registeredAssetGuid.has_value() ? entry.registeredAssetGuid->value : 0U);
        ++count;
    }
    return count;
}

std::uint32_t ResolveGuid(const AeHost*, const std::uint64_t guid, char* buffer, const std::uint32_t capacity) {
    const Bound bound = Current();
    if (bound.database == nullptr || guid == 0U) {
        return 0U;
    }
    const std::filesystem::path path = bound.database->Resolve(Asset::AssetGuid{guid});
    return path.empty() ? 0U : CopyOut(Utf8(path), buffer, capacity);
}

std::uint32_t ListAssets(const AeHost*, const std::uint32_t kind, AeProjectFileFn callback, void* user) {
    if (callback == nullptr) {
        return 0U;
    }
    const auto snapshot = EnumerationSnapshot();
    if (!snapshot) {
        return 0U;
    }
    std::uint32_t count = 0U;
    for (const Asset::ProjectFileEntry& entry : snapshot->entries) {
        if (entry.kind != Asset::ProjectFileEntryKind::File || !entry.registeredAssetGuid.has_value() ||
            !Asset::IsCookableNativeEnvelopeExtension(entry.relativePath.extension().string())) {
            continue;
        }
        const std::optional<Asset::AeFileHeader> header =
            Asset::ReadAeFileHeader(snapshot->contentRoot / entry.relativePath);
        if (!header.has_value() || static_cast<std::uint32_t>(header->assetType) != kind) {
            continue;
        }
        const std::string relative = Utf8(entry.relativePath);
        callback(user, relative.c_str(), entry.registeredAssetGuid->value);
        ++count;
    }
    return count;
}

std::uint32_t ReadAssetFile(const AeHost*, const char* absolutePath, const std::uint32_t kind, std::uint8_t* data,
                            const std::uint32_t capacity) try {
    if (absolutePath == nullptr) {
        return 0U;
    }
    // Keep legacy loose-file behavior, but validate and copy through one open stream.
    std::ifstream file(FromUtf8(absolutePath), std::ios::binary);
    std::uint64_t payloadSize = 0U;
    const auto header = Asset::ReadAeFileHeader(file, payloadSize);
    if (!header || static_cast<std::uint32_t>(header->assetType) != kind ||
        payloadSize == 0U || payloadSize > UINT32_MAX) {
        return 0U;
    }
    const auto count = std::min<std::uint64_t>(capacity, payloadSize);
    if (data != nullptr && count != 0U &&
        !file.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(count))) {
        return 0U;
    }
    return static_cast<std::uint32_t>(payloadSize);
} catch (...) {
    return 0U;
}

AeResult ReadProjectAssetRange(const AeHost* host, const char* absolutePath, const std::uint32_t kind,
                               const std::uint64_t offset, std::uint8_t* data, const std::uint32_t capacity,
                               AeProjectAssetRead* out) try {
    if (absolutePath == nullptr || out == nullptr || out->structSize < sizeof(AeProjectAssetRead) ||
        (capacity != 0U && data == nullptr)) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    *out = {sizeof(AeProjectAssetRead), 0U, 0U};
    const Bound bound = Current();
    if (bound.index == nullptr) {
        return AE_ERR_UNSUPPORTED;
    }
    if (std::this_thread::get_id() != bound.hostThread) {
        return AE_ERR_WRONG_THREAD;
    }
    const auto* context = Plugins::PluginHostContext::From(host);
    if (context == nullptr || !context->HasCapability(AE_CAPABILITY_PROJECT_READ)) {
        return AE_ERR_DENIED;
    }
    if (context->IsShuttingDown()) {
        return AE_ERR_SHUTTING_DOWN;
    }

    namespace fs = std::filesystem;
    const auto requested = FromUtf8(absolutePath);
    if (!requested.is_absolute()) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    const auto contentRoot = bound.index->GetContentRoot();
    if (contentRoot.empty()) {
        return AE_ERR_UNSUPPORTED;
    }
    std::error_code error;
    const auto root = fs::canonical(contentRoot, error);
    if (error || !fs::is_directory(root, error) || error) {
        return AE_ERR_UNSUPPORTED;
    }
    const auto path = fs::canonical(requested, error);
    if (error) {
        return error == std::errc::no_such_file_or_directory ? AE_ERR_NOT_FOUND : AE_ERR_FAILED;
    }
    const auto relative = path.lexically_relative(root);
    if (relative.empty() || relative == "." || relative.is_absolute() || *relative.begin() == "..") {
        return AE_ERR_DENIED;
    }
    if (!fs::is_regular_file(path, error) || error) {
        return AE_ERR_NOT_FOUND;
    }

    std::ifstream file(path, std::ios::binary);
    std::uint64_t payloadSize = 0U;
    const auto header = Asset::ReadAeFileHeader(file, payloadSize);
    if (!header || static_cast<std::uint32_t>(header->assetType) != kind) {
        return AE_ERR_FAILED;
    }
    if (offset > payloadSize) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    const auto count = std::min<std::uint64_t>(capacity, payloadSize - offset);
    if (count != 0U) {
        // The envelope parser already bounds payloadSize; offset + header fits the stream offset.
        file.seekg(static_cast<std::streamoff>(Asset::kAeFileEnvelopeHeaderBytes + offset), std::ios::beg);
        if (!file || !file.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(count))) {
            return AE_ERR_FAILED;
        }
    }
    *out = {sizeof(AeProjectAssetRead), static_cast<std::uint32_t>(count), payloadSize};
    return AE_OK;
} catch (...) {
    return AE_ERR_FAILED;
}

const AeProjectService kTable{
    {static_cast<std::uint32_t>(sizeof(AeProjectService)), 3U},
    &CopyContentRoot,
    &ListFiles,
    &ResolveGuid,
    &ReadAssetFile,
    &ListAssets,
    &ReadProjectAssetRange,
};

} // namespace

const AeProjectService* ProjectServiceTable() noexcept {
    return &kTable;
}

void BindProject(Asset::IProjectFileIndex* index, const Asset::IAssetDatabase* database) {
    std::scoped_lock lock(g_mutex);
    g_bound = Bound{index, database, false, std::this_thread::get_id()};
}

void UnbindProject(const Asset::IProjectFileIndex* index) {
    std::scoped_lock lock(g_mutex);
    if (g_bound.index == index) {
        g_bound = Bound{};
    }
}

} // namespace AE::PluginRuntime
