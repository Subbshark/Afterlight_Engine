// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_asset_doctor.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

namespace AE::PluginServices::AssetDoctor {

inline constexpr std::size_t kMaxDistinctReferences = 8'192U;

struct NestingLimit final {};

inline nlohmann::json ParseScene(const std::string_view bytes) {
    try {
        return nlohmann::json::parse(bytes, [](const int depth, auto, auto&) {
            if (depth > 64) {
                throw NestingLimit{};
            }
            return true;
        }, false);
    } catch (const NestingLimit&) {
        return nlohmann::json::value_t::discarded;
    }
}

struct Field final {
    std::string_view component;
    std::string_view key;
    std::string_view label;
};

inline constexpr std::array kFields{
    Field{"MeshComponent", "meshGuid", "Mesh"},
    Field{"MeshComponent", "materialGuid", "Mesh material"},
    Field{"PrimitiveMeshComponent", "materialGuid", "Primitive material"},
    Field{"UIImageComponent", "textureAssetGuid", "UI image texture"},
    Field{"PrefabInstanceComponent", "sourcePrefabGuid", "Prefab source"},
};

struct Resolution final {
    std::uint32_t reason = 0U; // zero: resolved to a regular file
    std::string path;
};

struct Issue final {
    std::uint32_t localId;
    std::size_t field;
    std::uint64_t guid;
    std::string name;
    Resolution resolution;
};

struct Scan final {
    std::uint32_t references = 0U;
    std::uint32_t issues = 0U;
    std::vector<Issue> rows;
};

inline std::optional<std::uint64_t> ReadUnsigned(const nlohmann::json& value) {
    if (value.is_number_unsigned()) {
        return value.get<std::uint64_t>();
    }
    if (value.is_number_integer() && value.get<std::int64_t>() >= 0) {
        return static_cast<std::uint64_t>(value.get<std::int64_t>());
    }
    return std::nullopt;
}

template<class Resolve>
std::optional<Scan> ScanJson(const nlohmann::json& payload, std::size_t capacity, Resolve&& resolve) {
    if (!payload.is_object()) {
        return std::nullopt;
    }
    const auto entities = payload.find("entities");
    if (entities == payload.end() || !entities->is_array() || entities->empty() || entities->size() > 100'000U) {
        return std::nullopt;
    }
    Scan result;
    std::unordered_set<std::uint32_t> seenIds;
    std::unordered_map<std::uint64_t, Resolution> resolutions;
    for (const auto& entity : *entities) {
        if (!entity.is_object()) {
            return std::nullopt;
        }
        const auto id = entity.find("localId");
        const auto components = entity.find("components");
        if (id == entity.end() || components == entity.end() || !components->is_object()) {
            return std::nullopt;
        }
        const auto local = ReadUnsigned(*id);
        if (!local || *local > UINT32_MAX || !seenIds.emplace(static_cast<std::uint32_t>(*local)).second) {
            return std::nullopt;
        }

        std::string name;
        if (const auto identity = components->find("NameComponent"); identity != components->end() && identity->is_object()) {
            if (const auto text = identity->find("name"); text != identity->end() && text->is_string()) {
                name = text->get<std::string>();
            }
        }
        for (std::size_t i = 0; i < kFields.size(); ++i) {
            const auto& field = kFields[i];
            const auto component = components->find(field.component);
            if (component == components->end()) {
                continue;
            }
            if (!component->is_object()) {
                return std::nullopt;
            }
            const auto value = component->find(field.key);
            if (value == component->end()) {
                continue;
            }
            const auto guid = ReadUnsigned(*value);
            if (!guid) {
                return std::nullopt;
            }
            if (*guid == 0U) {
                continue; // optional slot left empty, never a finding
            }
            ++result.references;
            auto found = resolutions.find(*guid);
            if (found == resolutions.end()) {
                if (resolutions.size() == kMaxDistinctReferences) {
                    return std::nullopt;
                }
                found = resolutions.emplace(*guid, resolve(*guid)).first;
            }
            if (found->second.reason != 0U) {
                ++result.issues;
                if (result.rows.size() < capacity) {
                    result.rows.push_back({static_cast<std::uint32_t>(*local), i, *guid, name, found->second});
                }
            }
        }
    }
    return result;
}

} // namespace AE::PluginServices::AssetDoctor
