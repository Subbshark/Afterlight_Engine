// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "animation_trajectory_link.h"

#include <algorithm>

namespace AE::Scene {
bool IsAnimationTrajectorySource(const AnimationGraphNode& node) noexcept {
    return node.kind==AnimationGraphNodeKind::External && node.externalType==kAnimationTrajectorySourceType;
}
bool IsAnimationTrajectoryConsumer(const AnimationGraphNode& node) noexcept {
    return node.kind==AnimationGraphNodeKind::External && node.externalType==kAnimationTrajectoryConsumerType;
}
bool HasAnimationTrajectoryWire(const AnimationGraphNode& node) noexcept {
    return IsAnimationTrajectoryConsumer(node) && node.inputs.size()==1U && node.inputs.front()!=0U;
}
bool IsAnimationTrajectorySetting(std::string_view name) noexcept {
    return name=="trajectory" || name=="predict.velocity" || name=="predict.halflife" || name=="trajectory.swing";
}
bool UsesControllerMotion(std::span<const AnimationGraphNode> nodes) noexcept {
    for (const auto& node : nodes) {
        if (node.kind != AnimationGraphNodeKind::External) continue;
        if (node.externalType == "posedrive.pose_search") {
            for (const auto& field : node.externalParameters)
                if (field.name == "movement.input" && field.text == "Auto (Player Controller)") return true;
        }
        if (!IsAnimationTrajectoryConsumer(node)) continue;
        const auto* source = &node;
        if (HasAnimationTrajectoryWire(node)) {
            const auto it = std::ranges::find(nodes, node.inputs.front(), &AnimationGraphNode::id);
            if (it == nodes.end() || !IsAnimationTrajectorySource(*it) || !it->inputs.empty()) continue;
            source = &*it;
        }
        const auto& fields = source->externalParameters;
        const auto mode = std::ranges::find(fields, "trajectory", &AnimationExternalParameter::name);
        if (mode == fields.end() || mode->text.empty() || mode->text == "Player Controller") return true;
    }
    return false;
}

std::optional<AnimationGraphNode> ResolveAnimationTrajectoryWire(const AnimationGraphNode& consumer,
    std::span<const AnimationGraphNode> nodes) {
    if (!HasAnimationTrajectoryWire(consumer)) return {};
    const auto input=std::ranges::find(nodes,consumer.inputs.front(),&AnimationGraphNode::id);
    if (input==nodes.end() || !IsAnimationTrajectorySource(*input) || !input->inputs.empty()) return {};
    AnimationGraphNode resolved=consumer;
    resolved.inputs.clear();
    std::erase_if(resolved.externalParameters,[](const auto& p){return IsAnimationTrajectorySetting(p.name);});
    for (const auto& field:input->externalParameters)
        if (IsAnimationTrajectorySetting(field.name)) resolved.externalParameters.push_back(field);
    return resolved;
}
} // namespace AE::Scene
