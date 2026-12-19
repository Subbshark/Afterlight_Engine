// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include "posedrive_turn_preset.h"

#include "posedrive_database.h"
#include "posedrive_movement.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace AE::PoseDrive {

// The pose databases the running game has loaded, by name, ready for graph nodes to search. A database knows its clips
// by id (the string a clip was cooked under); the engine plays clips by asset guid, so adding a database also says
// which guid each of its clips is. Adding checks everything a search later relies on, so a node never meets a
// database whose clips are unbound or whose rows are not grouped by clip.

/// An asset's guid, as the plugin SDK's asset service gives it (0 is no asset).
using ClipGuid = std::uint64_t;

/// Which asset a database clip id is.
/// A movement category a database offers: the id and the text ParseMovementCategory reads.
struct LibraryCategory final {
    std::string id;
    std::string text;
};

struct LibraryClip final {
    std::string clipId;
    ClipGuid guid{};
    /// What must hold around the character for the clip to be played (see ParseRequirement); empty: anywhere.
    std::vector<std::string> requirements;
};

/// Where one schema channel's values sit in a feature row.
struct ChannelSpan final {
    std::string channelId;
    ChannelKind kind = ChannelKind::JointPosition;
    /// Which of the channel's offsets this block is for.
    std::uint32_t offsetIndex = 0U;
    std::uint32_t offsetCount = 1U;
    std::uint32_t firstDimension = 0U;
    std::uint32_t dimensions = 0U;
};

/// A database as the library keeps it, with what searching it needs worked out once.
struct LibraryEntry final {
    std::shared_ptr<const PoseDatabase> database;
    /// By database clip index.
    std::vector<ClipGuid> clipGuids;
    /// By database clip index: its samples are the rows `[clipFirstRow, clipEndRow)`, in time order.
    std::vector<std::uint32_t> clipFirstRow;
    std::vector<std::uint32_t> clipEndRow;
    /// By database clip index: the numbers that must be in range for the clip to be played (its capability). Empty
    /// for a clip that can be played anywhere.
    std::vector<std::vector<MovementCondition>> clipRequirements;
    /// Whether any clip has requirements.
    bool hasRequirements = false;
    /// The database holds mirrored copies. The host cannot play a mirrored clip yet, so the node never picks one.
    bool hasMirrored = false;
    /// The movement categories the database offers, in the order it lists them.
    std::vector<MovementCategory> categories;
    /// Every block of the schema, in row order.
    std::vector<ChannelSpan> spans;
    std::vector<TurnPreset> turnPresets;

    /// The database clip a guid is, or -1.
    [[nodiscard]] std::int32_t ClipOf(ClipGuid guid) const noexcept;
    /// The row of `clip` nearest to `timeSeconds`, or -1 when the clip has no rows.
    [[nodiscard]] std::int64_t NearestRow(std::uint32_t clip, double timeSeconds) const noexcept;
};

enum class LibraryCode : std::uint8_t {
    Ok = 0,
    NotLoaded,
    EmptyId,
    DuplicateId,
    UnboundClip,
    UnknownClip,
    DuplicateGuid,
    RowsNotGroupedByClip,
    SchemaMismatch,
    InvalidRequirement,
    InvalidCategory,
};

struct LibraryResult final {
    LibraryCode code = LibraryCode::NotLoaded;
    std::string message;
    [[nodiscard]] bool IsOk() const noexcept {
        return code == LibraryCode::Ok;
    }
};

/// Thread-safe. Entries are shared, so a node that found one keeps it alive while the library replaces or drops it.
class PoseDatabaseLibrary final {
public:
    /// Adds `database` under `id`, with one binding for each of its clips.
    [[nodiscard]] LibraryResult Add(std::string id, std::shared_ptr<const PoseDatabase> database,
                                    std::span<const LibraryClip> clips, std::span<const LibraryCategory> categories = {});
    /// Replaces the database under `id` (it must exist) after the same checks; the old one stays alive for anyone using it.
    [[nodiscard]] LibraryResult Replace(const std::string& id, std::shared_ptr<const PoseDatabase> database,
                                        std::span<const LibraryClip> clips, std::span<const LibraryCategory> categories = {});
    [[nodiscard]] LibraryResult Add(std::string id, std::shared_ptr<const PoseDatabase> database,
        std::span<const LibraryClip> clips, std::span<const LibraryCategory> categories, std::span<const TurnPreset> presets);
    [[nodiscard]] LibraryResult Replace(const std::string& id, std::shared_ptr<const PoseDatabase> database,
        std::span<const LibraryClip> clips, std::span<const LibraryCategory> categories, std::span<const TurnPreset> presets);
    bool Remove(const std::string& id);
    [[nodiscard]] std::shared_ptr<const LibraryEntry> Find(const std::string& id) const;
    [[nodiscard]] std::size_t Count() const;
    /// The ids held, in alphabetical order.
    [[nodiscard]] std::vector<std::string> Ids() const;

private:
    mutable std::mutex m_mutex;
    std::unordered_map<std::string, std::shared_ptr<const LibraryEntry>> m_entries;
};

} // namespace AE::PoseDrive
