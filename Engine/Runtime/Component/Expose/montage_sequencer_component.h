// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "asset_guid.h"

#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <unordered_set>
#include <string>
#include <utility>
#include <vector>

namespace AE::Scene {

/// Where a montage is in its playback.
enum class MontagePhase : std::uint8_t {
    Stopped = 0,
    BlendIn,
    Playing,
    BlendOut,
};

/// A montage's live playback (runtime only, never saved).
struct MontagePlayback final {
    MontagePhase phase = MontagePhase::Stopped;
    double time = 0.0;              ///< montage seconds
    std::string section;            ///< the section playing
    double phaseTime = 0.0;         ///< seconds into the blend in / out
    float weight = 0.0F;            ///< how much of the pose is the montage's
    std::vector<bool> activeStates; ///< per notify state: inside it now
    std::uint64_t chanceSeed = 0x9E3779B97F4A7C15ULL; ///< drives notify trigger chances (deterministic)
};

/// What a script asked of the slot; the engine carries it out on its next animation pass.
enum class MontageRequest : std::uint8_t {
    None = 0,
    Play,
    JumpTo,
    Stop,
};

/// MontageSequencer: the montages a character (or any object with a skeleton under it) can play - its
/// attacks, reloads, emotes. A script plays one by its file name: `montage.play("Attack")` plays
/// the montage file Attack.aemontage set here. While it plays, its pose is blended over what the
/// character's AnimationSequencer / AnimationGraph poses, and its notifies reach the script.
struct MontageSequencerComponent final {
    // Ordered, owned Montage assets. Same capacity as the Animation Library.
    static constexpr std::size_t kMaximumOwnedMontages = 4096U;
    std::vector<Asset::AssetGuid> library;
    /// A linked Montage Library adds its entries without copying or modifying that asset.
    Asset::AssetGuid libraryRef;

    // ---- Runtime state; never saved -------------------------------------------------------------
    MontageRequest request = MontageRequest::None;
    std::string requestMontage;   ///< Play: the montage's name (file stem)
    std::string requestSection;   ///< Play / JumpTo: the section (empty: the first)
    Asset::AssetGuid playing;  ///< the montage playing
    std::string playingName;
    MontagePlayback playback;
    /// The playing montage's curves at the playhead, for `montage.curve(name)`.
    std::vector<std::pair<std::string, float>> curveValues;

    bool AddMontage(const Asset::AssetGuid guid) {
        if (guid == Asset::kInvalidAssetGuid || library.size() >= kMaximumOwnedMontages ||
            std::find(library.begin(), library.end(), guid) != library.end()) return false;
        library.push_back(guid);
        return true;
    }
    bool RemoveMontage(const Asset::AssetGuid guid) {
        return std::erase(library, guid) != 0;
    }
    [[nodiscard]] bool HasValidLibrary() const {
        if (library.size() > kMaximumOwnedMontages) return false;
        std::unordered_set<Asset::AssetGuid> seen;
        for (const auto guid : library) {
            if (guid == Asset::kInvalidAssetGuid || !seen.insert(guid).second) return false;
        }
        return true;
    }
    [[nodiscard]] bool IsPlaying() const noexcept { return playback.phase != MontagePhase::Stopped; }

    /// Authored data only: a playing slot equals its saved self.
    [[nodiscard]] bool operator==(const MontageSequencerComponent& other) const noexcept {
        return library == other.library && libraryRef == other.libraryRef;
    }
};

} // namespace AE::Scene
