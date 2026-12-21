// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "posedrive_turn_preset.h"

#include <string>
#include <string_view>

namespace AE::PoseDrive {

// Shared by the plugin authoring code and the runtime parser. No engine types
// are needed across this PoseDrive module boundary.
[[nodiscard]] bool ReadAuthoredTurnNumber(std::string_view text, double& out);
[[nodiscard]] std::string TrimAuthoredTurnName(std::string_view text);
[[nodiscard]] bool ValidateAuthoredTurnPreset(const TurnPreset& preset);
[[nodiscard]] bool ValidateAuthoredTurnTravel(std::string_view text);
[[nodiscard]] std::string CombineAuthoredTurnRow(std::string_view original, const std::string& row,
                                                 bool replace, std::string& merged);

} // namespace AE::PoseDrive
