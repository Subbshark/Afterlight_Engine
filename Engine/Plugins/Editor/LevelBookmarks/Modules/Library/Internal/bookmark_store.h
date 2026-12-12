// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_level_camera.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace Bookmarks {
namespace fs = std::filesystem;
using Json = nlohmann::json;
constexpr std::size_t kMaxViews = 64;
constexpr std::size_t kMaxBytes = 65536;
struct View {
    std::string name;
    AeLevelPose pose;
};
using Views = std::vector<View>;

inline std::string Trim(const std::string& name) {
    const auto first = name.find_first_not_of(" \t\r\n");
    return first == name.npos ? "" : name.substr(first, name.find_last_not_of(" \t\r\n") - first + 1);
}
inline std::string Fold(std::string text) {
    for (auto& c : text) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}
inline bool ValidName(const std::string& name) {
    return !name.empty() && name.size() <= 80 && name == Trim(name) &&
           std::ranges::none_of(name, [](unsigned char c) { return c < 32 || c == 127; });
}
inline bool Duplicate(const Views& views, const std::string& name, int except = -1) {
    for (int i = 0; i < static_cast<int>(views.size()); ++i)
        if (i != except && Fold(views[i].name) == Fold(name)) return true;
    return false;
}

inline fs::path Path(const std::string& utf8) {
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

// The hash only locates a candidate. Verify both original paths before using or replacing it.
inline fs::path File(const AeLevelCamera& camera) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char c : std::string(camera.project) + '\0' + camera.level)
        hash = (hash ^ c) * 1099511628211ULL;
    return Path(camera.userData) / (std::to_string(hash) + ".json");
}

inline std::optional<std::string> Read(const fs::path& file) {
    const auto status = fs::symlink_status(file);
    if (status.type() == fs::file_type::not_found) return std::nullopt;
    if (!fs::is_regular_file(status) || fs::file_size(file) > kMaxBytes) throw std::runtime_error("bad file");
    std::ifstream in(file, std::ios::binary);
    std::string bytes(kMaxBytes + 1, '\0');
    in.read(bytes.data(), bytes.size());
    if (!in.eof() || in.bad()) throw std::runtime_error("cannot read");
    bytes.resize(static_cast<std::size_t>(in.gcount()));
    return bytes;
}

inline Views Decode(const std::string& bytes, const AeLevelCamera& camera) {
    const auto doc = Json::parse(bytes, [](int depth, Json::parse_event_t, Json&) {
        if (depth > 5) throw std::runtime_error("too deep");
        return true;
    });
    const auto& rows = doc.at("views");
    if (doc.at("version") != 1 || doc.at("project") != camera.project || doc.at("level") != camera.level ||
        !rows.is_array() || rows.size() > kMaxViews) throw std::runtime_error("unexpected document");
    Views views;
    for (const auto& row : rows) {
        auto name = row.at("name").get<std::string>();
        const auto& facing = row.at("facing");
        if (!ValidName(name) || Duplicate(views, name) || !facing.is_number_unsigned() || facing > 6)
            throw std::runtime_error("bad row");
        const auto number = [&](const char* key) {
            const auto& value = row.at(key);
            if (!value.is_number() || std::abs(value.get<double>()) > 1e8) throw std::runtime_error("bad number");
            return value.get<float>();
        };
        AeLevelPose pose{sizeof(AeLevelPose), number("x"), number("y"), number("z"), number("yaw"),
                         number("pitch"), number("distance"), number("fovY"), row.at("ortho").get<bool>(),
                         facing.get<std::uint32_t>(), row.at("automaticOrtho").get<bool>()};
        if (!AeValidLevelPose(pose)) throw std::runtime_error("bad pose");
        views.push_back({std::move(name), pose});
    }
    return views;
}

inline std::string Encode(const Views& views, const AeLevelCamera& camera) {
    auto rows = Json::array();
    for (const auto& [name, p] : views) {
        if (!AeValidLevelPose(p)) throw std::runtime_error("invalid pose");
        rows.push_back({{"name", name}, {"x", p.x}, {"y", p.y}, {"z", p.z}, {"yaw", p.yaw},
                        {"pitch", p.pitch}, {"distance", p.distance}, {"fovY", p.fovY},
                        {"ortho", p.orthographic != 0}, {"facing", p.facing},
                        {"automaticOrtho", p.automaticOrtho != 0}});
    }
    return Json{{"version", 1}, {"project", camera.project}, {"level", camera.level}, {"views", rows}}.dump();
}

// Stage in the same directory. Never unlink the old file to make room for a replacement.
inline bool Replace(const fs::path& file, const std::string& bytes, const std::optional<std::string>& expected) {
    if (bytes.size() > kMaxBytes) return false;
    fs::create_directories(file.parent_path());
    auto temp = file;
    temp += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::noreplace);
    if (!out) return false;
    struct Cleanup {
        const fs::path& path;
        ~Cleanup() { std::error_code ignored; fs::remove(path, ignored); }
    } cleanup{temp};
    out.write(bytes.data(), bytes.size());
    out.close();
    if (!out || Read(file) != expected) return false;
    fs::rename(temp, file);
    return true;
}

struct Store {
    Views views;
    std::optional<std::string> original;
    bool ready = false;

    bool Load(const AeLevelCamera& camera) noexcept {
        *this = {};
        try {
            original = Read(File(camera));
            if (original) views = Decode(*original, camera);
            ready = true;
        } catch (...) { return false; }
        return true;
    }

    bool Save(const AeLevelCamera& camera, Views next) noexcept {
        if (!ready || next.size() > kMaxViews) return false;
        try {
            auto bytes = Encode(next, camera);
            // Check the same schema the next editor session will read, including names and UTF-8.
            Decode(bytes, camera);
            if (!Replace(File(camera), bytes, original)) return false;
            original = std::move(bytes);
            views = std::move(next);
            return true;
        } catch (...) { return false; }
    }
};
} // namespace Bookmarks
