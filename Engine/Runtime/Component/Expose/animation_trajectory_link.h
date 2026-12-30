// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <optional>
#include <span>
#include <string_view>
#include "animation_graph_component.h"

namespace AE::Scene {
inline constexpr std::string_view kAnimationTrajectorySourceType="posedrive.trajectory";
inline constexpr std::string_view kAnimationTrajectoryConsumerType="posedrive.motion_matching";
[[nodiscard]] bool IsAnimationTrajectorySource(const AnimationGraphNode& node) noexcept;
[[nodiscard]] bool IsAnimationTrajectoryConsumer(const AnimationGraphNode& node) noexcept;
[[nodiscard]] bool HasAnimationTrajectoryWire(const AnimationGraphNode& node) noexcept;
[[nodiscard]] bool IsAnimationTrajectorySetting(std::string_view name) noexcept;
[[nodiscard]] bool UsesControllerMotion(std::span<const AnimationGraphNode> nodes) noexcept;
// Null means no valid link. No simulation or evaluation of the source occurs here.
[[nodiscard]] std::optional<AnimationGraphNode> ResolveAnimationTrajectoryWire(
    const AnimationGraphNode& consumer,std::span<const AnimationGraphNode> nodes);
} // namespace AE::Scene
