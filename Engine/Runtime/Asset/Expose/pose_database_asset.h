// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "asset_guid.h"

namespace AE::Asset {

inline constexpr std::size_t kMaximumPoseDatabaseClipRules = 8192U;
inline constexpr std::size_t kMaximumPoseDatabaseIdentifierBytes = 128U;
inline constexpr std::size_t kMaximumPoseDatabaseSchemaBytes = 256U * 1024U;
inline constexpr std::size_t kMaximumPoseDatabaseTags = 32U;
inline constexpr std::size_t kMaximumPoseDatabaseRequirements = 16U;
inline constexpr std::size_t kMaximumPoseDatabaseCategories = 64U;
inline constexpr std::size_t kMaximumPoseDatabaseCategoryBytes = 1024U;
inline constexpr std::size_t kMaximumPoseDatabaseTimeWarps = 4U;
inline constexpr std::size_t kMaximumPoseDatabaseMirrorPairs = 256U;
inline constexpr std::size_t kMaximumPoseDatabasePayloadBytes = 16U * 1024U * 1024U;

/// What a Pose Database does with one clip of its animation library. A clip with no rule is used as is (enabled, not
/// looping, no tags).
struct PoseDatabaseClipRule final {
    AssetGuid clip{};
    bool enabled = true;
    bool looping = false;
    /// Tag names (from the schema's tags) every sample of the clip carries.
    std::vector<std::string> tags;
    /// What must hold around the character for the clip to be played, as text the PoseDrive plugin reads
    /// ("env.wallDistance=0.2..1.0"). The engine stores and bounds it; it does not interpret it.
    std::vector<std::string> requirements;
    /// Also build a left/right mirrored copy of the clip (needs the database's mirror pairs).
    bool mirrored = false;
    /// Also build copies of the clip played at these speeds (each from 0.25 to 4, not 1, not repeated). The engine
    /// stores and bounds them; the PoseDrive plugin builds the copies.
    std::vector<float> timeWarps;
    [[nodiscard]] bool operator==(const PoseDatabaseClipRule&) const noexcept = default;
};

/// A movement category the database offers a Pose Search node: its id and the text the PoseDrive plugin reads
/// ("speed=0.2..1.6; direction=-45..45; tags=walk"). The engine stores and bounds it; it does not interpret it.
struct PoseDatabaseCategory final {
    std::string id;
    std::string text;
    [[nodiscard]] bool operator==(const PoseDatabaseCategory&) const noexcept = default;
};

/// A Pose Database as it is authored: where its clips come from, what it measures and how it is built. The built
/// (cooked) search database is made from this by the PoseDrive plugin, which also owns what the schema text means;
/// the engine stores and validates only the shape so the asset has a GUID, is cooked and has its dependencies listed.
struct PoseDatabaseAsset final {
    std::string databaseId;
    /// The Animation Library the database takes its clips from (invalid until one is chosen).
    AssetGuid animationLibrary{};
    /// Legacy embedded pose schema. New databases reference a reusable Pose Schema asset instead.
    std::string schemaJson;
    std::vector<PoseDatabaseClipRule> clipRules;
    /// The movement categories of the database (empty: none).
    std::vector<PoseDatabaseCategory> movementCategories;
    /// The plane a mirrored copy is reflected in ("x": left and right are along X; "z") and the joints that are each
    /// other's left and right (a left name, a right name). The engine stores and bounds them; the plugin reads them.
    std::string mirrorAxis = "x";
    std::vector<std::pair<std::string, std::string>> mirrorPairs;
    /// "float32", "float16" or "uint8".
    std::string quantization = "float32";
    /// "auto", "linear", "kd" or "vp".
    std::string index = "auto";
    /// The standalone Pose Schema asset (invalid when unassigned or using the legacy embedded schema).
    AssetGuid schemaAsset{};
    [[nodiscard]] bool operator==(const PoseDatabaseAsset&) const noexcept = default;
};

/// Whether the descriptor is storable: a non-empty bounded id, a schema within the size cap, unique non-zero rule
/// GUIDs, bounded NUL-free tag names (at most `kMaximumPoseDatabaseTags` per rule) and a known quantization and index.
[[nodiscard]] bool IsPoseDatabaseAssetValid(const PoseDatabaseAsset& asset) noexcept;

/// Writes `asset` to `path` as a `.ae*` envelope with `AssetKind::PoseDatabase`. False (logged) for an invalid
/// descriptor or a failed write.
[[nodiscard]] bool SavePoseDatabaseAsset(const PoseDatabaseAsset& asset, const std::filesystem::path& path);

/// Loads `path`, filling `outAsset` only when the envelope is a PoseDatabase and the contents validate.
[[nodiscard]] bool LoadPoseDatabaseAsset(const std::filesystem::path& path, PoseDatabaseAsset& outAsset);

} // namespace AE::Asset
