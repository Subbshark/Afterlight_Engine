// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_level_diff.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>

namespace AE::PluginServices::LevelDiff {
using Json = nlohmann::json;
constexpr std::size_t kMaxRows = 1024, kMaxFields = 64;
struct TooDeep {};
struct Canceled {};

struct Object {
    std::uint32_t local;
    std::string name;
    Json components;
};
struct Snapshot {
    std::vector<Object> objects;
    std::unordered_map<std::uint32_t, std::size_t> byId;
    std::map<std::string, std::vector<std::size_t>, std::less<>> byName;
};

inline std::optional<Snapshot> Parse(std::string_view text, std::stop_token stop = {}) {
    Json payload;
    try {
        payload = Json::parse(text, [&](int depth, auto, auto&) {
            if (stop.stop_requested()) throw Canceled{};
            if (depth > 64) throw TooDeep{};
            return true;
        }, false);
    } catch (const TooDeep&) { return std::nullopt; }
      catch (const Canceled&) { return std::nullopt; }
    if (!payload.is_object()) return std::nullopt;
    const auto entries = payload.find("entities");
    if (entries == payload.end() || !entries->is_array() || entries->size() > 100'000) return std::nullopt;
    Snapshot result;
    for (auto& entry : *entries) {
        if (stop.stop_requested() || !entry.is_object()) return std::nullopt;
        const auto id = entry.find("localId");
        const auto data = entry.find("components");
        if (id == entry.end() || !id->is_number_unsigned() || id->get<std::uint64_t>() > UINT32_MAX ||
            data == entry.end() || !data->is_object()) return std::nullopt;
        const auto local = id->get<std::uint32_t>();
        if (!result.byId.emplace(local, result.objects.size()).second) return std::nullopt;
        std::string name;
        if (auto identity = data->find("NameComponent"); identity != data->end() && identity->is_object()) {
            if (auto label = identity->find("name"); label != identity->end() && label->is_string()) {
                name = label->get<std::string>();
            }
        }
        result.byName[name].push_back(result.objects.size());
        result.objects.push_back({local, std::move(name), std::move(*data)});
    }
    return result;
}

struct Field { std::string property, before, after; };
struct Row {
    std::uint32_t kind = 0;
    std::string name;
    std::string components;
    std::vector<Field> fields;
    std::uint32_t omitted = 0;
};
struct Report {
    std::uint32_t added = 0, removed = 0, changed = 0, unmatched = 0;
    std::vector<Row> rows;
};

// Level serialization assigns IDs by traversal; inserting a sibling can renumber later objects.
inline Json Link(const Json& value, const Snapshot& scene, bool& ambiguous) {
    if (!value.is_number_integer()) return value;
    if ((value.is_number_unsigned() && value.get<std::uint64_t>() > UINT32_MAX) ||
        (!value.is_number_unsigned() && value.get<std::int64_t>() < 0) || value == UINT32_MAX) return nullptr;
    const auto found = scene.byId.find(value.get<std::uint32_t>());
    if (found == scene.byId.end()) { ambiguous = true; return nullptr; }
    const auto& name = scene.objects[found->second].name;
    if (name.empty() || scene.byName.at(name).size() != 1) ambiguous = true;
    return name;
}

inline void Normalize(Json& value, const Snapshot& scene, bool& ambiguous) {
    if (value.is_object()) {
        for (auto& [key, child] : value.items()) {
            if (key.ends_with("LocalId") && child.is_number_integer()) {
                child = Link(child, scene, ambiguous);
            } else if (key.ends_with("LocalIds") && child.is_array()) {
                for (auto& item : child) item = Link(item, scene, ambiguous);
            } else {
                Normalize(child, scene, ambiguous);
            }
        }
    } else if (value.is_array()) {
        for (auto& child : value) Normalize(child, scene, ambiguous);
    }
}

inline std::string Format(const Json* value) {
    if (!value) return "(not set)";
    if (value->is_null()) return "(none)";
    // Containers are expanded by the detail view only for objects; large arrays get an honest summary.
    if (value->is_array() && value->size() > 12) return "[" + std::to_string(value->size()) + " items]";
    if (value->is_object()) return "{" + std::to_string(value->size()) + " fields}";
    auto out = value->dump();
    if (out.size() > 320U) {
        std::size_t end = 317U;
        while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xc0U) == 0x80U) --end;
        out = out.substr(0, end) + "...";
    }
    return out;
}

inline void Details(Row& row, const std::string& path, const Json* before, const Json* after, std::stop_token stop) {
    if (stop.stop_requested() || (before && after && *before == *after)) return;
    if (row.fields.size() >= kMaxFields) { ++row.omitted; return; }
    const bool objects = (!before || before->is_object()) && (!after || after->is_object());
    const bool hasChildren = (before && !before->empty()) || (after && !after->empty());
    if (objects && hasChildren) {
        if (before) for (const auto& [key, child] : before->items()) {
            const auto found = after ? after->find(key) : Json::const_iterator{};
            Details(row, path + " / " + key, &child, after && found != after->end() ? &*found : nullptr, stop);
        }
        if (after) for (const auto& [key, child] : after->items()) {
            if (!before || !before->contains(key)) Details(row, path + " / " + key, nullptr, &child, stop);
        }
        return;
    }
    const bool arrays = before && after && before->is_array() && after->is_array();
    if (arrays && (before->size() > 12 || after->size() > 12)) {
        const auto count = std::max(before->size(), after->size());
        for (std::size_t i = 0; i < count && !stop.stop_requested(); ++i) {
            Details(row, path + " [" + std::to_string(i) + "]", i < before->size() ? &(*before)[i] : nullptr,
                    i < after->size() ? &(*after)[i] : nullptr, stop);
        }
        return;
    }
    row.fields.push_back({path, Format(before), Format(after)});
}

inline std::optional<Report> Compare(const Snapshot& base, const Snapshot& current, std::stop_token stop = {}) {
    std::map<std::string, std::pair<const std::vector<std::size_t>*, const std::vector<std::size_t>*>, std::less<>> keys;
    for (const auto& [name, rows] : base.byName) keys[name].first = &rows;
    for (const auto& [name, rows] : current.byName) keys[name].second = &rows;
    Report report;
    for (const auto& [name, match] : keys) {
        if (stop.stop_requested()) return std::nullopt;
        const auto [a, b] = match;
        Row row;
        row.name = name.empty() ? "(Unnamed objects)" : name;
        const bool keep = report.rows.size() < kMaxRows;
        if (name.empty() || (a && a->size() != 1) || (b && b->size() != 1)) {
            ++report.unmatched;
            row.kind = AE_LEVEL_DIFF_UNMATCHED;
            if (keep) row.fields.push_back({"Objects with this name", std::to_string(a ? a->size() : 0),
                                            std::to_string(b ? b->size() : 0)});
        } else {
            const auto* before = a ? &base.objects[a->front()].components : nullptr;
            const auto* after = b ? &current.objects[b->front()].components : nullptr;
            auto cleanBefore = before ? *before : Json{};
            auto cleanAfter = after ? *after : Json{};
            bool ambiguous = false;
            if (before) Normalize(cleanBefore, base, ambiguous);
            if (after) Normalize(cleanAfter, current, ambiguous);
            if (before && after && ambiguous) {
                ++report.unmatched;
                row.kind = AE_LEVEL_DIFF_UNMATCHED;
                if (keep) row.fields.push_back({"Object reference", "Cannot verify duplicate or missing target", "Not compared"});
            } else if (before && after && cleanBefore == cleanAfter) {
                continue;
            } else {
                if (!before) { ++report.added; row.kind = AE_LEVEL_DIFF_ADDED; }
                else if (!after) { ++report.removed; row.kind = AE_LEVEL_DIFF_REMOVED; }
                else { ++report.changed; row.kind = AE_LEVEL_DIFF_CHANGED; }
                if (keep) {
                    const auto add = [&](const std::string& key, const Json* left, const Json* right) {
                        if (left && right && *left == *right) return;
                        if (row.components.size() < 400U) {
                            if (!row.components.empty()) row.components += ", ";
                            row.components += key;
                        }
                        Details(row, key, left, right, stop);
                    };
                    if (before) for (const auto& [key, value] : cleanBefore.items()) {
                        const auto other = cleanAfter.find(key);
                        add(key, &value, other == cleanAfter.end() ? nullptr : &*other);
                    }
                    if (after) for (const auto& [key, value] : cleanAfter.items()) {
                        if (!cleanBefore.contains(key)) add(key, nullptr, &value);
                    }
                }
            }
        }
        if (keep) report.rows.push_back(std::move(row));
    }
    return stop.stop_requested() ? std::nullopt : std::optional(std::move(report));
}
} // namespace AE::PluginServices::LevelDiff
