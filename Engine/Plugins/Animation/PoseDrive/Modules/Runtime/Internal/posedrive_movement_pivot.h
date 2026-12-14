// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "posedrive_stop_distance.h"
#include "posedrive_trajectory.h"

#include <numbers>

namespace AE::PoseDrive {

struct MovementPivot final {
    std::string current, intent, grounded;
    std::string left, right;
    double releaseSeconds = 0;
    double minSpeed = 0;
    double enterDegrees = 0, rearmDegrees = 0, maxDegrees = 0;

    [[nodiscard]] static std::optional<MovementPivot> Parse(std::string_view text) {
        if (text.size() > 4096U) return std::nullopt;
        std::array<std::string_view, 10> fields{};
        for (std::size_t i = 0; i < fields.size(); ++i) {
            const auto split = text.find(';');
            if ((split == std::string_view::npos) != (i == fields.size() - 1U)) return std::nullopt;
            fields[i] = StopDistanceProfile::Trim(text.substr(0, split));
            if (fields[i].empty()) return std::nullopt;
            if (split != std::string_view::npos) text.remove_prefix(split + 1U);
        }
        MovementPivot data;
        data.current = fields[0]; data.intent = fields[1]; data.grounded = fields[2];
        data.left = fields[3]; data.right = fields[4];
        if (data.current == data.intent || data.left == data.right ||
            !StopDistanceProfile::Read(fields[5], data.releaseSeconds) ||
            !StopDistanceProfile::Read(fields[6], data.minSpeed) ||
            !StopDistanceProfile::Read(fields[7], data.enterDegrees) ||
            !StopDistanceProfile::Read(fields[8], data.rearmDegrees) ||
            !StopDistanceProfile::Read(fields[9], data.maxDegrees)) return std::nullopt;
        // Reject idle and about-face assets here; this policy is for a cut,
        // not Turn in Place or 180-degree reversal.
        if (data.releaseSeconds < 0.05 || data.releaseSeconds > 5.0 || data.minSpeed < 0.05 || data.minSpeed > 30.0 ||
            data.rearmDegrees >= data.enterDegrees || data.enterDegrees < 30.0 ||
            data.enterDegrees >= data.maxDegrees || data.maxDegrees > 150.0) return std::nullopt;
        return data;
    }

    [[nodiscard]] bool IsPivot(const std::string_view clip) const noexcept {
        return clip == left || clip == right;
    }

    [[nodiscard]] std::optional<double> Angle(const PlanarVector from, const PlanarVector to) const noexcept {
        const double x = from.x, z = from.z, u = to.x, v = to.z;
        const double currentSpeed = std::hypot(x, z), intentSpeed = std::hypot(u, v);
        if (!std::isfinite(currentSpeed) || !std::isfinite(intentSpeed) ||
            currentSpeed < minSpeed || intentSpeed < minSpeed) return std::nullopt;
        return std::atan2(z * u - x * v, x * u + z * v) * (180.0 / std::numbers::pi);
    }
};

} // namespace AE::PoseDrive
