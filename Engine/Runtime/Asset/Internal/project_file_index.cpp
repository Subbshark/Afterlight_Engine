// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "project_file_index.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>

#include "project_tree_helpers.h"

#include "i_asset_database.h"
#include "asset_type_registry.h"

namespace AE::Asset {
namespace {

struct AssetHeaderStamp final {
    std::filesystem::file_time_type modified;
    std::uintmax_t bytes;
    AssetKind kind;
};

using AssetHeaderCache = std::unordered_map<std::string, AssetHeaderStamp>;

[[nodiscard]] std::optional<AssetKind> CachedHeaderKind(const std::filesystem::path& absolutePath,
                                                       const std::filesystem::path& relativePath,
                                                       const std::string& key,
                                                       const AssetHeaderCache* prior, AssetHeaderCache& next) {
    const std::string extension = NormalizeAssetPathExtension(relativePath);
    if (extension != "asset" && ExpectedAssetKindForExtension(extension) != AssetKind::Prefab) {
        return std::nullopt;
    }
    std::error_code timeError;
    std::error_code sizeError;
    const auto modified = std::filesystem::last_write_time(absolutePath, timeError);
    const auto bytes = std::filesystem::file_size(absolutePath, sizeError);
    if (!timeError && !sizeError && prior != nullptr) {
        const auto found = prior->find(key);
        if (found != prior->end() && found->second.modified == modified && found->second.bytes == bytes) {
            next.emplace(key, found->second);
            return found->second.kind;
        }
    }
    const auto header = ReadAeFileHeader(absolutePath);
    if (!header) return std::nullopt;
    if (!timeError && !sizeError) {
        next.emplace(key, AssetHeaderStamp{modified, bytes, header->assetType});
    }
    return header->assetType;
}

[[nodiscard]] bool ProjectFileEntryLess(const ProjectFileEntry& left, const ProjectFileEntry& right) {
    if (left.kind != right.kind) {
        return left.kind == ProjectFileEntryKind::Directory;
    }
    return left.relativePath.generic_string() < right.relativePath.generic_string();
}

} // namespace

struct ProjectFileIndex::Impl {
    explicit Impl(std::filesystem::path configuredContentRoot)
        : contentRoot(Detail::NormalizeProjectContentRoot(std::move(configuredContentRoot))) {
        snapshot.contentRoot = contentRoot;
    }

    std::filesystem::path contentRoot;
    mutable std::mutex mutex;
    ProjectFileSnapshot snapshot;
    std::shared_ptr<const AssetHeaderCache> assetHeaders;
};

ProjectFileIndex::ProjectFileIndex(std::filesystem::path contentRoot)
    : m_impl(std::make_unique<Impl>(std::move(contentRoot))) {}

ProjectFileIndex::~ProjectFileIndex() = default;

bool ProjectFileIndex::Refresh(const IAssetDatabase& assetDatabase) {
    const std::filesystem::path configuredContentRoot = m_impl->contentRoot;
    ProjectFileSnapshot refreshedSnapshot;
    refreshedSnapshot.contentRoot = configuredContentRoot;

    // An empty configured root never means the process working directory. It is
    // a deliberate disabled/empty browser state, identical to a missing root.
    if (configuredContentRoot.empty()) {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        refreshedSnapshot.refreshGeneration = m_impl->snapshot.refreshGeneration + 1U;
        m_impl->snapshot = std::move(refreshedSnapshot);
        m_impl->assetHeaders.reset();
        return true;
    }

    std::error_code errorCode;
    const std::filesystem::path absoluteContentRoot =
        std::filesystem::absolute(configuredContentRoot, errorCode).lexically_normal();
    if (errorCode) {
        return false;
    }

    const std::filesystem::file_status rootStatus = std::filesystem::symlink_status(absoluteContentRoot, errorCode);
    if (errorCode && errorCode != std::errc::no_such_file_or_directory) {
        return false;
    }
    if (errorCode == std::errc::no_such_file_or_directory || !std::filesystem::exists(rootStatus)) {
        errorCode.clear();
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        refreshedSnapshot.refreshGeneration = m_impl->snapshot.refreshGeneration + 1U;
        m_impl->snapshot = std::move(refreshedSnapshot);
        m_impl->assetHeaders.reset();
        return true;
    }
    if (std::filesystem::is_symlink(rootStatus) || !std::filesystem::is_directory(rootStatus)) {
        return false;
    }
    refreshedSnapshot.contentRootExists = true;

    const std::map<std::string, AssetGuid> registeredAssetsByRelativePath =
        Detail::BuildRegisteredAssetsByRelativePath(absoluteContentRoot, assetDatabase);

    // The traversal itself - iterator lifecycle, symlink fencing, root-boundary checks - is
    // shared with ProjectChangeWatcher (Detail::WalkProjectContentTree); the index keeps
    // its historical silent-failure contract and discards the diagnostic.
    std::shared_ptr<const AssetHeaderCache> priorHeaders;
    {
        const std::lock_guard<std::mutex> lock(m_impl->mutex);
        priorHeaders = m_impl->assetHeaders;
    }
    auto nextHeaders = std::make_shared<AssetHeaderCache>();
    std::string walkDiagnostic;
    const auto indexOneEntry = [&refreshedSnapshot, &registeredAssetsByRelativePath, &priorHeaders, &nextHeaders](
                                   const std::filesystem::path& absoluteEntryPath,
                                   const std::filesystem::path& relativePath,
                                   const ProjectFileEntryKind kind) {
        ProjectFileEntry indexedEntry;
        indexedEntry.relativePath = relativePath;
        indexedEntry.kind = kind;
        if (kind == ProjectFileEntryKind::File) {
            const auto key = relativePath.generic_string();
            const auto registeredIt = registeredAssetsByRelativePath.find(key);
            if (registeredIt != registeredAssetsByRelativePath.end()) {
                indexedEntry.registeredAssetGuid = registeredIt->second;
            }
            const auto headerKind = CachedHeaderKind(absoluteEntryPath, relativePath, key,
                                                     priorHeaders.get(), *nextHeaders);
            indexedEntry.entityPrefab = headerKind == AssetKind::Prefab;
            indexedEntry.sceneLevel = headerKind == AssetKind::Scene &&
                                      NormalizeAssetPathExtension(relativePath) == "asset";
        }
        refreshedSnapshot.entries.push_back(std::move(indexedEntry));
        return true;
    };
    if (!Detail::WalkProjectContentTree(absoluteContentRoot, walkDiagnostic, indexOneEntry)) {
        return false;
    }

    std::sort(refreshedSnapshot.entries.begin(), refreshedSnapshot.entries.end(), ProjectFileEntryLess);
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        refreshedSnapshot.refreshGeneration = m_impl->snapshot.refreshGeneration + 1U;
        m_impl->snapshot = std::move(refreshedSnapshot);
        m_impl->assetHeaders = std::move(nextHeaders);
    }
    return true;
}

ProjectFileSnapshot ProjectFileIndex::GetSnapshot() const {
    const std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->snapshot;
}

std::filesystem::path ProjectFileIndex::GetContentRoot() const {
    return m_impl->contentRoot;
}

std::uint64_t ProjectFileIndex::GetRefreshGeneration() const {
    const std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->snapshot.refreshGeneration;
}

} // namespace AE::Asset
