// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_asset_doctor.h"
#include "ae_level_assets.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stop_token>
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
    bool material = false;
};

inline constexpr std::array kFields{
    Field{"MeshComponent", "meshGuid", "Mesh"},
    Field{"MeshComponent", "materialGuid", "Mesh material", true},
    Field{"PrimitiveMeshComponent", "materialGuid", "Primitive material", true},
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
    std::uint64_t ownerGuid; // live scene slot: material GUID for an indirect texture
    std::string materialPath;
    std::string textureSlot;
};

struct AssetUse final {
    Issue owner;
    std::uint32_t kind = 0U;
    std::uint32_t references = 1U;
};

struct Scan final {
    std::uint32_t references = 0U;
    std::uint32_t issues = 0U;
    std::uint32_t materials = 0U;
    std::uint32_t textures = 0U;
    std::vector<Issue> rows;
    std::vector<AssetUse> uses;
    std::uint32_t uninspectedMaterials = 0U;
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

struct Texture final {
    std::uint64_t guid;
    std::string slot;
};

// Read authored texture references only. The engine's material loader remains responsible
// for validating unrelated render properties and shader compilation.
inline std::optional<std::vector<Texture>> ReadMaterialTextures(const nlohmann::json& material) {
    if (!material.is_object()) {
        return std::nullopt;
    }
    constexpr std::array slots{
        std::pair{"albedoTexture", "Albedo"}, std::pair{"normalTexture", "Normal"},
        std::pair{"metallicRoughnessTexture", "Metallic / Roughness"}, std::pair{"aoTexture", "Ambient Occlusion"},
        std::pair{"emissiveTexture", "Emissive"}, std::pair{"metallicTexture", "Metallic"},
        std::pair{"roughnessTexture", "Roughness"}, std::pair{"heightTexture", "Height"},
    };
    std::vector<Texture> result;
    const auto add = [&](const nlohmann::json& value, const std::string& slot) {
        const auto guid = ReadUnsigned(value);
        if (!guid) {
            return false;
        }
        if (*guid != 0U) {
            result.push_back({*guid, slot});
        }
        return true;
    };
    for (const auto& [key, slot] : slots) {
        if (const auto value = material.find(key); value != material.end() && !add(*value, slot)) {
            return std::nullopt;
        }
    }
    // These three keys are always present in supported material files, including the legacy codec.
    if (!material.contains("albedoTexture") || !material.contains("normalTexture") || !material.contains("aoTexture")) {
        return std::nullopt;
    }
    if (const auto graph = material.find("graphTextures"); graph != material.end()) {
        if (!graph->is_object() || graph->size() > 256U) {
            return std::nullopt;
        }
        for (const auto& [name, guid] : graph->items()) {
            if (name.empty() || name.size() > 256U || !add(guid, "Graph: " + name)) {
                return std::nullopt;
            }
        }
    }
    return result;
}

template<class Resolve, class ReadMaterial>
std::optional<Scan> ScanJson(const nlohmann::json& payload, std::size_t capacity, Resolve&& resolve,
                             ReadMaterial&& readMaterial, const std::stop_token stop = {},
                             const bool collectUses = false) {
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
    std::unordered_map<std::uint64_t, std::optional<std::vector<Texture>>> materials;
    std::unordered_map<std::uint64_t, std::size_t> meshesByGuid;
    std::unordered_map<std::uint64_t, std::size_t> texturesByGuid;
    const auto addUse = [&](std::uint32_t kind, std::uint32_t local, std::size_t field, std::uint64_t guid,
                            const std::string& name, const Resolution& resolution, std::uint64_t ownerGuid) {
        if (!collectUses) return;
        auto& byGuid = kind == AE_ASSET_KIND_MESH ? meshesByGuid : texturesByGuid;
        const auto [entry, inserted] = byGuid.try_emplace(guid, result.uses.size());
        if (inserted) {
            result.uses.push_back({{local, field, guid, name, resolution, ownerGuid, {}, {}}, kind});
        } else {
            auto& use = result.uses[entry->second];
            ++use.references;
            // Prefer an owner with a name for the optional selection action.
            if (use.owner.name.empty() && !name.empty()) {
                use.owner.localId = local;
                use.owner.field = field;
                use.owner.name = name;
                use.owner.ownerGuid = ownerGuid;
            }
        }
    };
    const auto lookup = [&](std::uint64_t guid) -> const Resolution* {
        if (stop.stop_requested()) {
            return nullptr;
        }
        auto found = resolutions.find(guid);
        if (found == resolutions.end()) {
            if (resolutions.size() == kMaxDistinctReferences) {
                return nullptr;
            }
            found = resolutions.emplace(guid, resolve(guid)).first;
        }
        return &found->second;
    };
    const auto addIssue = [&](std::uint32_t local, std::size_t field, std::uint64_t guid,
                               const std::string& name, const Resolution& resolution,
                               std::uint64_t ownerGuid, const std::string& materialPath, const std::string& slot) {
        ++result.issues;
        if (result.rows.size() < capacity) {
            result.rows.push_back({local, field, guid, name, resolution, ownerGuid, materialPath, slot});
        }
    };
    for (const auto& entity : *entities) {
        if (stop.stop_requested() || !entity.is_object()) {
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
            const auto* found = lookup(*guid);
            if (found == nullptr) {
                return std::nullopt;
            }
            const auto localId = static_cast<std::uint32_t>(*local);
            if (i == 0U || i == 3U) {
                addUse(i == 0U ? AE_ASSET_KIND_MESH : AE_ASSET_KIND_TEXTURE, localId, i, *guid, name, *found, *guid);
            }
            if (found->reason != 0U) {
                if (field.material) ++result.uninspectedMaterials;
                addIssue(localId, i, *guid, name, *found, *guid, {}, {});
                continue;
            }
            if (!field.material) {
                continue;
            }
            auto material = materials.find(*guid);
            if (material == materials.end()) {
                auto textures = readMaterial(found->path);
                if (textures) {
                    ++result.materials;
                }
                material = materials.emplace(*guid, std::move(textures)).first;
            }
            if (!material->second) {
                ++result.uninspectedMaterials;
                addIssue(localId, i, *guid, name, {AE_ASSET_DOCTOR_UNINSPECTED_MATERIAL, found->path}, *guid, {}, {});
                continue;
            }
            for (const auto& texture : *material->second) {
                ++result.textures;
                const auto* target = lookup(texture.guid);
                if (target == nullptr) {
                    return std::nullopt;
                }
                addUse(AE_ASSET_KIND_TEXTURE, localId, i, texture.guid, name, *target, *guid);
                if (target->reason != 0U) {
                    addIssue(localId, i, texture.guid, name, *target, *guid, found->path, texture.slot);
                }
            }
        }
    }
    return result;
}

} // namespace AE::PluginServices::AssetDoctor
