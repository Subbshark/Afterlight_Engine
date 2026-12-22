// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace AE::StagedSearch {
struct Match final { std::uint32_t row{}; float score{}; };
struct Result final {
    std::array<std::optional<Match>, 5> stages; // [0] is the #5 stage, [4] is #1
    [[nodiscard]] std::optional<Match> Winner() const { return stages.back(); }
};

// slots[0..4] list the query dimensions owned by samples #1..#5.
// Every other dimension counts as continuity.
// read(row, buffer) returns false for an ineligible or unreadable row.
// foot(row) returns a support foot mismatch penalty, 0 when unknown.
using RowReader = std::function<bool(std::uint32_t, std::span<float>)>;
using FootPenalty = std::function<float(std::uint32_t)>;
[[nodiscard]] Result Search(std::uint32_t rows, std::span<const float> query,
              const std::array<std::vector<std::uint32_t>, 5>& slots, const RowReader& read, const FootPenalty& foot);
} // namespace AE::StagedSearch
