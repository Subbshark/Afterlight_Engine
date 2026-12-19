// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace AE::PoseDrive {

inline constexpr std::string_view kLegacyTurnPreset = "(Legacy node settings)";
inline constexpr std::array<std::string_view,3> kTurnGaits{"Walk","Run","Sprint"};
inline constexpr std::size_t kMaximumTurnPresets = 16;
inline constexpr std::size_t kMaximumTurnPresetId = 64;

struct TurnPreset final {
    // The authored name is the stable selection key. Editing rows does not change it.
    std::string id;
    std::array<std::string,3> rows;
    double rearm = 25, seam = 8, rate = 4, settle = .24;
    bool rearRight = false;
    [[nodiscard]] bool operator==(const TurnPreset&) const noexcept = default;
};

} // namespace AE::PoseDrive
