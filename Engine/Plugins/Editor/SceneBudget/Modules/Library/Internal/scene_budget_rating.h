// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_level_assets.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace SceneBudget {

struct Profile {
    const char* name;
    std::uint32_t trianglesPerAsset;
    std::uint32_t textureEdge;
};

// Authoring review thresholds, not renderer or device limits.
inline constexpr std::array profiles{Profile{"Compatibility", 25'000U, 1024U},
                                     Profile{"Mobile", 50'000U, 2048U},
                                     Profile{"Forward+", 200'000U, 4096U}};

enum class Filter : std::uint8_t { All, Meshes, Textures, OverBudget };

inline bool Known(const AeLevelAssetRow& a) { return (a.flags & AE_LEVEL_ASSETS_HAS_METRICS) != 0U; }

inline std::uint64_t TrianglesInLevel(const AeLevelAssetRow& a) {
    constexpr auto cap = std::numeric_limits<std::uint64_t>::max();
    return a.references > 0U && a.triangles > cap / a.references ? cap : a.triangles * a.references;
}

inline double Score(const AeLevelAssetRow& a, const Profile& p) {
    if (!Known(a)) return -1.0;
    if (a.kind == AE_ASSET_KIND_MESH) return static_cast<double>(TrianglesInLevel(a)) / p.trianglesPerAsset;
    return static_cast<double>(std::max(a.width, a.height)) / p.textureEdge;
}

inline std::vector<std::size_t> Rank(const std::span<const AeLevelAssetRow> rows, const Profile& p,
                                     const Filter filter) {
    std::vector<std::size_t> ids;
    ids.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& a = rows[i];
        if ((filter == Filter::Meshes && a.kind != AE_ASSET_KIND_MESH) ||
            (filter == Filter::Textures && a.kind != AE_ASSET_KIND_TEXTURE) ||
            (filter == Filter::OverBudget && Score(a, p) <= 1.0)) continue;
        ids.push_back(i);
    }
    std::sort(ids.begin(), ids.end(), [&](const auto a, const auto b) {
        const double sa = Score(rows[a], p);
        const double sb = Score(rows[b], p);
        if (sa != sb) return sa > sb;
        if (rows[a].storedBytes != rows[b].storedBytes) return rows[a].storedBytes > rows[b].storedBytes;
        if (rows[a].guid != rows[b].guid) return rows[a].guid < rows[b].guid;
        return a < b;
    });
    return ids;
}

} // namespace SceneBudget
