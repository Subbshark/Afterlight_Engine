// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "staged_trajectory_search.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace AE::StagedSearch {
using RowReader = std::function<bool(std::uint32_t, std::span<float>)>;
using FootPenalty = std::function<float(std::uint32_t)>;
std::uint32_t DirectionPriority(float pathX, float pathZ, float desiredX, float desiredZ,
                                bool steady, bool looping, bool deceleratingEntry) noexcept {
    const double length = std::hypot(static_cast<double>(pathX), static_cast<double>(pathZ));
    const double speed = std::hypot(static_cast<double>(desiredX), static_cast<double>(desiredZ));
    const double dot = static_cast<double>(pathX) * desiredX + static_cast<double>(pathZ) * desiredZ;
    constexpr double aligned = .866025403784; // within 30 degrees
    constexpr double precise = .965925826289; // within 15 degrees
    const bool moving = length > .01 && speed > 0.;
    const double product = length * speed;
    if (steady) {
        // Once the controller has settled, do not let continuation costs hold an
        // adjacent heading over an available precise loop. A compatible loop
        // still beats a one-shot; sparse banks keep the broad fallbacks.
        if (moving && dot >= aligned * product)
            return (looping ? 0U : 2U) + (dot >= precise * product ? 0U : 1U);
        return (moving && dot > 0. ? 4U : 6U) + (looping ? 0U : 1U);
    }
    const std::uint32_t direction = moving && dot >= aligned * product ? 0U :
        moving && dot > 0. ? 1U : 2U;
    return 2U * direction + (deceleratingEntry ? 1U : 0U);
}


bool DeceleratingEntry(float nearX, float nearZ, float nearSeconds,
                       float previousX, float previousZ, float farX, float farZ, float tailSeconds,
                       float desiredX, float desiredZ) noexcept {
    const double speed = std::hypot(static_cast<double>(desiredX), static_cast<double>(desiredZ));
    if (!(speed > 0.) || !(nearSeconds > 0.F) || !(tailSeconds > 0.F)) return false;
    const double head = (static_cast<double>(nearX)*desiredX + static_cast<double>(nearZ)*desiredZ) / (speed*nearSeconds);
    const double tail = ((static_cast<double>(farX)-previousX)*desiredX +
                         (static_cast<double>(farZ)-previousZ)*desiredZ) / (speed*tailSeconds);
    return tail < std::max(.05, .8*head);
}

Result Search(std::uint32_t rows, std::span<const float> query,
              const std::array<std::vector<std::uint32_t>, 5>& slots, const RowReader& read, const FootPenalty& foot, const RowPriority& priority) {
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
    auto bestPriority = std::numeric_limits<std::uint32_t>::max();
    float upperBound = std::numeric_limits<float>::infinity();
    bool boundSafe = true;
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
        if (!std::isfinite(total)) continue;
        const auto tier = priority ? priority(row, values) : 0U;
        if (tier > bestPriority) continue;
        if (tier < bestPriority) {
            pool.clear();
            bestPriority = tier;
            upperBound = std::numeric_limits<float>::infinity();
            boundSafe = true;
        }
        upperBound = std::min(upperBound, total);
        boundSafe = boundSafe && c.continuity + c.foot >= 0.F;
        pool.push_back(c);
    }
    constexpr std::array<float, 5> continuity{.25F, .4F, .6F, .8F, 1.F};
    Result result;
    if (!pool.empty()) result.priority = bestPriority;
    for (std::size_t stage = 0; stage < 5 && !pool.empty(); ++stage) {
        for (auto& c : pool) {
            c.score = continuity[stage] * (c.continuity + c.foot);
            for (std::size_t i = 4 - stage; i < 5; ++i) c.score += c.slot[i];
        }
        // Each prefix cost is a lower bound on the final score. Fixed row
        // quotas can erase the right clip when a dense clip fills the far
        // shortlist. Retain every row that can still beat a complete match.
        // With a signed penalty the bound is not guaranteed; keep all rows.
        if (boundSafe) std::erase_if(pool, [upperBound](const auto& c) { return c.score > upperBound; });
        if (pool.empty()) break;
        const auto best = std::min_element(pool.begin(), pool.end(), [](const auto& a, const auto& b) {
            return a.score == b.score ? a.row < b.row : a.score < b.score;
        });
        result.stages[stage] = Match{best->row, best->score};
    }
    return result;
}
} // namespace AE::StagedSearch
