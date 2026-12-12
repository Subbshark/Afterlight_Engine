// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "editor.h"

#include "ae_file_envelope.h"

#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__) || defined(__ANDROID__)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace AE::Editor {
namespace {

namespace fs = std::filesystem;
using Result = Editor::ExclusiveAssetCreateResult;

[[nodiscard]] bool IsInside(const fs::path& root, const fs::path& child) {
    const auto relative = child.lexically_relative(root);
    return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
}

[[nodiscard]] Result PublishWithoutReplacing(const fs::path& staged, const fs::path& destination) {
#ifdef _WIN32
    // Same filesystem; no REPLACE_EXISTING or COPY_ALLOWED.
    if (::MoveFileExW(staged.c_str(), destination.c_str(), 0U)) {
        return Result::Created;
    }
    const auto error = ::GetLastError();
    return error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS ? Result::AlreadyExists : Result::Failed;
#elif defined(SYS_renameat2)
    constexpr unsigned int kRenameNoReplace = 1U;  // Linux RENAME_NOREPLACE UAPI, also used by Android.
    if (::syscall(SYS_renameat2, AT_FDCWD, staged.c_str(), AT_FDCWD, destination.c_str(), kRenameNoReplace) == 0) {
        return Result::Created;
    }
    const int error = errno;
    if (error == EEXIST) {
        return Result::AlreadyExists;
    }
    if (error != ENOSYS && error != EINVAL && error != EOPNOTSUPP && error != EPERM) {
        return Result::Failed;
    }
#endif
#ifndef _WIN32
    // On older POSIX filesystems/kernels, hard-link publication has the same no-clobber semantics.
    // Never fall back to plain rename or an existence check followed by a write.
    std::error_code linkError;
    fs::create_hard_link(staged, destination, linkError);
    return !linkError ? Result::Created
                      : (linkError == std::errc::file_exists ? Result::AlreadyExists : Result::Failed);
#endif
}

struct StagedFile final {
    fs::path directory;
    fs::path file;

    ~StagedFile() {
        std::error_code ignored;
        fs::remove(file, ignored);
        fs::remove(directory, ignored);
    }

    StagedFile(const StagedFile&) = delete;
    StagedFile& operator=(const StagedFile&) = delete;
    StagedFile(fs::path folder, fs::path temporary) : directory(std::move(folder)), file(std::move(temporary)) {}
};

} // namespace

Editor::ExclusiveAssetCreateResult Editor::CreateProjectAssetExclusive(const fs::path& path, const std::uint32_t kind,
                                                                        const std::span<const std::byte> payload) {
    if (m_services == nullptr || !path.is_absolute() || path.filename().empty() ||
        path.filename() == "." || path.filename() == ".." || payload.empty() ||
        !Asset::IsAeFilePayloadSizeValid(payload.size())) {
        return Result::InvalidPath;
    }
    const auto content = m_services->GetProjectFileIndex().GetSnapshot().contentRoot;
    if (!content.is_absolute()) {
        return Result::InvalidPath;
    }
    std::error_code error;
    const auto root = fs::canonical(content, error);
    if (error) {
        return Result::InvalidPath;
    }
    const auto parent = fs::canonical(path.parent_path(), error);
    if (error || !IsInside(root, parent) || !fs::is_directory(parent, error) || error) {
        return Result::InvalidPath;
    }
    const auto destination = parent / path.filename();
    const auto suffix = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    for (int attempt = 0; attempt < 32; ++attempt) {
        const auto directory = parent / (".ae-asset-create-" + suffix + "-" + std::to_string(attempt));
        if (!fs::create_directory(directory, error)) {
            if (!error || error == std::errc::file_exists) {
                continue;
            }
            return Result::Failed;
        }

        Result published = Result::Failed;
        {
            const StagedFile staged(directory, directory / "staged.aetmp");
            const auto bytes = Asset::EncodeAeFileEnvelope(static_cast<Asset::AssetKind>(kind),
                                                           std::vector<std::byte>(payload.begin(), payload.end()));
            std::ofstream out(staged.file, std::ios::binary);
            if (!out.is_open() || !out.write(reinterpret_cast<const char*>(bytes.data()),
                                               static_cast<std::streamsize>(bytes.size()))) {
                return Result::Failed;
            }
            out.close();
            if (!out) {
                return Result::Failed;
            }
            // Verify that the staged bytes describe the exact typed payload, including the final
            // size recorded when the stream closed. Invalid enum values fail the envelope reader.
            const auto header = Asset::ReadAeFileHeader(staged.file);
            if (!header || static_cast<std::uint32_t>(header->assetType) != kind ||
                fs::file_size(staged.file, error) != bytes.size() || error) {
                return Result::Failed;
            }
            published = PublishWithoutReplacing(staged.file, destination);
        }
        if (published != Result::Created) {
            return published;
        }
        // The filesystem and project index are not a single transaction. Do not blindly delete the
        // completed file if an index update fails; callers are told that it now exists.
        try {
            return RegisterExistingProjectAsset(destination, kind) ? Result::Created : Result::PublishedIndexFailed;
        } catch (...) {
            return Result::PublishedIndexFailed;
        }
    }
    return Result::Failed;
}

} // namespace AE::Editor
