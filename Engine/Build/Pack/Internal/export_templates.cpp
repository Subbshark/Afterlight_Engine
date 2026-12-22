// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "export_templates.h"
#include "application_runtime.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <set>
#include <stdexcept>
#include <vector>
#include <zlib.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace AE::Pack {
namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;
constexpr std::uint32_t MiB = 1024 * 1024;
constexpr auto marker = "afterlight.export-templates.v1 ";

bool Revision(std::string_view text) {
    return text.size() == 40 && text.find_first_not_of("0123456789abcdef") == text.npos;
}

bool Version(std::string_view text) {
    return !text.empty() && text.size() < 48 && text.find_first_not_of("0123456789.build+") == text.npos &&
        text.front() >= '0' && text.front() <= '9';
}

void Require(bool condition, const char* problem) {
    if (!condition) throw std::runtime_error(problem);
}

Bytes Read(std::ifstream& input, std::uint64_t offset, std::size_t count) {
    Bytes out(count);
    input.seekg(static_cast<std::streamoff>(offset));
    Require(static_cast<bool>(input) && (count == 0 ||
        static_cast<bool>(input.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(count)))),
        "The export templates ZIP is truncated.");
    return out;
}

std::uint32_t U16(const Bytes& data, std::size_t offset) {
    return data.at(offset) | (std::uint32_t(data.at(offset + 1)) << 8);
}

std::uint32_t U32(const Bytes& data, std::size_t offset) {
    return U16(data, offset) | (U16(data, offset + 2) << 16);
}

std::string Name(const Bytes& data, std::size_t offset, std::size_t count) {
    Require(count != 0 && offset <= data.size() && count <= data.size() - offset && count <= 400,
        "Invalid template entry name.");
    return {reinterpret_cast<const char*>(data.data() + offset), count};
}

std::string CheckName(std::string_view name) {
    const auto slash = name.find('/');
    const auto platform = name.substr(0, slash);
    Require(name == "templates.marker" || (slash != name.npos &&
        (platform == "Windows" || platform == "Linux" || platform == "android-arm64-v8a")),
        "The ZIP contains an unknown template path.");
    std::string lower;
    for (auto rest = name; !rest.empty();) {
        const auto split = rest.find('/');
        const auto part = rest.substr(0, split);
        Require(!part.empty() && part.size() <= 160 && part.back() != '.' && part.back() != ' ',
            "The ZIP contains an unsafe template path.");
        std::string folded;
        for (const unsigned char c : part) {
            Require(c >= 32 && c < 127 && std::string_view{":\\?*<>|\""}.find(static_cast<char>(c)) == name.npos,
                "The ZIP contains an unsupported template filename.");
            folded.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c));
        }
        const auto stem = folded.substr(0, folded.find('.'));
        Require(stem != "con" && stem != "prn" && stem != "aux" && stem != "nul" &&
            !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
                stem[3] >= '0' && stem[3] <= '9'), "The ZIP contains a reserved filename.");
        lower += '/' + folded;
        if (split == name.npos) return lower;
        rest.remove_prefix(split + 1);
    }
    throw std::runtime_error("Directory records are not part of an Afterlight templates ZIP.");
}

Bytes Unpack(Bytes input, std::uint32_t method, std::uint32_t length, std::uint32_t crc) {
    if (method == 8) {
        Bytes output(std::max(1u, length));
        z_stream stream{};
        stream.next_in = input.data();
        stream.avail_in = static_cast<uInt>(input.size());
        stream.next_out = output.data();
        stream.avail_out = static_cast<uInt>(output.size());
        Require(inflateInit2(&stream, -MAX_WBITS) == Z_OK, "Could not initialize ZIP decompression.");
        const auto state = inflate(&stream, Z_FINISH);
        inflateEnd(&stream);
        Require(state == Z_STREAM_END && stream.total_out == length && stream.total_in == input.size(),
                "Invalid compressed data in the templates ZIP.");
        output.resize(length);
        input = std::move(output);
    }
    Require(input.size() == length && crc32(0, input.data(), static_cast<uInt>(input.size())) == crc,
        "The templates ZIP failed its integrity check.");
    return input;
}

void Write(const fs::path& dest, const Bytes& data) {
    fs::create_directories(dest.parent_path());
    std::ofstream output(dest, std::ios::binary);
    if (!data.empty()) output.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    output.close();
    Require(static_cast<bool>(output), "Could not write the export template.");
}

void Extract(const fs::path& zip, const fs::path& folder, std::stop_token stop) {
    std::ifstream input(zip, std::ios::binary | std::ios::ate);
    const auto end = input.tellg();
    Require(end >= 22 && end <= (std::streamoff{1024} * MiB), "Invalid export templates ZIP size.");
    const auto size = static_cast<std::uint64_t>(end);
    const auto footer = Read(input, size - 22, 22);
    const auto count = U16(footer, 10);
    const auto bytes = U32(footer, 12);
    const auto offset = U32(footer, 16);
    Require(U32(footer, 0) == 0x06054b50 && U32(footer, 4) == 0 && U16(footer, 8) == count &&
        U16(footer, 20) == 0 && count > 0 && count <= 16000 && bytes <= 8 * MiB &&
        std::uint64_t(offset) + bytes == size - 22, "Not a supported Afterlight templates ZIP.");
    const auto central = Read(input, offset, bytes);
    std::set<std::string> names;
    std::uint64_t total = 0;
    std::size_t at = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        Require(!stop.stop_requested(), "Template install cancelled.");
        Require(at <= central.size() && central.size() - at >= 46 && U32(central, at) == 0x02014b50,
                "Invalid templates ZIP directory.");
        const auto flags = U16(central, at + 8), method = U16(central, at + 10);
        const auto crc = U32(central, at + 16), compressed = U32(central, at + 20), length = U32(central, at + 24);
        const auto name = Name(central, at + 46, U16(central, at + 28));
        const auto mode = U32(central, at + 38) >> 16;
        const auto start = U32(central, at + 42);
        Require((flags & ~0x800u) == 0 && (method == 0 || method == 8) && U16(central, at + 34) == 0 &&
            (mode & 0170000) == 0100000 && (name != "templates.marker" || length <= 160) && compressed <= 192 * MiB && length <= 192 * MiB &&
            (total += length) <= 1024ULL * MiB && std::uint64_t(start) + 30 <= offset &&
            names.insert(CheckName(name)).second, "Unsafe or duplicate entry in the export templates ZIP.");
        const auto header = Read(input, start, 30);
        const auto namesize = U16(header, 26);
        const auto data = std::uint64_t(start) + 30 + namesize + U16(header, 28);
        Require(U32(header, 0) == 0x04034b50 && U16(header, 6) == flags && U16(header, 8) == method &&
            U32(header, 14) == crc && U32(header, 18) == compressed && U32(header, 22) == length &&
            namesize == name.size() && data + compressed <= offset &&
            Name(Read(input, std::uint64_t(start) + 30, namesize), 0, namesize) == name,
            "Inconsistent templates ZIP entry.");
        const auto dest = folder / name;
        Write(dest, Unpack(Read(input, data, compressed), method, length, crc));
#if !defined(_WIN32)
        if (name.starts_with("Linux/") && (mode & 0111) != 0) {
            fs::permissions(dest, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                            fs::perm_options::add);
        }
#endif
        at += 46 + U16(central, at + 28) + U16(central, at + 30) + U16(central, at + 32);
    }
    Require(at == central.size(), "Invalid templates ZIP directory length.");
}

std::string BundleRevision(const fs::path& root, std::string_view version) {
    std::ifstream input(root / "templates.marker");
    std::string first, rev, extra;
    std::getline(input, first);
    std::getline(input, rev);
    Require(first == marker + std::string(version) && Revision(rev) && !std::getline(input, extra),
        "These export templates do not match this engine version.");
    for (const auto* entry : {"Windows/ae_runtime.exe", "Windows/shaders/basic_3d.glsl", "Linux/ae_runtime",
         "Linux/shaders/basic_3d.glsl", "android-arm64-v8a/template.marker", "android-arm64-v8a/bundle-export.marker",
         "android-arm64-v8a/libae_android.so", "android-arm64-v8a/assets/shaders/basic_3d.glsl",
         "android-arm64-v8a/runtime.sha256", "android-arm64-v8a/export_apk.py",
         "android-arm64-v8a/android_apk_payload.py", "android-arm64-v8a/AndroidManifest.xml",
         "android-arm64-v8a/resources.zip", "android-arm64-v8a/classes.dex"}) {
        Require(fs::is_regular_file(root / entry), "The shared export templates bundle is incomplete.");
    }
    auto legacyVersion = std::string(version);
    if (const auto at = legacyVersion.find("+build."); at != std::string::npos) legacyVersion.replace(at, 7, ".");
    std::ifstream android(root / "android-arm64-v8a/template.marker");
    std::getline(android, first);
    if (!first.empty() && first.back() == '\r') first.pop_back();
    Require(first == "afterlight.android.arm64.v1 " + legacyVersion, "Wrong Android template version.");
    return rev;
}

#if defined(_WIN32)
void ReplacePointer(const fs::path& from, const fs::path& to) {
    Require(MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0,
        "Could not activate the installed templates.");
}
#else
void ReplacePointer(const fs::path& from, const fs::path& to) { fs::rename(from, to); }
#endif

} // namespace

fs::path ExportTemplateStore(std::string_view version) {
    if (!Version(version)) return {};
    const auto base = Platform::ResolvePerUserDataRoot();
    return base.success ? base.directory / "Afterlight" / "ExportTemplates" / std::string(version) : fs::path{};
}

fs::path InstalledExportTemplates(std::string_view version) {
    try {
        const auto store = ExportTemplateStore(version);
        if (store.empty()) return {};
        std::ifstream pointer(store / "active");
        std::string rev;
        if (!std::getline(pointer, rev) || !Revision(rev)) return {};
        const auto root = store / rev;
        return BundleRevision(root, version) == rev ? root : fs::path{};
    } catch (const std::exception&) {
        return {};
    }
}

std::string InstallExportTemplates(const fs::path& zip, const fs::path& store, std::string_view version, std::stop_token stop) {
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { if (!dir.empty()) { std::error_code error; fs::remove_all(dir, error); } }
    } stage;
    try {
        Require(!store.empty() && Version(version), "The user template folder could not be resolved.");
        fs::create_directories(store);
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 24 && stage.dir.empty(); ++attempt) {
            const auto tryDir = store / (".install-" + std::to_string(stamp) + "-" + std::to_string(attempt));
            if (fs::create_directory(tryDir)) stage.dir = tryDir;
        }
        Require(!stage.dir.empty(), "Could not reserve a temporary export templates folder.");
        const auto bundle = stage.dir / "bundle";
        Extract(zip, bundle, stop);
        const auto rev = BundleRevision(bundle, version);
        Require(!stop.stop_requested(), "Template install cancelled.");
        const auto target = store / rev;
        std::error_code installError;
        fs::rename(bundle, target, installError);
        if (installError) Require(BundleRevision(target, version) == rev, "Could not install templates.");
        const auto current = stage.dir / "next";
        Write(current, Bytes(rev.begin(), rev.end()));
        Require(!stop.stop_requested(), "Template install cancelled.");
        ReplacePointer(current, store / "active");
        return {};
    } catch (const std::exception& error) {
        return error.what();
    }
}

} // namespace AE::Pack
