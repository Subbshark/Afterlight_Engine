// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "asset_doctor_scan.h"
#include "level_asset_metrics.h"
#include "scene_budget_rating.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <sstream>
#include <string>

namespace {
void U32(std::string& bytes, std::uint32_t n) {
    for (unsigned i = 0; i < 4U; ++i) bytes.push_back(static_cast<char>((n >> (8U * i)) & 255U));
}
}

int main() {
    using namespace AE::PluginServices;
    const auto saved = AssetDoctor::ParseScene(R"({
      "entities":[
       {"localId":1,"components":{"NameComponent":{"name":"Crate A"},"MeshComponent":{"meshGuid":11,"materialGuid":12}}},
       {"localId":2,"components":{"NameComponent":{"name":"Crate B"},"MeshComponent":{"meshGuid":11,"materialGuid":12}}},
       {"localId":3,"components":{"NameComponent":{"name":"HUD"},"UIImageComponent":{"textureAssetGuid":14}}},
       {"localId":4,"components":{"PrimitiveMeshComponent":{"materialGuid":15}}}
      ]
    })");
    unsigned materialReads = 0;
    const auto resolve = [](const std::uint64_t guid) {
        return AssetDoctor::Resolution{0U, "asset-" + std::to_string(guid)};
    };
    const auto readMaterial = [&](const std::string& path) -> std::optional<std::vector<AssetDoctor::Texture>> {
        ++materialReads;
        if (path == "asset-15") return std::nullopt;
        return std::vector<AssetDoctor::Texture>{{14, "Albedo"}, {18, "Normal"}};
    };
    const auto scan = AssetDoctor::ScanJson(saved, 0, resolve, readMaterial, {}, true);
    assert(scan && scan->uses.size() == 3U && materialReads == 2U);
    assert(scan->uses[0].owner.guid == 11U && scan->uses[0].references == 2U);
    assert(scan->uses[1].owner.guid == 14U && scan->uses[1].references == 3U);
    assert(scan->uses[1].owner.ownerGuid == 12U); // Uses the material field to verify the live owner.
    assert(scan->uses[2].owner.guid == 18U && scan->uses[2].references == 2U);
    assert(scan->uninspectedMaterials == 1U && scan->rows.empty());
    auto doctor = AssetDoctor::ScanJson(saved, 32, resolve, readMaterial);
    assert(doctor && doctor->uses.empty() && doctor->rows.size() == 1U);
    std::stop_source stopped;
    stopped.request_stop();
    assert(!AssetDoctor::ScanJson(saved, 0, resolve, readMaterial, stopped.get_token(), true));

    std::string mesh;
    U32(mesh, 3);
    mesh.resize(mesh.size() + 96, '\0');
    U32(mesh, 6);
    auto truncated = std::istringstream(mesh);
    assert(!ReadNativeLevelAssetMetrics(truncated, AE_ASSET_KIND_MESH, mesh.size()).known);
    mesh.resize(mesh.size() + 24, '\0');
    auto meshStream = std::istringstream(mesh);
    const auto geometry = ReadNativeLevelAssetMetrics(meshStream, AE_ASSET_KIND_MESH, mesh.size());
    assert(geometry.known && geometry.triangles == 2U);
    assert(static_cast<std::size_t>(meshStream.tellg()) == 104U); // No index data read either.

    std::string texture;
    U32(texture, 0x58545655U);
    U32(texture, 3U);
    U32(texture, 4096U);
    U32(texture, 2048U);
    U32(texture, 0U);
    texture.resize(44, '\0');
    auto textureStream = std::istringstream(texture);
    const auto pixels = ReadNativeLevelAssetMetrics(textureStream, AE_ASSET_KIND_TEXTURE, texture.size());
    assert(pixels.known && pixels.width == 4096U && pixels.height == 2048U);
    texture[4] = 9;
    auto futureTexture = std::istringstream(texture);
    assert(!ReadNativeLevelAssetMetrics(futureTexture, AE_ASSET_KIND_TEXTURE, texture.size()).known);

    std::array<AeLevelAssetRow, 3> rows{};
    rows[0].kind = AE_ASSET_KIND_MESH;
    rows[0].flags = AE_LEVEL_ASSETS_HAS_METRICS;
    rows[0].triangles = 40'000U;
    rows[0].references = 3U;
    rows[1].kind = AE_ASSET_KIND_TEXTURE;
    rows[1].flags = AE_LEVEL_ASSETS_HAS_METRICS;
    rows[1].width = 4096U;
    rows[1].height = 2048U;
    rows[2].kind = AE_ASSET_KIND_TEXTURE;
    rows[2].storedBytes = 100'000'000U; // Unknown format; do not silently deem it over budget.
    using namespace SceneBudget;
    assert(TrianglesInLevel(rows[0]) == 120'000U);
    assert(Rank(rows, profiles[1], Filter::All) == (std::vector<std::size_t>{0, 1, 2}));
    assert(Rank(rows, profiles[1], Filter::OverBudget).size() == 2U);
    assert(Rank(rows, profiles[2], Filter::OverBudget).empty());
    assert(Rank(rows, profiles[1], Filter::Textures).size() == 2U);
    assert(Rank(rows, profiles[1], Filter::Meshes) == (std::vector<std::size_t>{0}));
    rows[0].triangles = UINT64_MAX;
    assert(TrianglesInLevel(rows[0]) == UINT64_MAX);
}
