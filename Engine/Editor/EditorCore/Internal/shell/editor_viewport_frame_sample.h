// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <optional>
#include <vector>

namespace AE::Editor {

/// Intervals between editor frame starts include pacing and waits. They measure
/// editor cadence independently of simulation delta clamping and GPU timers.
class ViewportFrameSample final {
public:
    using Clock = std::chrono::steady_clock;
    struct Result final {
        double fps;
        double p95Milliseconds;
    };

    explicit ViewportFrameSample(Clock::time_point now) : m_ready(now + std::chrono::seconds(2)) {
        m_intervals.reserve(kMaxIntervals);
    }

    [[nodiscard]] std::optional<Result> Observe(Clock::time_point now) {
        if (m_finished || now < m_ready) return std::nullopt;
        if (!m_first) {
            m_first = m_previous = now;
            return std::nullopt;
        }
        if (now <= m_previous) return std::nullopt;
        m_intervals.push_back(std::chrono::duration<double, std::milli>(now - m_previous).count());
        m_previous = now;
        const auto elapsed = now - *m_first;
        if (elapsed < std::chrono::seconds(8) && m_intervals.size() < kMaxIntervals) return std::nullopt;
        m_finished = true;

        // Match the interpolation in Engine/Tools/performance/frame_report.py.
        std::sort(m_intervals.begin(), m_intervals.end());
        const double position = 0.95 * static_cast<double>(m_intervals.size() - 1U);
        const auto lo = static_cast<std::size_t>(position);
        const auto hi = std::min(lo + 1U, m_intervals.size() - 1U);
        const double p95 = m_intervals[lo] + (m_intervals[hi] - m_intervals[lo]) * (position - static_cast<double>(lo));
        return Result{static_cast<double>(m_intervals.size()) / std::chrono::duration<double>(elapsed).count(), p95};
    }

private:
    static constexpr std::size_t kMaxIntervals = 8192U;
    Clock::time_point m_ready;
    std::optional<Clock::time_point> m_first;
    Clock::time_point m_previous{};
    std::vector<double> m_intervals;
    bool m_finished = false;
};

} // namespace AE::Editor
