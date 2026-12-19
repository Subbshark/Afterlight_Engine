// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <string>
#include <string_view>

namespace AE::PoseDrive {

// Shared by the plugin authoring code and the runtime parser. No engine types
// are needed across this PoseDrive module boundary.
[[nodiscard]] bool ValidateAuthoredTurnTravel(std::string_view text);
[[nodiscard]] std::string CombineAuthoredTurnRow(std::string_view original, const std::string& row,
                                                 bool replace, std::string& merged);

} // namespace AE::PoseDrive
