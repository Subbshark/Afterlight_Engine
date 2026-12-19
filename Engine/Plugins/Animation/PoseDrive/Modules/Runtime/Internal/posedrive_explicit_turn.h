// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace AE::PoseDrive::ExplicitTurn {

namespace TurnFields {

[[nodiscard]] inline std::string_view Trim(std::string_view text) noexcept {
    constexpr std::string_view white = " \t\r\n";
    const auto first = text.find_first_not_of(white);
    return first == std::string_view::npos ? std::string_view{}
        : text.substr(first,text.find_last_not_of(white)-first+1);
}

[[nodiscard]] inline bool Read(std::string_view text,double& out) noexcept {
    text = Trim(text);
    if (text.empty()) return false;
    const char* end = text.data()+text.size();
    const auto result = std::from_chars(text.data(),end,out);
    return result.ec == std::errc{} && result.ptr == end && std::isfinite(out) && out >= 0.0;
}

} // namespace TurnFields

struct MovementTurnInputs final {
    std::string current, desired, grounded;
    double rearm{}, rearSeam{}, maxRate{};
    bool preferRight{};

    [[nodiscard]] static std::optional<MovementTurnInputs> Parse(std::string_view text) {
        if (text.size() > 512U) return std::nullopt;
        std::array<std::string_view,7> fields;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            const auto split = text.find(';');
            if ((split == std::string_view::npos) != (i == fields.size()-1U)) return std::nullopt;
            fields[i] = TurnFields::Trim(text.substr(0,split));
            if (fields[i].empty()) return std::nullopt;
            if (split != std::string_view::npos) text.remove_prefix(split+1);
        }
        MovementTurnInputs result;
        result.current=fields[0]; result.desired=fields[1]; result.grounded=fields[2];
        result.preferRight=fields[5]=="Right";
        if (result.current == result.desired || (fields[5] != "Left" && fields[5] != "Right") ||
            !TurnFields::Read(fields[3],result.rearm) || result.rearm > 90.0 ||
            !TurnFields::Read(fields[4],result.rearSeam) || result.rearSeam > 30.0 ||
            !TurnFields::Read(fields[6],result.maxRate) || result.maxRate < .01 || result.maxRate > 16.0)
            return std::nullopt;
        return result;
    }
};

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
    if (TurnFields::Trim(text).empty()) return true;
    for (;;) {
        if (out.size() >= 24) return false;
        const auto end = text.find('|');
        auto row = TurnFields::Trim(text.substr(0,end));
        std::array<std::string_view,8> column;
        for (std::size_t i=0;i<column.size();++i) {
            const auto split = row.find(';');
            if ((split == std::string_view::npos) != (i == column.size()-1)) return false;
            column[i] = TurnFields::Trim(row.substr(0,split));
            if (column[i].empty()) return false;
            if (split != std::string_view::npos) row.remove_prefix(split+1);
        }
        MovementTurnProfile profile;
        if (!TurnFields::Read(column[0],profile.minAngle) ||
            !TurnFields::Read(column[1],profile.maxAngle) ||
            !TurnFields::Read(column[2],profile.minSpeed) ||
            !TurnFields::Read(column[3],profile.maxSpeed) ||
            !TurnFields::Read(column[6],profile.plant) ||
            !TurnFields::Read(column[7],profile.release)) return false;
        if (profile.minAngle <= 0 || profile.maxAngle > 180 || profile.minAngle >= profile.maxAngle ||
            profile.minSpeed <= 0 || profile.minSpeed >= profile.maxSpeed || profile.maxSpeed > 100 ||
            profile.release < .05 || profile.release > 5 ||
            profile.plant >= profile.release || (profile.plant > 0 && profile.minAngle < 90)) return false;
        profile.left = column[4];
        profile.right = column[5];
        profile.gait = gait;
        if (profile.left == profile.right) return false;
        if (std::ranges::any_of(out,[&](const auto& existing) { return existing.Overlaps(profile); })) return false;
        out.push_back(std::move(profile));
        if (end == std::string_view::npos) return true;
        text.remove_prefix(end+1);
    }
}

// The same serialized field supports either one legacy pivot or these profile rows.
inline bool ParseMovementTurnSetup(std::string_view text,std::optional<MovementTurnInputs>& inputs,
    std::vector<MovementTurnProfile>& profiles) {
    if (text.size() > 4096U) return false;
    const auto first = text.find('|');
    if (first == std::string_view::npos) return false;
    const auto setup = MovementTurnInputs::Parse(text.substr(0,first));
    if (!setup) return false;
    std::vector<MovementTurnProfile> rows;
    text.remove_prefix(first+1);
    for (;;) {
        const auto end = text.find('|');
        auto row = text.substr(0,end);
        const auto semicolon = row.find(';');
        if (semicolon == std::string_view::npos) return false;
        const auto gait = TurnFields::Trim(row.substr(0,semicolon));
        if (gait != "Walk" && gait != "Run" && gait != "Sprint") return false;
        row.remove_prefix(semicolon+1);
        if (TurnFields::Trim(row).empty() || !AppendTurnProfiles(row,gait,rows)) return false;
        if (end == std::string_view::npos) break;
        text.remove_prefix(end+1);
    }
    inputs = setup;
    profiles = std::move(rows);
    return true;
}

[[nodiscard]] inline double TurnSignedAngle(double x,double z,double toX,double toZ) noexcept {
    return std::atan2(z*toX-x*toZ,x*toX+z*toZ)*(180.0/std::numbers::pi);
}
[[nodiscard]] inline bool TurnUsesRight(double signedAngle,double seam,bool preferRight) noexcept {
    return std::abs(signedAngle) >= 180.0-seam ? preferRight : signedAngle > 0;
}

} // namespace AE::PoseDrive
