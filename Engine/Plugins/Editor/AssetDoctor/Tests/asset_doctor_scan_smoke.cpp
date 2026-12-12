// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "asset_doctor_scan.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <unordered_map>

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
    const auto report = ScanJson(payload, 2U, resolver);
    assert(report && report->references == 5U && report->issues == 4U && report->rows.size() == 2U);
    assert(report->rows[0].localId == 1U && report->rows[0].name == "Crate");
    assert(kFields[report->rows[0].field].label == "Mesh");
    assert(report->rows[1].resolution.path == "Content/Logo.asset");
    assert(report->rows[1].resolution.reason == AE_ASSET_DOCTOR_MISSING_FILE);
    assert(lookups.size() == 4U && lookups[101] == 1U && lookups.count(0U) == 0U && lookups.count(999U) == 0U);
    const auto uncapped = ScanJson(payload, 96U, resolver);
    assert(uncapped && uncapped->rows.size() == 4U &&
           uncapped->rows.back().resolution.reason == AE_ASSET_DOCTOR_UNREADABLE_FILE);
    const auto countOnly = ScanJson(payload, 0U, resolver);
    assert(countOnly && countOnly->rows.empty() && countOnly->issues == 4U);
    const auto allPresent = ScanJson(payload, 10U, [](std::uint64_t) { return Resolution{}; });
    assert(allPresent && allPresent->issues == 0U && allPresent->references == 5U);
    auto malformed = payload;
    malformed["entities"][1]["components"]["MeshComponent"]["meshGuid"] = -5;
    assert(!ScanJson(malformed, 5U, resolver));
    malformed = payload;
    malformed["entities"][1]["localId"] = 0;
    assert(!ScanJson(malformed, 5U, resolver));
    assert(!ScanJson(ParseScene("{"), 5U, resolver));
    assert(ParseScene(std::string(80, '[') + "0" + std::string(80, ']')).is_discarded());
    std::cout << "Asset Doctor smoke passed: exact slots, optional refs, resolution classes, caps and invalid scenes.\n";
}
