// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "asset_doctor_scan.h"
#include "../Modules/Library/Internal/asset_doctor_triage.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <optional>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>

using namespace AE::PluginServices::AssetDoctor;

int main() {
    const auto payload = nlohmann::json::parse(R"({
      "entities": [
        {"localId": 0, "components": {"NameComponent": {"name": "Level"}}},
        {"localId": 1, "components": {
          "NameComponent": {"name": "Crate"},
          "MeshComponent": {"meshGuid": 101, "materialGuid": 0},
          "UnrelatedComponent": {"meshGuid": 999}
        }},
        {"localId": 2, "components": {
          "NameComponent": {"name": "Logo"},
          "UIImageComponent": {"textureAssetGuid": 102}
        }},
        {"localId": 3, "components": {
          "NameComponent": {"name": "Lamp"},
          "PrefabInstanceComponent": {"sourcePrefabGuid": 103}
        }},
        {"localId": 4, "components": {"MeshComponent": {"meshGuid": 101, "materialGuid": 104}}}
      ]
    })");
    std::unordered_map<std::uint64_t, unsigned> lookups;
    const auto resolver = [&](const std::uint64_t guid) -> Resolution {
        ++lookups[guid];
        switch (guid) {
        case 101: return {AE_ASSET_DOCTOR_UNREGISTERED, {}};
        case 102: return {AE_ASSET_DOCTOR_MISSING_FILE, "Content/Logo.asset"};
        case 104: return {AE_ASSET_DOCTOR_UNREADABLE_FILE, "Content/Private.asset"};
        default: return {};
        }
    };
    const auto noTextures = [](const std::string&) -> std::optional<std::vector<Texture>> { return std::vector<Texture>{}; };
    const auto report = ScanJson(payload, 2U, resolver, noTextures);
    assert(report && report->references == 5U && report->issues == 4U && report->rows.size() == 2U);
    assert(report->rows[0].localId == 1U && report->rows[0].name == "Crate");
    assert(kFields[report->rows[0].field].label == "Mesh");
    assert(report->rows[1].resolution.path == "Content/Logo.asset");
    assert(report->rows[1].resolution.reason == AE_ASSET_DOCTOR_MISSING_FILE);
    assert(lookups.size() == 4U && lookups[101] == 1U && lookups.count(0U) == 0U && lookups.count(999U) == 0U);
    const auto uncapped = ScanJson(payload, 96U, resolver, noTextures);
    assert(uncapped && uncapped->rows.size() == 4U &&
           uncapped->rows.back().resolution.reason == AE_ASSET_DOCTOR_UNREADABLE_FILE);
    const auto countOnly = ScanJson(payload, 0U, resolver, noTextures);
    assert(countOnly && countOnly->rows.empty() && countOnly->issues == 4U);
    const auto allPresent = ScanJson(payload, 10U, [](std::uint64_t) { return Resolution{}; }, noTextures);
    assert(allPresent && allPresent->issues == 0U && allPresent->references == 5U);
    auto malformed = payload;
    malformed["entities"][1]["components"]["MeshComponent"]["meshGuid"] = -5;
    assert(!ScanJson(malformed, 5U, resolver, noTextures));
    malformed = payload;
    malformed["entities"][1]["localId"] = 0;
    assert(!ScanJson(malformed, 5U, resolver, noTextures));
    assert(!ScanJson(ParseScene("{"), 5U, resolver, noTextures));
    assert(ParseScene(std::string(80, '[') + "0" + std::string(80, ']')).is_discarded());
    const auto material = ParseScene(R"({"albedoTexture": 101, "normalTexture": 102, "aoTexture": 0,
                                       "graphTextures": {"Detail": 103, "Unset": 0}, "heightTexture": 105})");
    const auto maps = ReadMaterialTextures(material);
    assert(maps && maps->size() == 4U && (*maps)[0].slot == "Albedo" && maps->back().slot == "Graph: Detail");
    assert(!ReadMaterialTextures(ParseScene(R"({"albedoTexture": -1, "normalTexture": 0, "aoTexture": 0})")));
    assert(!ReadMaterialTextures(ParseScene(R"({"albedoTexture": 1})")));
    assert(!ReadMaterialTextures(ParseScene(R"({"albedoTexture": 0, "normalTexture": 0, "aoTexture": 0, "graphTextures": []})")));
    const auto sharedMaterial = ParseScene(R"({"entities":[
      {"localId": 8, "components": {"NameComponent": {"name": "Prop"}, "MeshComponent": {"materialGuid": 501}}},
      {"localId": 9, "components": {"NameComponent": {"name": "Cube"}, "PrimitiveMeshComponent": {"materialGuid": 501}}}
    ]})");
    unsigned materialReads = 0U;
    unsigned textureLookups = 0U;
    const auto resolveIndirect = [&](const std::uint64_t guid) -> Resolution {
        if (guid == 501U) {
            return {0U, "Content/Shared.astd"};
        }
        ++textureLookups;
        return guid == 101U ? Resolution{AE_ASSET_DOCTOR_MISSING_FILE, "Content/Albedo.asset"} : Resolution{};
    };
    const auto readMaterial = [&](const std::string& path) {
        assert(path == "Content/Shared.astd");
        ++materialReads;
        return maps;
    };
    const auto indirect = ScanJson(sharedMaterial, 1U, resolveIndirect, readMaterial);
    assert(indirect && indirect->references == 2U && indirect->materials == 1U && indirect->textures == 8U);
    assert(indirect->issues == 2U && indirect->rows.size() == 1U && materialReads == 1U && textureLookups == 4U);
    const auto& issue = indirect->rows.front();
    assert(issue.guid == 101U && issue.ownerGuid == 501U && issue.name == "Prop");
    assert(issue.materialPath == "Content/Shared.astd" && issue.textureSlot == "Albedo");
    const auto unreadable = ScanJson(sharedMaterial, 2U, resolveIndirect, [](const std::string&) {
        return std::optional<std::vector<Texture>>{};
    });
    assert(unreadable && unreadable->issues == 2U && unreadable->rows[0].resolution.reason == AE_ASSET_DOCTOR_UNINSPECTED_MATERIAL);
    std::stop_source canceled;
    canceled.request_stop();
    assert(!ScanJson(sharedMaterial, 2U, resolveIndirect, readMaterial, canceled.get_token()));

    namespace Triage = AssetDoctorTriage;
    std::array<AeAssetDoctorIssue, 5> rows{};
    std::strcpy(rows[0].objectName, "Crate");
    std::strcpy(rows[0].slot, "Mesh");
    rows[0].assetGuid = 501U;
    std::strcpy(rows[1].objectName, "Crate");
    std::strcpy(rows[1].materialName, "Crate.astd");
    std::strcpy(rows[1].textureSlot, "Albedo");
    std::strcpy(rows[1].assetPath, "Content/CrateAlbedo.asset");
    rows[1].assetGuid = 102U;
    std::strcpy(rows[3].objectName, "Signpost");
    std::strcpy(rows[3].textureSlot, "Normal");
    const std::array keys{Triage::SearchKey(rows[0]), Triage::SearchKey(rows[1]),
                          Triage::SearchKey(rows[2]), Triage::SearchKey(rows[3]), Triage::SearchKey(rows[4])};
    assert((Triage::MatchRows(rows, keys, Triage::Filter::All, "  ALBEDO  cRaTe\t") == std::vector<std::uint32_t>{1U}));
    assert((Triage::MatchRows(rows, keys, Triage::Filter::MaterialTextures, "") == std::vector<std::uint32_t>{1U, 3U}));
    assert((Triage::MatchRows(rows, keys, Triage::Filter::Direct, "Crate") == std::vector<std::uint32_t>{0U}));
    assert((Triage::MatchRows(rows, keys, Triage::Filter::All, "102 Content/") == std::vector<std::uint32_t>{1U}));
    assert(Triage::MatchRows(rows, keys, Triage::Filter::MaterialTextures, "501").empty());
    assert(Triage::MatchRows(rows, keys, Triage::Filter::All, " \t ").size() == 5U);
    assert(Triage::FindPage(5U, 0U).end == 4U);
    const auto lastPage = Triage::FindPage(5U, 99U);
    assert(lastPage.first == 4U && lastPage.end == 5U && lastPage.number == 1U);
    assert(Triage::FindPage(0U, 99U).number == 0U);
    std::cout << "Asset Doctor smoke passed: exact slots, optional refs, resolution classes, caps, invalid scenes, shared materials, cancellation, search, filters and paging.\n";
}
