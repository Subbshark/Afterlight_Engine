// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "posedrive_stop_distance.h"

#include <algorithm>
#include <array>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace AE::PoseDrive {

// A data-authored window. Lower edges inclusive; upper edges exclusive, except the natural 180° end.
struct MovementTurnProfile final {
    double minAngle{}, maxAngle{}, minSpeed{}, maxSpeed{}, plant{}, release{};
    std::string left, right;
    std::string gait;
    [[nodiscard]] bool Covers(double angle, double speed) const noexcept {
        return angle >= minAngle && (angle < maxAngle || (maxAngle == 180.0 && angle <= maxAngle)) &&
            speed >= minSpeed && speed < maxSpeed;
    }
    [[nodiscard]] bool Overlaps(const MovementTurnProfile& b) const noexcept {
        return std::max(minAngle,b.minAngle) < std::min(maxAngle,b.maxAngle) &&
            std::max(minSpeed,b.minSpeed) < std::min(maxSpeed,b.maxSpeed);
    }
    [[nodiscard]] bool HasClip(std::string_view id) const noexcept { return id == left || id == right; }
};

inline bool AppendTurnProfiles(std::string_view text, std::string_view gait, std::vector<MovementTurnProfile>& out) {
    if (text.size() > 512) return false;
    if (StopDistanceProfile::Trim(text).empty()) return true;
    for (;;) {
        if (out.size() >= 24) return false;
        const auto end = text.find('|');
        auto row = StopDistanceProfile::Trim(text.substr(0,end));
        std::array<std::string_view,8> column;
        for (std::size_t i=0;i<column.size();++i) {
            const auto split = row.find(';');
            if ((split == std::string_view::npos) != (i == column.size()-1)) return false;
            column[i] = StopDistanceProfile::Trim(row.substr(0,split));
            if (column[i].empty()) return false;
            if (split != std::string_view::npos) row.remove_prefix(split+1);
        }
        MovementTurnProfile profile;
        if (!StopDistanceProfile::Read(column[0],profile.minAngle) ||
            !StopDistanceProfile::Read(column[1],profile.maxAngle) ||
            !StopDistanceProfile::Read(column[2],profile.minSpeed) ||
            !StopDistanceProfile::Read(column[3],profile.maxSpeed) ||
            !StopDistanceProfile::Read(column[6],profile.plant) ||
            !StopDistanceProfile::Read(column[7],profile.release)) return false;
        if (profile.minAngle <= 0 || profile.maxAngle > 180 || profile.minAngle >= profile.maxAngle ||
            profile.minSpeed <= 0 || profile.minSpeed >= profile.maxSpeed || profile.maxSpeed > 100 ||
            profile.release < .05 || profile.release > 5 ||
            profile.plant >= profile.release || (profile.plant > 0 && profile.minAngle < 90)) return false;
        profile.left = column[4];
        profile.right = column[5];
        profile.gait = gait;
        if (std::ranges::any_of(out,[&](const auto& existing) { return existing.Overlaps(profile); })) return false;
        out.push_back(std::move(profile));
        if (end == std::string_view::npos) return true;
        text.remove_prefix(end+1);
    }
}

[[nodiscard]] inline double TurnSignedAngle(double x,double z,double toX,double toZ) noexcept {
    return std::atan2(z*toX-x*toZ,x*toX+z*toZ)*(180.0/std::numbers::pi);
}
[[nodiscard]] inline bool TurnUsesRight(double signedAngle,double seam,bool preferRight) noexcept {
    return std::abs(signedAngle) >= 180.0-seam ? preferRight : signedAngle > 0;
}

} // namespace AE::PoseDrive
