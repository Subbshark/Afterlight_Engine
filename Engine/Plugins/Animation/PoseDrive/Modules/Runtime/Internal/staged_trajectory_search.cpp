// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "staged_trajectory_search.h"

#include <algorithm>
#include <cmath>

namespace AE::StagedSearch {
using RowReader = std::function<bool(std::uint32_t, std::span<float>)>;
using FootPenalty = std::function<float(std::uint32_t)>;
Result Search(std::uint32_t rows, std::span<const float> query,
              const std::array<std::vector<std::uint32_t>, 5>& slots, const RowReader& read, const FootPenalty& foot) {
    struct Candidate { std::uint32_t row; float continuity, foot; std::array<float, 5> slot; float score; };
    std::vector<bool> owned(query.size(), false);
    for (const auto& dims : slots) {
        if (dims.empty()) return {};
        for (const auto d : dims) {
            if (d >= query.size() || owned[d]) return {};
            owned[d] = true;
        }
    }
    std::vector<float> values(query.size());
    std::vector<Candidate> pool;
    const auto square = [&](std::size_t d) { const float e = values[d] - query[d]; return e * e; };
    for (std::uint32_t row = 0; row < rows; ++row) {
        if (!read(row, std::span<float>{values})) continue;
        Candidate c{row, 0.F, foot(row), {}, 0.F};
        for (std::size_t d = 0; d < query.size(); ++d) if (!owned[d]) c.continuity += square(d);
        float total = c.continuity + c.foot;
        for (std::size_t i = 0; i < slots.size(); ++i) {
            for (const auto d : slots[i]) c.slot[i] += square(d);
            total += c.slot[i];
        }
        if (std::isfinite(total)) pool.push_back(c);
    }
    constexpr std::array<std::size_t, 5> keep{64, 32, 16, 8, 1};
    constexpr std::array<float, 5> continuity{.25F, .4F, .6F, .8F, 1.F};
    Result result;
    for (std::size_t stage = 0; stage < 5 && !pool.empty(); ++stage) {
        for (auto& c : pool) {
            c.score = continuity[stage] * (c.continuity + c.foot);
            for (std::size_t i = 4 - stage; i < 5; ++i) c.score += c.slot[i];
        }
        const auto count = std::min(keep[stage], pool.size());
        std::partial_sort(pool.begin(), pool.begin() + count, pool.end(), [](const auto& a, const auto& b) {
            return a.score == b.score ? a.row < b.row : a.score < b.score;
        });
        pool.resize(count);
        result.stages[stage] = Match{pool.front().row, pool.front().score};
    }
    return result;
}
} // namespace AE::StagedSearch
