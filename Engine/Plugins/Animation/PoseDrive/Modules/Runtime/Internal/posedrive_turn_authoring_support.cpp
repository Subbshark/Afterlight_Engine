// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "posedrive_turn_authoring_support.h"

#include "posedrive_movement_turn.h"

namespace AE::PoseDrive {

bool ValidateAuthoredTurnTravel(const std::string_view text) {
    return StartDistanceProfile::Parse(text).has_value();
}

std::string CombineAuthoredTurnRow(std::string_view original, const std::string& row,
    bool replace, std::string& merged) {
    std::vector<MovementTurnProfile> next;
    if (!AppendTurnProfiles(row,"",next) || next.size()!=1) return "The generated turn row is invalid.";
    const auto& n=next.front();
    merged.clear();
    while (!StopDistanceProfile::Trim(original).empty()) {
        const auto sep=original.find('|');
        const auto oldText=StopDistanceProfile::Trim(original.substr(0,sep));
        std::vector<MovementTurnProfile> old;
        if (!AppendTurnProfiles(oldText,"",old) || old.size()!=1) return "Existing turn profiles are invalid; nothing was changed.";
        const auto& o=old.front();
        if (o.Overlaps(n)) {
            if (!replace || o.minAngle!=n.minAngle || o.maxAngle!=n.maxAngle ||
                o.minSpeed!=n.minSpeed || o.maxSpeed!=n.maxSpeed)
                return "The angle/speed window overlaps an existing profile. Nothing was changed.";
        } else {
            if (!merged.empty()) merged+='|';
            merged+=oldText;
        }
        if (sep==std::string_view::npos) break;
        original.remove_prefix(sep+1);
    }
    if (!merged.empty()) merged+='|';
    merged+=row;
    if (merged.size()>512) return "This gait would exceed 512 characters. Shorten the curves or remove an unused profile.";
    next.clear();
    if (!AppendTurnProfiles(merged,"",next)) return "Profiles cannot be combined.";
    return {};
}

} // namespace AE::PoseDrive
