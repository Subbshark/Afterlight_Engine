// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>
#include "entity.h"
#include "quaternion.h"

namespace AE::Scene {

/// Purely visual local skeletal rotation smoothing. No translation, scale, root motion or target
/// direction is changed. Both graph modifiers and routed character animation use this primitive.
inline bool SmoothAnimationRotation(const Math::Quaternion& sampled, Math::Quaternion& history,
    float delta, float strength, float halfLife, float maxDegrees, Math::Quaternion& output) noexcept {
    Math::Quaternion incoming{};
    output = sampled;
    if (!Math::TryNormalize(sampled, incoming)) return false;
    if (!std::isfinite(delta) || delta <= 0.F || delta > .25F ||
        !std::isfinite(strength) || strength <= 0.F ||
        !std::isfinite(halfLife) || halfLife <= 0.F ||
        !std::isfinite(maxDegrees) || maxDegrees <= 0.F) {
        history = incoming;
        return true;
    }
    Math::Quaternion filtered{};
    const float step = 1.F - std::exp(-std::log(2.F) * delta / halfLife);
    if (!Math::TrySlerp(history, incoming, step, filtered)) {
        history = incoming;
        return true;
    }
    const float dot = std::clamp(std::abs(incoming.x*filtered.x + incoming.y*filtered.y +
        incoming.z*filtered.z + incoming.w*filtered.w), 0.F, 1.F);
    const float angle = 2.F * std::acos(dot);
    if (angle > std::numbers::pi_v<float> * .5F) {
        history = incoming;
        return true;
    }
    history = filtered;
    const float limit = std::clamp(maxDegrees, 0.F, 90.F) * std::numbers::pi_v<float> / 180.F;
    const float blend = std::min(std::clamp(strength, 0.F, 1.F), angle > 1e-5F ? limit / angle : 1.F);
    return Math::TrySlerp(incoming, filtered, blend, output);
}

/// Compose the animated parent rotation relative to the skeleton itself. This deliberately
/// ignores object/world orientation and never reads an external target.
template<class Bones, class Poses>
[[nodiscard]] inline bool AnimationParentRotation(const Bones& bones, const Poses& pose,
    std::size_t index, Math::Quaternion& out) noexcept {
    out = {};
    if (index >= bones.size() || pose.size() != bones.size()) return false;
    auto parent = bones[index].parentIndex;
    for (std::size_t depth=0;parent>=0 && depth<bones.size();++depth) {
        const auto i=static_cast<std::size_t>(parent);
        if (i>=bones.size()) return false;
        out=Math::Multiply(pose[i].rotation,out);
        parent=bones[i].parentIndex;
    }
    Math::Quaternion normalized{};
    if(parent>=0 || !Math::TryNormalize(out,normalized))return false;
    out=normalized;return true;
}

struct SocketPoseSmoothingConfig final {
    bool enabled = false;
    float strength = .65F;
    float halfLife = .12F;
    float maxDegrees = 20.F;
    std::string_view root;
    bool componentSpace = false;
};
inline bool IsSocketPoseSmoothingConfigValid(SocketPoseSmoothingConfig value) noexcept {
    return std::isfinite(value.strength) && value.strength >= 0.F && value.strength <= 1.F &&
        std::isfinite(value.halfLife) && value.halfLife >= 0.F && value.halfLife <= 2.F &&
        std::isfinite(value.maxDegrees) && value.maxDegrees >= 0.F && value.maxDegrees <= 90.F;
}

struct SocketPoseSmoothingBone final {
    std::uint32_t index{};
    std::string name;
    Math::Quaternion restRotation{};
    Math::Quaternion filtered{};
    bool seen = false;
    [[nodiscard]] bool operator==(const SocketPoseSmoothingBone&) const = default;
};
struct SocketPoseSmoothingHistory final {
    Entity holder = kInvalidEntity;
    Entity source = kInvalidEntity;
    std::string root;
    std::string skeletonAsset;
    std::size_t skeletonSize = 0;
    bool componentSpace = false;
    std::vector<SocketPoseSmoothingBone> bones;
    [[nodiscard]] bool operator==(const SocketPoseSmoothingHistory&) const = default;
};

} // namespace AE::Scene
