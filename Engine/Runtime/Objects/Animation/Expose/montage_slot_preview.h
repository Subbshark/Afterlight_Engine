// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "motion_montage.h"

#include <algorithm>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace AE::Scene {

enum class MontageSlotRoute { Missing, Disconnected, Connected };

[[nodiscard]] inline bool IsMatchingMontageSlot(const AnimationGraphNode& node, std::string_view name) {
    return node.kind == AnimationGraphNodeKind::Slot &&
        (node.parameter.empty() ? std::string_view{"DefaultSlot"} : std::string_view{node.parameter}) == name;
}

/// A wired route is only a potential route: a state machine or switch may not evaluate it this step.
/// Follow Use Pose by name, just like the evaluator, as well as explicit input wires.
[[nodiscard]] inline MontageSlotRoute InspectMontageSlot(const AnimationGraphComponent& graph,
                                                         std::string_view slot) {
    if (std::none_of(graph.nodes.begin(), graph.nodes.end(),
                     [slot](const AnimationGraphNode& node) { return IsMatchingMontageSlot(node, slot); })) {
        return MontageSlotRoute::Missing;
    }
    std::unordered_map<std::uint32_t, const AnimationGraphNode*> nodes;
    std::unordered_map<std::string_view, const AnimationGraphNode*> saved;
    const AnimationGraphNode* output = nullptr;
    for (const auto& node : graph.nodes) {
        nodes.try_emplace(node.id, &node);
        if (node.kind == AnimationGraphNodeKind::SavePose) saved.try_emplace(node.poseName, &node);
        if (!output && node.kind == AnimationGraphNodeKind::Output) output = &node;
    }
    std::unordered_set<std::uint32_t> seen;
    std::vector<const AnimationGraphNode*> queue;
    if (output) queue.push_back(output);
    while (!queue.empty()) {
        const auto* node = queue.back();
        queue.pop_back();
        if (!seen.insert(node->id).second) continue;
        if (IsMatchingMontageSlot(*node, slot)) return MontageSlotRoute::Connected;
        if (node->kind == AnimationGraphNodeKind::UsePose) {
            if (const auto it = saved.find(node->poseName); it != saved.end()) queue.push_back(it->second);
        }
        for (const auto input : node->inputs) {
            if (input != 0U) {
                if (const auto it = nodes.find(input); it != nodes.end()) queue.push_back(it->second);
            }
        }
    }
    return MontageSlotRoute::Disconnected;
}

struct MontageSlotPreviewResult {
    MontageSlotRoute route = MontageSlotRoute::Missing;
    bool montagePoseReady = false;
    bool slotEvaluated = false;
};

/// Runs the real skeletal graph evaluator on the isolated editor graph, without a live game owner.
/// If a matching Slot exists, never paint directly over the skeleton: that would hide a bad wire or
/// inactive state. With no matching Slot, mirror the game's whole-body fallback over the base pose.
[[nodiscard]] inline MontageSlotPreviewResult StepMontageSlotPreview(
    AnimationGraphComponent& graph, const AnimationDriverComponent& driver,
    Skeleton3DComponent& skeleton, const Asset::MotionMontageAsset& montage, double time,
    float deltaSeconds, const AnimationClipResolver& clips) {
    const auto route = InspectMontageSlot(graph, montage.slot);
    const auto bones = PoseMontage(montage, time, clips, skeleton);
    graph.slotPoses.clear();
    if (route != MontageSlotRoute::Missing && !bones.empty()) {
        AnimationGraphSlotPose input;
        input.slot = montage.slot;
        input.weight = 1.0F; // The author's preview uses a fixed weight, not gameplay blend timing.
        input.bones.reserve(bones.size());
        for (const auto& bone : bones) {
            input.bones.push_back(AnimationGraphSlotBone{bone.position, bone.rotation, bone.scale});
        }
        graph.slotPoses.push_back(std::move(input));
    }
    skeleton.pose.clear();
    static_cast<void>(StepSkeletalAnimationGraph(graph, clips, deltaSeconds * driver.speedScale, skeleton, driver));
    const bool evaluated = graph.slotUsed;
    graph.slotPoses.clear();
    if (route == MontageSlotRoute::Missing && !bones.empty()) {
        static_cast<void>(BlendBonePoses(skeleton, bones, 1.0F));
    }
    return {route, !bones.empty(), evaluated};
}

} // namespace AE::Scene
