// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "animation_graph_component.h"
#include "quaternion.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

namespace AE::Editor {

/// Store a world-axis drag in the anchor's frame captured at press. Keep the exact
/// authored values at zero so returning to the press point is not a new rotation.
[[nodiscard]] inline std::optional<Math::Quaternion> ApplyWorldRotationToRigTarget(
    const Math::Quaternion& frame, const Math::Quaternion& base, int axis, float radians) noexcept {
    constexpr std::array<Math::Vector3, 3> worldAxes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    Math::Quaternion unitFrame, unitBase, worldDelta, result;
    if (axis < 0 || static_cast<std::size_t>(axis) >= worldAxes.size() ||
        !Math::TryNormalize(frame, unitFrame) || !Math::TryNormalize(base, unitBase) ||
        !Math::TryMakeAxisAngle(worldAxes[static_cast<std::size_t>(axis)], radians, worldDelta)) {
        return std::nullopt;
    }
    if (radians == 0.F) return base;
    const auto localDelta = Math::Multiply(Math::Conjugate(unitFrame), Math::Multiply(worldDelta, unitFrame));
    if (!Math::TryNormalize(Math::Multiply(localDelta, unitBase), result)) return std::nullopt;
    return result;
}

inline void WriteRigRotationSettings(Scene::AnimationGraphNode& node, const std::array<std::string, 4>& keys,
                                     const Math::Quaternion& rotation) {
    const std::array values{rotation.x, rotation.y, rotation.z, rotation.w};
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const auto found = std::ranges::find(node.externalParameters, keys[i], &Scene::AnimationExternalParameter::name);
        Scene::AnimationExternalParameter value{keys[i], Scene::AnimationExternalValueKind::Float, values[i], {}};
        if (found == node.externalParameters.end()) node.externalParameters.push_back(std::move(value));
        else *found = std::move(value);
    }
}

} // namespace AE::Editor
