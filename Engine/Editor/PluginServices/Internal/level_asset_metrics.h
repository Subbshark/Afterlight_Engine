// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_level_assets.h"

#include <array>
#include <cstdint>
#include <istream>
#include <optional>

namespace AE::PluginServices {

struct LevelAssetMetrics {
    std::uint64_t bytes = 0U;
    std::uint64_t triangles = 0U;
    std::uint32_t width = 0U, height = 0U;
    bool known = false;
};

inline std::optional<std::uint32_t> ReadMetricU32(std::istream& in) {
    std::array<unsigned char, 4> b{};
    if (!in.read(reinterpret_cast<char*>(b.data()), b.size())) return std::nullopt;
    return static_cast<std::uint32_t>(b[0]) | (static_cast<std::uint32_t>(b[1]) << 8U) |
           (static_cast<std::uint32_t>(b[2]) << 16U) | (static_cast<std::uint32_t>(b[3]) << 24U);
}

// Native asset payload metadata only. Seek past vertex records instead of reading
// the geometry, texture pixels, bones or the model's embedded animation takes.
inline LevelAssetMetrics ReadNativeLevelAssetMetrics(std::istream& payload, const std::uint32_t kind,
                                                     const std::uint64_t bytes) {
    LevelAssetMetrics result{bytes};
    if (kind == AE_ASSET_KIND_MESH) {
        constexpr std::uint64_t vertexStride = 8U * sizeof(float);
        const auto vertices = ReadMetricU32(payload);
        if (!vertices || *vertices == 0U || bytes < 8U) return result;
        const auto vertexBytes = static_cast<std::uint64_t>(*vertices) * vertexStride;
        if (vertexBytes > bytes - 8U ||
            !payload.seekg(static_cast<std::streamoff>(vertexBytes), std::ios::cur)) return result;
        const auto indices = ReadMetricU32(payload);
        if (!indices || *indices == 0U || *indices % 3U != 0U ||
            static_cast<std::uint64_t>(*indices) * sizeof(std::uint32_t) > bytes - 8U - vertexBytes) return result;
        result.triangles = *indices / 3U;
        result.known = true;
    } else if (kind == AE_ASSET_KIND_TEXTURE) {
        // Existing tagged texture revisions 1–3 and the original untagged header.
        constexpr std::uint32_t versioned = 0x58545655U;
        auto width = ReadMetricU32(payload);
        if (width == versioned) {
            const auto version = ReadMetricU32(payload);
            if (!version || *version < 1U || *version > 3U ||
                bytes < (*version == 3U ? 40U : 36U)) return result;
            width = ReadMetricU32(payload);
        }
        const auto height = ReadMetricU32(payload);
        const auto format = ReadMetricU32(payload);
        if (!width || !height || !format || *width == 0U || *height == 0U ||
            *width > 65536U || *height > 65536U || *format > 1U || bytes < 20U) return result;
        result.width = *width;
        result.height = *height;
        result.known = true;
    }
    return result;
}

} // namespace AE::PluginServices
