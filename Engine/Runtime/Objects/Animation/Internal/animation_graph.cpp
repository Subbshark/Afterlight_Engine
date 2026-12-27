// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "animation_graph.h"
#include "adaptive_body_pose.h"
#include "animation_trajectory_link.h"
#include "animation_external_node.h"

#include "conformed_playback.h"
#include "state_machine_alias.h"
#include "state_machine_conduit.h"
#include "state_machine_events.h"
#include "state_machine_transition_rule.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <iterator>
#include <string_view>
#include <cmath>
#include <optional>
#include <numbers>
#include <unordered_map>
#include <utility>

#include "time_pose_contract.h"
#include "animation_clip_asset.h"
#include "transform_component.h"
#include "i_entity_manager.h"
#include "abstract_animation_objects_3d.h"
#include "quaternion.h"
#include "retarget_names.h"
#include "animation_sequencer.h"
#include "object_3d.h"
#include "skeleton_3d.h"
#include "two_bone_ik_3d.h"

namespace AE::Scene {
namespace {

using Kind = AnimationGraphNodeKind;
using Pose = Core::TransformPose;
/// One pose per channel: every bone of the skeleton, or the one object transform.
using Channels = std::vector<Pose>;

/// What a node hands its parent: a pose when it has one (a clip may still be loading); whether its
/// animation reached its end this step (what AtEnd transitions and one-shots wait for); the root
/// bone's ground travel this step; and where its leading clip is, 0..1, for syncing.
struct Result final {
    std::optional<Channels> pose;
    bool atEnd = false;
    Math::Vector3 rootMotion{};
    std::optional<float> phase;
    AnimationGraphRootWarp warp;
    AnimationFootWeights contacts{};
    std::optional<AnimationLookTarget> lookTarget{};
    std::vector<AnimationSocketTrack> socketTracks;
};

// Markers describe intervals, not impulses. Sampling the interval at the actual
// clip time also works at startup, across wraps and below the event firing weight.
[[nodiscard]] float ContactAt(const Asset::AnimationClipAsset& clip, double time, bool loop,
                              std::string_view plant, std::string_view release) noexcept {
    int first = -1, last = -1, at = -1;
    double previous = -1;
    for (const auto& event : clip.events) {
        const int down = event.eventId == plant ? 1 : event.eventId == release ? 0 : -1;
        if (down < 0) continue;
        if (down == last || !std::isfinite(event.timeSeconds) || event.timeSeconds < 0 ||
            event.timeSeconds <= previous || event.timeSeconds > clip.durationSeconds) return -1.F;
        if (first < 0) first = down;
        previous = event.timeSeconds;
        last = down;
        if (event.timeSeconds <= time) at = down;
    }
    if (first == last || (!loop && first != 1)) return -1.F;
    return static_cast<float>(at >= 0 ? at : loop ? last : 0);
}

[[nodiscard]] Math::Vector3 Lerp(const Math::Vector3& from, const Math::Vector3& to, const float alpha) noexcept {
    return from + (to - from) * alpha;
}

[[nodiscard]] Math::Quaternion Slerp(const Math::Quaternion& from, const Math::Quaternion& to,
                                           const float alpha) noexcept {
    Math::Quaternion result = to;
    if (!Math::TrySlerp(from, to, alpha, result)) {
        result = alpha < 0.5F ? from : to;
    }
    return result;
}

[[nodiscard]] Math::Quaternion InverseOrIdentity(const Math::Quaternion& value) noexcept {
    Math::Quaternion inverse{};
    return Math::TryInverse(value, inverse) ? inverse : Math::Quaternion{};
}

[[nodiscard]] Pose MixPose(const Pose& from, const Pose& to, const float alpha) noexcept {
    return Pose{Lerp(from.position, to.position, alpha), Slerp(from.rotation, to.rotation, alpha),
                   Lerp(from.scale, to.scale, alpha)};
}

[[nodiscard]] const Asset::AnimationAssetBoneTrack* FindTrackForBone(
    const std::unordered_map<std::string_view, const Asset::AnimationAssetBoneTrack*>& tracks,
    const std::string_view boneName) noexcept {
    if (const auto found = tracks.find(boneName); found != tracks.end()) {
        return found->second;
    }
    std::string_view boneClean = boneName;
    if (const auto pos = boneClean.find_last_of(":|"); pos != std::string_view::npos) {
        boneClean = boneClean.substr(pos + 1U);
    }
    for (const auto& [trackBoneName, trackPtr] : tracks) {
        std::string_view trackClean = trackBoneName;
        if (const auto pos = trackClean.find_last_of(":|"); pos != std::string_view::npos) {
            trackClean = trackClean.substr(pos + 1U);
        }
        if (trackClean.size() == boneClean.size() &&
            std::equal(trackClean.begin(), trackClean.end(), boneClean.begin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) ==
                       std::tolower(static_cast<unsigned char>(b));
            })) {
            return trackPtr;
        }
    }
    return nullptr;
}

/// Mix sparse ownership as well as pose. An absent bone reduces coverage, not the
/// weight of a rest-pose sample that was never authored.
[[nodiscard]] std::vector<AnimationSocketTrack> MixSocketTracks(
    const std::vector<AnimationSocketTrack>& from, const std::vector<AnimationSocketTrack>& to,
    const float alpha) {
    std::vector<AnimationSocketTrack> out;
    out.reserve(from.size() + to.size());
    std::size_t i = 0, j = 0;
    while (i < from.size() || j < to.size()) {
        if (j == to.size() || (i < from.size() && from[i].bone < to[j].bone)) {
            auto track = from[i++];
            track.weight *= 1.0F - alpha;
            if (track.weight > 0.0F) out.push_back(std::move(track));
        } else if (i == from.size() || to[j].bone < from[i].bone) {
            auto track = to[j++];
            track.weight *= alpha;
            if (track.weight > 0.0F) out.push_back(std::move(track));
        } else {
            const auto& a = from[i++];
            const auto& b = to[j++];
            const float aw = a.weight * (1.0F - alpha), bw = b.weight * alpha;
            if (aw + bw <= 0.0F) continue;
            const auto value = MixPose({a.pose.position, a.pose.rotation, a.pose.scale},
                                       {b.pose.position, b.pose.rotation, b.pose.scale}, bw / (aw + bw));
            out.push_back({a.bone, {value.position, value.rotation, value.scale}, aw + bw});
        }
    }
    return out;
}

/// A layer never takes ownership of a base track it has not actually keyed.
[[nodiscard]] std::vector<AnimationSocketTrack> OverlaySocketTracks(
    const std::vector<AnimationSocketTrack>& base, const std::vector<AnimationSocketTrack>& layer,
    const float amount) {
    auto mixed = MixSocketTracks(base, layer, amount);
    for (const auto& original : base) {
        if (std::ranges::find(layer, original.bone, &AnimationSocketTrack::bone) != layer.end()) continue;
        auto current = std::lower_bound(mixed.begin(), mixed.end(), original.bone,
            [](const AnimationSocketTrack& track, const std::string& name) { return track.bone < name; });
        if (current != mixed.end() && current->bone == original.bone) *current = original;
        else mixed.insert(current, original);
    }
    return mixed;
}

/// Mixes two results channel by channel; a side without a pose leaves the other as it is.
[[nodiscard]] Result Mix(const Result& from, const Result& to, const float weight) {
    const float alpha = std::clamp(weight, 0.0F, 1.0F);
    Result mixed;
    mixed.atEnd = alpha < 0.5F ? from.atEnd : to.atEnd;
    mixed.phase = alpha < 0.5F ? (from.phase ? from.phase : to.phase) : (to.phase ? to.phase : from.phase);
    if (!from.pose.has_value()) {
        mixed.socketTracks = to.socketTracks;
        mixed.contacts = to.contacts;
        mixed.pose = to.pose;
        mixed.rootMotion = to.rootMotion;
        return mixed;
    }
    if (!to.pose.has_value() || to.pose->size() != from.pose->size()) {
        mixed.socketTracks = from.socketTracks;
        mixed.contacts = from.contacts;
        mixed.pose = from.pose;
        mixed.rootMotion = from.rootMotion;
        return mixed;
    }
    Channels channels(from.pose->size());
    for (std::size_t index = 0U; index < channels.size(); ++index) {
        channels[index] = MixPose((*from.pose)[index], (*to.pose)[index], alpha);
    }
    const auto contact = [alpha](float a, float b) {
        if (alpha <= 0.F) return a;
        if (alpha >= 1.F) return b;
        return a < 0.F || b < 0.F ? -1.F : a + (b - a) * alpha;
    };
    mixed.contacts = {contact(from.contacts.left, to.contacts.left),
                      contact(from.contacts.right, to.contacts.right)};
    mixed.socketTracks = MixSocketTracks(from.socketTracks, to.socketTracks, alpha);
    mixed.pose = std::move(channels);
    mixed.rootMotion = Lerp(from.rootMotion, to.rootMotion, alpha);
    return mixed;
}

/// Mixes many results by weights that need not add up to one: each joins the running mix in
/// proportion to its share so far, so the outcome is the weighted average.
[[nodiscard]] Result MixMany(const std::vector<Result>& results, const std::vector<float>& weights) {
    Result mixed;
    float total = 0.0F;
    float heaviest = -1.0F;
    for (std::size_t index = 0U; index < results.size(); ++index) {
        const float weight = weights[index];
        if (weight <= 0.0F || !results[index].pose.has_value()) {
            continue;
        }
        total += weight;
        mixed = mixed.pose.has_value() ? Mix(mixed, results[index], weight / total) : results[index];
        if (weight > heaviest) {
            heaviest = weight;
            mixed.atEnd = results[index].atEnd;
            mixed.phase = results[index].phase;
        }
    }
    return mixed;
}

class Evaluator final {
public:
    /// `skeleton` null: the graph animates one object, its clips' own object track.
    Evaluator(AnimationGraphComponent& tree, const AnimationClipResolver& clips,
                 const Skeleton3DComponent* const skeleton, const AnimationDriverComponent& mixer, const Entity liveOwner,
                 const AnimationSceneGripTargetResolver* resolvePrimitive, const AnimationGroundFrame* ground,
                 const bool previewRestPose, const CharacterAnimationMotion* motion, const Math::Quaternion* rigRotation)
        : m_tree(tree), m_clips(clips), m_skeleton(skeleton), m_mixer(mixer), m_liveOwner(liveOwner),
          m_resolvePrimitive(resolvePrimitive), m_ground(ground), m_previewRestPose(previewRestPose), m_controllerMotion(motion),
          m_rigWorldRotation(rigRotation), m_visiting(tree.nodes.size(), 0U), m_resetVisited(tree.nodes.size(), 0U), m_poseCache(tree.nodes.size()) {
        for (std::size_t index = 0U; index < tree.nodes.size(); ++index) {
            m_indexById.emplace(tree.nodes[index].id, index);
        }
    }

    [[nodiscard]] std::optional<std::size_t> OutputIndex() const {
        for (std::size_t index = 0U; index < m_tree.nodes.size(); ++index) {
            if (m_tree.nodes[index].kind == Kind::Output) {
                return index;
            }
        }
        return std::nullopt;
    }

    /// `weight` is how much this node counts in the final pose; `phase`, when set, is where a
    /// syncing parent wants this node's clips to be instead of advancing on their own.
    [[nodiscard]] Result Evaluate(const std::size_t index, const float deltaSeconds, const float weight,
                                        const std::optional<float> phase) {
        if (index >= m_tree.nodes.size() || index >= m_tree.nodeStates.size() ||
            index >= m_visiting.size() || m_visiting[index] != 0U) {
            return {};
        }
        struct VisitGuard final {
            std::uint8_t& flag;
            explicit VisitGuard(std::uint8_t& f) noexcept : flag(f) { flag = 1U; }
            ~VisitGuard() { flag = 0U; }
        } guard{m_visiting[index]};

        const AnimationGraphNode& node = m_tree.nodes[index];
        AnimationGraphNodeState& state = m_tree.nodeStates[index];
        state.weight = std::clamp(weight, 0.0F, 1.0F);
        // External playback/modification is not guaranteed to carry authored track ownership.
        // Ordinary procedural modifiers retain incoming clip tracks but never invent new ones.
        if (m_collectSocket && weight > 0.0F && node.kind == Kind::External) m_socketUnsupported = true;
        switch (node.kind) {
            case Kind::SocketBinding: {
                m_collectSocket = m_skeleton != nullptr && m_liveOwner != kInvalidEntity;
                m_socketUnsupported = false;
                Result result = EvaluateInput(node, 0U, deltaSeconds, weight, phase);
                m_collectSocket = false;
                if (m_socketUnsupported) result.socketTracks.clear();
                return result;
            }
            case Kind::Output:
                return EvaluatePoseInput(node, deltaSeconds, weight, phase, m_previewRestPose);
            case Kind::TimeScale:
                return EvaluateInput(node, 0U, deltaSeconds * Read(node.parameter, node.speed), weight, phase);
            case Kind::Clip:
                return EvaluateClip(node, state, deltaSeconds, weight, phase);
            case Kind::Blend2:
                return EvaluatePair(node, deltaSeconds, weight, phase,
                                       std::clamp(Read(node.parameter, node.value), 0.0F, 1.0F));
            case Kind::BlendSpace1D:
                return EvaluateBlendSpace(node, state, deltaSeconds, weight, phase);
            case Kind::Additive:
                return EvaluateAdditive(node, deltaSeconds, weight, phase);
            case Kind::OneShot:
                return EvaluateOneShot(node, state, deltaSeconds, weight);
            case Kind::StateMachine:
                return EvaluateStateMachine(node, state, deltaSeconds, weight);
            case Kind::BlendSpace2D:
                return EvaluateBlendSpace(node, state, deltaSeconds, weight, phase);
            case Kind::Select:
                return EvaluateSelect(node, state, deltaSeconds, weight);
            case Kind::LayeredBlend:
                return EvaluateLayeredBlend(index, node, deltaSeconds, weight, phase);
            case Kind::TimeSeek:
                return EvaluateTimeSeek(node, deltaSeconds, weight, phase);
            case Kind::Slot:
                return EvaluateSlot(node, deltaSeconds, weight, phase);
            case Kind::TwoBoneIK:
                return EvaluateTwoBoneIK(node, deltaSeconds, weight, phase);
            case Kind::ModifyBone:
                return EvaluateModifyBone(node, deltaSeconds, weight, phase);
            case Kind::LookAt:
                return EvaluateLookAt(node, state, deltaSeconds, weight, phase);
            case Kind::BodyStabilizer:
                return EvaluateBodyStabilizer(node, state, deltaSeconds, weight, phase);
            case Kind::AdaptiveBodyStabilizer:
                return EvaluateAdaptiveBodyStabilizer(node, state, deltaSeconds, weight, phase);
            case Kind::BlendByBool:
                return EvaluateBlendByBool(node, state, deltaSeconds, weight, phase);
            case Kind::SavePose:
                return EvaluateSavePose(index, node, deltaSeconds, weight, phase);
            case Kind::UsePose:
                return EvaluateUsePose(node, deltaSeconds, weight, phase);
            case Kind::External:
                return EvaluateExternal(node, state, deltaSeconds, weight, phase);
        }
        return {};
    }

    /// External: the node's type picks the clip and the place in it; this plays it, and fades from the one it
    /// leaves when the type switches.
    [[nodiscard]] Result EvaluateExternal(const AnimationGraphNode& authored, AnimationGraphNodeState& state,
                                          const float deltaSeconds, const float weight, const std::optional<float> phase) {
        if (IsAnimationTrajectorySource(authored)) return {};
        const auto linked=ResolveAnimationTrajectoryWire(authored,m_tree.nodes);
        if (HasAnimationTrajectoryWire(authored) && !linked) return {};
        const auto& node=linked ? *linked : authored;
        auto& registry = AnimationExternalNodes();
        const std::uint64_t revision = registry.Revision();
        const bool edited = !state.externalConfigured || state.externalConfiguredType != node.externalType ||
            state.externalConfiguredName != node.name || state.externalConfiguredParameters != node.externalParameters ||
            state.externalConfiguredSceneTarget != node.externalSceneTarget;
        if (edited || state.externalRegistryRevision != revision) {
            const auto type = registry.Find(node.externalType);
            if (edited || type != state.externalDefinition) {
                // Retire only this instance; keep the input clip's time, events and state machine intact.
                state.external.Reset();
                state.externalClip = {};
                state.externalTimeSeconds = 0.0;
                state.externalStarted = false;
                state.externalPending.reset();
                state.externalPendingSeconds = 0.0F;
                state.externalUnavailableClip = {};
                state.externalFromClip = {};
                state.externalPlantedSettle = false;
                state.blendAtSet = false;
                state.externalFadeSeconds = 0.0F;
                state.externalFadeElapsedSeconds = 0.0F;
                ClearInertial(state);
                state.externalDefinition = type;
                state.externalConfiguredType = node.externalType;
                state.externalConfiguredName = node.name;
                state.externalConfiguredParameters = node.externalParameters;
                state.externalConfiguredSceneTarget = node.externalSceneTarget;
                state.externalConfigured = true;
                state.externalCanCreate = type &&
                    (node.inputs.size() == ((type->IsPoseModifier() || type->IsRootWarp()) ? 1U : 0U) ||
                     (IsAnimationTrajectoryConsumer(node) && node.inputs.size()==1U && node.inputs.front()==0U));
                state.rootWarpAligned = false;
            }
            state.externalRegistryRevision = revision;
        }
        // A valid type may temporarily lack the resources needed to create an instance. Keep retrying that case.
        if (state.externalCanCreate && state.external.IsEmpty()) {
            state.external = AnimationExternalInstanceHandle(state.externalDefinition->Create(node));
        }
        auto* const instance = dynamic_cast<IAnimationExternalNodeInstance*>(state.external.Get());
        if (instance == nullptr) {
            Result input = node.inputs.size() == 1U ? EvaluateInput(node, 0U, deltaSeconds, weight, phase) : Result{};
            if (state.externalDefinition && state.externalDefinition->IsRootWarp() && weight >= 0.999F && !phase) {
                input.warp = {};
                if (const auto index = IndexOf(node.id)) input.warp.nodeIndex = *index;
            }
            return input;
        }
        if (instance->IsRootWarp()) {
            const auto child = IndexOf(node.inputs[0]);
            const auto driver = IndexOf(node.id);
            const double before = child && m_tree.nodeStates[*child].started ? m_tree.nodeStates[*child].timeSeconds
                : child ? std::max(0.F, m_tree.nodes[*child].startSeconds) : 0;
            Result result = EvaluateInput(node, 0U, deltaSeconds, weight, phase);
            if (!driver || weight < 0.999F || phase) return result;
            result.warp = {};
            result.warp.nodeIndex = *driver;
            result.warp.marker = node.externalSceneTarget;
            const auto window = instance->RootWarpWindow();
            if (!child || !window || !m_skeleton || !result.pose ||
                m_mixer.rootMotion != AnimationRootMotionMode::ApplyToTarget || !m_mixer.animatePosition ||
                !std::isfinite(m_skeleton->ragdollWeight) || m_skeleton->ragdollWeight > 0 ||
                node.externalSceneTarget == kInvalidEntity) return result;
            const auto& clipNode = m_tree.nodes[*child];
            const auto* clip = m_clips && clipNode.kind == Kind::Clip && !clipNode.loop &&
                Read(clipNode.parameter, clipNode.speed) > 0 ? m_clips(clipNode.clip) : nullptr;
            if (!clip || window->endSeconds > clip->durationSeconds) return result;
            const auto root = ResolveRootMotionBone(*m_skeleton,*clip,m_mixer.rootMotionBone);
            if (!root) return result;
            const auto& rootName = m_skeleton->bones[*root].name;
            const auto* track = FindTrackForBone(TracksOf(*clip),rootName);
            if (!track) return result;
            const auto conformed = PlanConformedPlaybackFor(*clip,*m_skeleton);
            const auto at = [&](double time) {
                const auto p = conformed.Position(rootName,SampleAnimationTrack(track->samples,time).position,{});
                return Math::Vector2{p.x,p.z};
            };
            auto& warp = result.warp;
            warp.clip = clipNode.clip;
            warp.before = before;
            warp.now = m_tree.nodeStates[*child].timeSeconds;
            warp.end = window->endSeconds;
            warp.rawBefore = at(before);
            warp.rawNow = at(warp.now);
            warp.rawEnd = at(warp.end);
            warp.markerOffset = window->markerOffset;
            warp.markerYawOffset = window->markerYawOffset;
            warp.valid = true;
            return result;
        }
        const auto primitive = instance->IsPoseModifier() && node.externalSceneTarget != kInvalidEntity &&
            m_resolvePrimitive && *m_resolvePrimitive
            ? (*m_resolvePrimitive)(node.externalSceneTarget,state.externalDefinition && state.externalDefinition->PrefersMeshSurface(node))
            : std::nullopt;
        AnimationExternalContext context{node, m_tree.parameters, deltaSeconds, state.externalClip,
                                               state.externalTimeSeconds, state.externalStarted, m_liveOwner, primitive};
        if (instance->IsPoseModifier()) {
            Result input = EvaluatePoseInput(node, deltaSeconds, weight, phase,
                                             state.externalDefinition->AcceptsRestPose());
            // Read only a direct Look At pose wire. Do not inherit a hidden target from
            // another branch of a blend, a cached pose, or a different rig/node instance.
            if (!node.inputs.empty()) {
                const auto child = IndexOf(node.inputs[0]);
                if (child && m_tree.nodes[*child].kind == Kind::LookAt)
                    context.lookTarget = input.lookTarget.value_or(AnimationLookTarget{});
            }
            if (m_ground && m_skeleton && deltaSeconds > 0.F && weight >= .999F && !m_skeleton->ragdollWeight &&
                input.warp.nodeIndex >= m_tree.nodeStates.size() && state.externalDefinition->WantsFootContact() &&
                std::ranges::any_of(m_tree.nodes, [&](const AnimationGraphNode& output) {
                    return output.kind == Kind::Output && output.inputs.size() == 1U && output.inputs[0] == node.id;
                })) {
                context.ground = m_ground;
                context.contacts = input.contacts;
            }
            // An opted-in modifier waits for an observed arrival, not just clip completion.
            if (instance->WaitsForRootWarp() && input.warp.nodeIndex < m_tree.nodeStates.size() &&
                (!input.warp.valid || input.warp.before < input.warp.end ||
                 !m_tree.nodeStates[input.warp.nodeIndex].rootWarpAligned)) return input;
            if (input.pose && m_skeleton && input.pose->size() == m_skeleton->bones.size()) {
                const float influence = std::isfinite(m_skeleton->ragdollWeight)
                    ? 1.0F - std::clamp(m_skeleton->ragdollWeight, 0.0F, 1.0F) : 1.0F;
                if (influence > 0.0F && input.pose->size() <= kMaximumSkeletonBones) {
                    if (influence < 1.0F) {
                        std::array<Math::Quaternion, kMaximumSkeletonBones> original{};
                        for (std::size_t i = 0; i < input.pose->size(); ++i) original[i] = (*input.pose)[i].rotation;
                        instance->ModifyPose(context, m_skeleton->bones, *input.pose);
                        for (std::size_t i = 0; i < input.pose->size(); ++i)
                            (*input.pose)[i].rotation = Slerp(original[i], (*input.pose)[i].rotation, influence);
                    } else {
                        instance->ModifyPose(context, m_skeleton->bones, *input.pose);
                    }
                }
            }
            return input;
        }
        const auto assetFor = [&](Asset::AssetGuid guid) -> const Asset::AnimationClipAsset* {
            return guid.value != 0U && m_clips ? m_clips(guid) : nullptr;
        };
        const auto playable = [&](const Asset::AnimationClipAsset* clip) {
            return clip && std::isfinite(clip->durationSeconds) && clip->durationSeconds > 0.0 &&
                (m_skeleton ? clip->IsSkeletal() : !clip->samples.empty());
        };
        // A previously unavailable asset may have been imported or reloaded.
        if (state.externalUnavailableClip.value && playable(assetFor(state.externalUnavailableClip)))
            state.externalUnavailableClip = {};
        context.hasPlaybackStatus = true;
        if (state.externalPending) context.pendingClip = state.externalPending->clip;
        context.unavailableClip = state.externalUnavailableClip;
        if (state.externalStarted) {
            if (const auto* active = assetFor(state.externalClip); playable(active)) {
                context.playingDurationSeconds = active->durationSeconds;
                context.playingAtEnd = !state.externalLoop && (state.externalSpeed >= 0.F
                    ? state.externalTimeSeconds >= active->durationSeconds : state.externalTimeSeconds <= 0.0);
            }
        }
        if (m_liveOwner != kInvalidEntity) context.controllerMotion = m_controllerMotion;
        if (linked && m_controllerMotion && m_controllerMotion->grounded && m_liveOwner != kInvalidEntity) {
            context.publishTrajectory = [&](const auto& samples,const auto& past,std::uint32_t count,const auto& stages) {
                const auto& motion=*m_controllerMotion;
                auto& floor=m_tree.swingFloor;
                floor.valid=true;
                floor.root={motion.position.x,motion.floorY,motion.position.z};
                floor.rootYaw=std::atan2(-motion.forward.x,-motion.forward.z);
                floor.query=samples;
                floor.stageRows=stages;
                const Math::Vector3 left{motion.forward.z,0.F,-motion.forward.x};
                for (std::size_t i=0;i<samples.size();++i) {
                    floor.points[i]=floor.root+left*samples[i][1]+motion.forward*samples[i][2];
                    floor.kinds[i]=SwingFloorKind::Ground;
                }
                floor.pastCount=static_cast<std::uint8_t>(std::min(count,std::uint32_t{3}));
                for (std::size_t i=0;i<floor.pastCount;++i) floor.past[i]={past[i].x,motion.floorY,past[i].z};
            };
        }
        const auto sample = [&](Asset::AssetGuid clip, float speed, bool loop, double at) {
            bool started = true;
            return PlayClip(clip, speed, loop, at, started, 0.0F, 0.0F, std::nullopt);
        };
        // Queue external requests until their asset is playable. A duplicate request
        // for the pending GUID does not reset its entry time or timeout.
        if (const auto command = instance->Step(context); command &&
            std::isfinite(command->timeSeconds) && command->timeSeconds >= 0.0 &&
            std::isfinite(command->speed) && std::isfinite(command->fadeSeconds) && command->fadeSeconds >= 0.F) {
            if (command->rateOnly) {
                if (state.externalPending && command->clip == state.externalPending->clip && command->speed >= 0.F)
                    state.externalPending->speed = command->speed;
                if (state.externalClip.value && command->clip == state.externalClip && command->speed >= 0.F)
                    state.externalSpeed = command->speed;
            } else if (!state.externalPending || state.externalPending->clip != command->clip) {
                state.externalPending = *command;
                state.externalPendingSeconds = 0.0F;
            }
        }
        std::optional<AnimationExternalPlayback> ready;
        if (state.externalPending) {
            const auto* incoming = assetFor(state.externalPending->clip);
            if (!state.externalPending->clip.value || playable(incoming)) {
                ready = std::exchange(state.externalPending, std::nullopt);
                state.externalPendingSeconds = 0.0F;
            } else {
                state.externalPendingSeconds += std::max(0.0F, deltaSeconds);
                // Resolver's null alone cannot distinguish permanent failure from loading.
                // Report an unavailable request after a bounded wait; preserve the active pose.
                if (incoming || state.externalPendingSeconds >= 5.0F) {
                    state.externalUnavailableClip = state.externalPending->clip;
                    state.externalPending.reset();
                    state.externalPendingSeconds = 0.0F;
                }
            }
        }
        if (const auto& next = ready) {
            if (next->rateOnly) {
                if (state.externalClip.value != 0U && next->clip == state.externalClip &&
                    std::isfinite(next->speed) && next->speed >= 0.0F) {
                    state.externalSpeed = next->speed;
                }
            } else {
                const bool hadAnimation = state.externalStarted || state.externalClip.value != 0U;
                Result showing;
                if (hadAnimation && next->fadeSeconds > 0.0F &&
                    (next->poseSettle || state.externalFadeSeconds > 0.0F || state.inertialSeconds > 0.0F)) {
                    // A second switch must start from the visible composite, not
                    // the raw destination of the interrupted blend. Sample at the
                    // previous clocks without advancing either clip or firing events.
                    showing = sample(state.externalClip, state.externalSpeed, state.externalLoop, state.externalTimeSeconds);
                    if (state.inertialSeconds > 0.0F) {
                        ApplyInertial(state, showing, 0.0F);
                        if (state.externalPlantedSettle)
                            ApplyPlantedSettle(state, showing, state.externalFadeElapsedSeconds, state.fadeElapsedSeconds, sample);
                    } else if (state.externalFadeSeconds > 0.0F && state.externalFromClip.value != 0U) {
                        showing = Mix(sample(state.externalFromClip, state.externalFromSpeed, state.externalFromLoop,
                                             state.externalFromTimeSeconds), showing,
                                      state.externalFadeElapsedSeconds / state.externalFadeSeconds);
                    }
                }
                if (next->keepSettleFacing && showing.pose) CaptureSettleFacing(state, *showing.pose, next->fadeSeconds);
                ClearInertial(state);
                state.externalPlantedSettle = false;
                if (showing.pose && next->clip.value != 0U) {
                    double at = std::max(0.0, next->timeSeconds);
                    bool started = true;
                    const auto fresh = PlayClip(next->clip, next->speed, next->loop, at, started, 0.0F, 0.0F, std::nullopt);
                    CaptureInertial(state, showing, fresh, next->fadeSeconds);
                }
                if (hadAnimation && next->fadeSeconds > 0.0F && state.externalClip.value != 0U) {
                    state.externalFromClip = state.externalClip;
                    state.externalFromTimeSeconds = state.externalTimeSeconds;
                    state.timeSeconds = state.externalTimeSeconds;
                    state.fadeElapsedSeconds = deltaSeconds; // sample interval for this External handoff
                    state.externalPlantedSettle = next->plantedSettle && state.inertialSeconds > 0.0F;
                    state.externalFromSpeed = state.externalSpeed;
                    state.externalFromLoop = state.externalLoop;
                    state.externalFromStarted = state.externalStarted;
                    state.externalFadeElapsedSeconds = 0.0F;
                    state.externalFadeSeconds = next->fadeSeconds;
                } else {
                    state.externalFadeSeconds = 0.0F;
                    state.externalFromClip = {};
                }
                state.externalClip = next->clip;
                state.externalTimeSeconds = std::max(0.0, next->timeSeconds);
                state.externalSpeed = next->speed;
                state.externalLoop = next->loop;
                state.externalStarted = false;   // a switch starts there: no events or travel for the step it lands on
            }
        }
        if (state.externalClip.value == 0U) {
            return {};
        }
        Result current = PlayClip(state.externalClip, state.externalSpeed, state.externalLoop, state.externalTimeSeconds,
                                  state.externalStarted, deltaSeconds, weight, std::nullopt);
        if (state.externalFadeSeconds > 0.0F && state.externalFromClip.value != 0U) {
            state.externalFadeElapsedSeconds += deltaSeconds;
            const float progress = std::clamp(state.externalFadeElapsedSeconds / state.externalFadeSeconds, 0.0F, 1.0F);
            const Result leaving = PlayClip(state.externalFromClip, state.externalFromSpeed, state.externalFromLoop,
                                            state.externalFromTimeSeconds, state.externalFromStarted, deltaSeconds, 0.0F,
                                            std::nullopt);
            Result mixed = Mix(leaving, current, progress);
            if (state.inertialSeconds > 0.0F) {
                // Only repair the visual pose. Preserve established root travel,
                // contact weights and event ownership of the clip transition.
                ApplyInertial(state, current, deltaSeconds);
                if (state.externalPlantedSettle) {
                    ApplyPlantedSettle(state, current, state.externalFadeElapsedSeconds, state.fadeElapsedSeconds, sample);
                    mixed.contacts = current.contacts;
                }
                mixed.pose = std::move(current.pose);
            }
            if (progress >= 1.0F) {
                state.externalFadeSeconds = 0.0F;
                state.externalFromClip = {};
                state.externalPlantedSettle = false;
            }
            ApplySettleFacing(state, mixed, deltaSeconds);
            return mixed;
        }
        ApplyInertial(state, current, deltaSeconds);
        ApplySettleFacing(state, current, deltaSeconds);
        return current;
    }

    [[nodiscard]] bool HasSettleFrame() const noexcept {
        return m_skeleton && m_rigWorldRotation && m_controllerMotion && m_controllerMotion->grounded &&
            !m_controllerMotion->blocked && m_mixer.rootMotion == AnimationRootMotionMode::Off &&
            !m_skeleton->ragdollWeight;
    }

    [[nodiscard]] std::optional<std::size_t> FindSettleBone() const {
        std::optional<std::size_t> hips, root, configured;
        std::size_t roots = 0;
        for (std::size_t i = 0; i < m_skeleton->bones.size(); ++i) {
            const auto& bone = m_skeleton->bones[i];
            if (bone.parentIndex == -1) {
                ++roots;
                root = i;
            }
            if (Retarget::MakeBoneKey(bone.name) == "C|hips") {
                if (hips) return std::nullopt; // don't guess between two hip tracks
                hips = i;
            }
            if (!m_mixer.rootMotionBone.empty() && bone.name == m_mixer.rootMotionBone) configured = i;
        }
        if (hips) return hips;
        if (configured) return configured;
        return roots == 1U ? root : std::nullopt;
    }

    // Measure how the authored pose turns the rig's rest forward/right axes,
    // not a hard-coded axis of the imported pelvis. A rotated or Z-up import
    // still uses the controller's world-up plane.
    [[nodiscard]] std::optional<Math::Vector3> SettledHeading(const Channels& channels, std::size_t bone,
                                                               std::size_t& top) const noexcept {
        const auto& rig = m_skeleton->bones;
        if (bone >= rig.size() || channels.size() != rig.size()) return std::nullopt;
        Math::Quaternion rigRotation;
        if (!Math::TryNormalize(*m_rigWorldRotation, rigRotation)) return std::nullopt;
        Math::Quaternion poseRotation = channels[bone].rotation;
        Math::Quaternion restRotation = rig[bone].localRotation;
        for (;;) {
            const auto parent = rig[bone].parentIndex;
            if (parent == -1) break;
            if (parent < 0 || static_cast<std::size_t>(parent) >= bone) return std::nullopt;
            bone = static_cast<std::size_t>(parent);
            poseRotation = Math::Multiply(channels[bone].rotation, poseRotation);
            restRotation = Math::Multiply(rig[bone].localRotation, restRotation);
        }
        top = bone;
        Math::Quaternion localDelta;
        if (!Math::TryNormalize(Math::Multiply(poseRotation, InverseOrIdentity(restRotation)), localDelta))
            return std::nullopt;
        const auto worldDelta = Math::Multiply(Math::Multiply(rigRotation,localDelta),InverseOrIdentity(rigRotation));
        constexpr Math::Vector3 up{0.F,1.F,0.F};
        const auto forward = m_controllerMotion->forward;
        auto direction = Math::RotateVector(worldDelta, forward) +
            Math::Cross(up,Math::RotateVector(worldDelta,Math::Cross(forward,up)));
        direction.y = 0.F;
        const auto norm = Math::LengthSquared(direction);
        if (!std::isfinite(norm) || norm <= 1.e-6F) return std::nullopt;
        return Math::Normalize(direction);
    }

    void CaptureSettleFacing(AnimationGraphNodeState& state, const Channels& shown, float duration) const {
        if (!HasSettleFrame() || !m_controllerMotion->braking || !(duration > 0.F && std::isfinite(duration))) return;
        const auto bone = FindSettleBone();
        std::size_t top = 0U;
        if (const auto direction = bone ? SettledHeading(shown,*bone,top) : std::nullopt) {
            state.nearestPoint = static_cast<std::uint32_t>(*bone);
            state.blendAt = {direction->x,direction->z};
            state.blendVelocity = {0.F,duration};
            state.blendAtSet = true;
            state.fadeInterruptible = true;  // External: first release sample has not yet been unwrapped
        }
    }

    void ApplySettleFacing(AnimationGraphNodeState& state, Result& result, const float deltaSeconds) const {
        if (!state.blendAtSet) return;
        if (!HasSettleFrame() || !result.pose) {
            state.blendAtSet = false;
            return;
        }
        const float elapsed = state.blendVelocity.x;
        if (!m_controllerMotion->braking || elapsed > 0.F) state.blendVelocity.x += deltaSeconds;
        const float weight = AnimationInertialDecay(state.blendVelocity.x / state.blendVelocity.y);
        if (weight <= 0.F) {
            state.blendAtSet = false;
            return;
        }
        std::size_t top = 0U;
        const auto from = SettledHeading(*result.pose,state.nearestPoint,top);
        if (!from) return;
        const Math::Vector3 to{state.blendAt.x,0.F,state.blendAt.y};
        constexpr Math::Vector3 up{0.F,1.F,0.F};
        float angle = std::atan2(Math::Dot(up,Math::Cross(*from,to)),Math::Dot(*from,to));
        if (state.blendVelocity.x > 0.F) {
            // Once releasing, unwrap relative to the previous correction so the
            // shortest arc doesn't flip direction at the 180 degree seam.
            if (!state.fadeInterruptible) {
                angle = state.fadeSeconds + std::remainder(angle - state.fadeSeconds, 2.F * std::numbers::pi_v<float>);
            }
            state.fadeSeconds = angle;
            state.fadeInterruptible = false;
        }
        const auto localUp = Math::RotateVector(InverseOrIdentity(*m_rigWorldRotation),up);
        Math::Quaternion twist;
        if (Math::TryMakeAxisAngle(localUp,angle * weight,twist))
            (*result.pose)[top].rotation = Math::Multiply(twist,(*result.pose)[top].rotation);
    }

    // For an already planted turn, carry no more than one fixed step of
    // measured angular motion. Extrapolate backwards from past samples, not
    // forwards through the discarded take (which may contain a push-off).
    // Hold only explicitly active authored contacts, so the terminal Foot
    // Plant node can keep its own world-space lock and blend it out.
    template<class Sample>
    void ApplyPlantedSettle(const AnimationGraphNodeState& state, Result& pose, const float elapsed,
                            const float step, const Sample& sample) const {
        const float u = std::clamp(elapsed / state.externalFadeSeconds, 0.0F, 1.0F);
        const float tail = 1.F - u;
        const float travelInSteps = step > 0.F ? elapsed * tail * tail / step : 0.F;
        const float carry = travelInSteps / (1.F + travelInSteps);
        const double before = state.timeSeconds - static_cast<double>(state.externalFromSpeed) * step;
        if (carry > 0.F && before >= 0.0 && pose.pose && state.externalFromSpeed > 0.F) {
            const auto prior = sample(state.externalFromClip, state.externalFromSpeed, state.externalFromLoop, before);
            const auto at = sample(state.externalFromClip, state.externalFromSpeed, state.externalFromLoop, state.timeSeconds);
            if (prior.pose && at.pose && prior.pose->size() == pose.pose->size() && at.pose->size() == pose.pose->size()) {
                for (std::size_t i = 0; i < pose.pose->size(); ++i) {
                    const auto angularStep = Math::Multiply((*at.pose)[i].rotation, InverseOrIdentity((*prior.pose)[i].rotation));
                    auto& rotation = (*pose.pose)[i].rotation;
                    rotation = Math::Multiply(Slerp(Math::Quaternion{}, angularStep, carry), rotation);
                }
            }
        }
        if (m_ground && m_clips && u < 1.F) {
            const auto* clip = m_clips(state.externalFromClip);
            if (!clip || clip->events.size() > 128U) return;
            const float support = AnimationInertialDecay(u);
            const auto preserve = [&](float& weight, std::string_view plant, std::string_view release) {
                const float outgoing = ContactAt(*clip, state.timeSeconds, state.externalFromLoop, plant, release);
                if (outgoing >= 0.F) weight = std::max(weight, outgoing * support);
            };
            preserve(pose.contacts.left, "FootPlant_L", "FootRelease_L");
            preserve(pose.contacts.right, "FootPlant_R", "FootRelease_R");
        }
    }

    /// Save Pose: its input passes through, and the result is kept for the rest of the step so every
    /// Use Pose (and the wire out of it) shows the same pose without the input playing twice.
    [[nodiscard]] Result EvaluateSavePose(const std::size_t index, const AnimationGraphNode& node,
                                               const float deltaSeconds, const float weight,
                                               const std::optional<float> phase) {
        if (index < m_poseCache.size() && m_poseCache[index].has_value()) {
            return *m_poseCache[index];
        }
        Result result = EvaluateInput(node, 0U, deltaSeconds, weight, phase);
        if (index < m_poseCache.size()) {
            m_poseCache[index] = result;
        }
        return result;
    }

    /// Use Pose: the pose of the Save Pose node with its name; nothing when there is none.
    [[nodiscard]] Result EvaluateUsePose(const AnimationGraphNode& node, const float deltaSeconds, const float weight,
                                              const std::optional<float> phase) {
        for (std::size_t index = 0U; index < m_tree.nodes.size(); ++index) {
            const AnimationGraphNode& saved = m_tree.nodes[index];
            if (saved.kind == Kind::SavePose && saved.poseName == node.poseName) {
                return Evaluate(index, deltaSeconds, weight, phase);
            }
        }
        return {};
    }

    void ResetSubtree(const std::size_t index) {
        if (index >= m_tree.nodes.size() || index >= m_tree.nodeStates.size() ||
            index >= m_resetVisited.size() || m_resetVisited[index] != 0U) {
            return;
        }
        m_resetVisited[index] = 1U;
        const AnimationGraphNode& node = m_tree.nodes[index];
        AnimationGraphNodeState& state = m_tree.nodeStates[index];
        state = AnimationGraphNodeState{};
        state.activeState = node.entryState;
        for (const std::uint32_t input : node.inputs) {
            if (const std::optional<std::size_t> child = IndexOf(input)) {
                ResetSubtree(*child);
            }
        }
    }

    [[nodiscard]] std::string DescribeActiveStates() const {
        std::string names;
        for (std::size_t index = 0U; index < m_tree.nodes.size(); ++index) {
            const AnimationGraphNode& node = m_tree.nodes[index];
            if (node.kind != Kind::StateMachine) {
                continue;
            }
            const std::uint32_t active = m_tree.nodeStates[index].activeState;
            if (active >= node.inputs.size()) {
                continue;
            }
            if (active < node.stateNames.size() && !node.stateNames[active].empty()) {
                names += names.empty() ? "" : ", ";
                names += node.stateNames[active];
                continue;
            }
            if (const std::optional<std::size_t> child = IndexOf(node.inputs[active])) {
                const AnimationGraphNode& state = m_tree.nodes[*child];
                names += names.empty() ? "" : ", ";
                names += state.name.empty() ? "#" + std::to_string(state.id) : state.name;
            }
        }
        return names;
    }

    [[nodiscard]] std::vector<std::string> TakeEvents() { return std::move(m_events); }

    /// Takes the host's request, steps its clip on its own clock and mixes it over `graph` by its weight. A clip that is
    /// not loaded (yet) leaves the graph's pose alone and keeps the request's state, so a late load joins in.
    [[nodiscard]] Result ApplyHostClip(AnimationHostClip& host, const float deltaSeconds, Result graph) {
        float step = deltaSeconds;
        if (host.playRequested) {
            host.playRequested = false;
            const bool seek = host.active && !host.releasing && host.playing == host.clip;
            host.playing = host.clip;
            host.playingTimeSeconds = std::isfinite(host.timeSeconds) ? std::max(0.0, host.timeSeconds) : 0.0;
            host.started = false;
            host.releasing = false;
            host.atEnd = false;
            if (!seek) {
                host.fadeInSeconds = std::isfinite(host.fadeSeconds) ? std::max(0.0F, host.fadeSeconds) : 0.0F;
                host.weight = host.fadeInSeconds > 0.0F ? 0.0F : 1.0F;
            }
            host.active = host.playing.value != 0U;
            step = 0.0F; // the clock starts exactly where the host said
        }
        if (host.releaseRequested) {
            host.releaseRequested = false;
            if (host.active && !host.releasing) {
                host.releasing = true;
                host.fadeOutSeconds = std::isfinite(host.releaseSeconds) ? std::max(0.0F, host.releaseSeconds) : 0.0F;
                if (host.fadeOutSeconds <= 0.0F) {
                    host.weight = 0.0F;
                }
            }
        }
        if (!host.active) {
            return graph;
        }
        if (host.releasing) {
            host.weight = host.fadeOutSeconds > 0.0F ? host.weight - deltaSeconds / host.fadeOutSeconds : 0.0F;
            if (host.weight <= 0.0F) {
                host = AnimationHostClip{};
                return graph;
            }
        } else if (host.weight < 1.0F) {
            host.weight = host.fadeInSeconds > 0.0F ? std::min(1.0F, host.weight + step / host.fadeInSeconds) : 1.0F;
        }
        Result played = PlayClip(host.playing, host.speed, host.loop, host.playingTimeSeconds, host.started, step, host.weight, std::nullopt);
        host.atEnd = played.atEnd;
        if (!played.pose.has_value()) {
            return graph;
        }
        // The host places the characters it plays clips on (a takedown puts both roots where its row says), so the clip's
        // own travel never moves the object: the graph's root motion fades out as the host clip takes over.
        played.rootMotion = Math::Vector3{};
        return Mix(graph, played, host.weight);
    }

private:
    [[nodiscard]] std::size_t ChannelCount() const noexcept {
        return m_skeleton != nullptr ? m_skeleton->bones.size() : 1U;
    }

    [[nodiscard]] std::optional<std::size_t> IndexOf(const std::uint32_t id) const {
        const auto found = m_indexById.find(id);
        return found == m_indexById.end() ? std::nullopt : std::optional<std::size_t>{found->second};
    }

    [[nodiscard]] AnimationParameter* FindParameter(const std::string& name) {
        if (name.empty()) {
            return nullptr;
        }
        const auto found = std::find_if(m_tree.parameters.begin(), m_tree.parameters.end(),
                                        [&name](const AnimationParameter& parameter) { return parameter.name == name; });
        return found == m_tree.parameters.end() ? nullptr : &*found;
    }

    [[nodiscard]] float Read(const std::string& name, const float fallback) {
        const AnimationParameter* const parameter = FindParameter(name);
        return parameter == nullptr ? fallback : parameter->value;
    }

    /// Reads a trigger and clears it: the first reader gets it.
    [[nodiscard]] bool ConsumeTrigger(const std::string& name) {
        AnimationParameter* const parameter = FindParameter(name);
        if (parameter == nullptr || parameter->value < 0.5F) {
            return false;
        }
        if (parameter->type == AnimationParameterType::Trigger) {
            parameter->value = 0.0F;
        }
        return true;
    }

    [[nodiscard]] Result EvaluateInput(const AnimationGraphNode& node, const std::size_t slot,
                                             const float deltaSeconds, const float weight,
                                             const std::optional<float> phase) {
        if (slot >= node.inputs.size()) {
            return {};
        }
        const std::optional<std::size_t> child = IndexOf(node.inputs[slot]);
        return child.has_value() ? Evaluate(*child, deltaSeconds, weight, phase) : Result{};
    }

    // Procedural modifiers can work before any clip is available.
    // Always take the authored rest transforms, never the already modified viewport pose.
    [[nodiscard]] Result EvaluatePoseInput(const AnimationGraphNode& node, const float deltaSeconds,
                                          const float weight, const std::optional<float> phase,
                                          const bool acceptsRestPose = true) {
        Result result = EvaluateInput(node, 0U, deltaSeconds, weight, phase);
        if (acceptsRestPose && m_skeleton && !result.pose) {
            Channels rest;
            rest.reserve(m_skeleton->bones.size());
            for (const SkeletonBone& bone : m_skeleton->bones) {
                rest.push_back(Pose{bone.localPosition, bone.localRotation, bone.localScale});
            }
            result.pose = std::move(rest);
        }
        return result;
    }

    /// Bone name to track, built once per clip per step.
    [[nodiscard]] const std::unordered_map<std::string_view, const Asset::AnimationAssetBoneTrack*>& TracksOf(
        const Asset::AnimationClipAsset& clip) {
        auto [it, added] = m_tracks.try_emplace(&clip);
        if (added) {
            for (const Asset::AnimationAssetBoneTrack& track : clip.bones) {
                if (!track.samples.empty()) {
                    it->second.emplace(track.bone, &track);
                }
            }
        }
        return it->second;
    }

    [[nodiscard]] Result EvaluateClip(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                                            const float deltaSeconds, const float weight,
                                            const std::optional<float> phase) {
        if (!state.started) {
            state.timeSeconds = static_cast<double>(std::max(0.0F, node.startSeconds));   // starts (over) at its start
        }
        // Its rate: the node's own parameter when it has one (the gameplay sets it by the node's name).
        return PlayClip(node.clip, Read(node.parameter, node.speed), node.loop, state.timeSeconds, state.started, deltaSeconds,
                           weight, phase);
    }

    /// Plays a clip on its own clock (`timeSeconds`, `started`): a Clip node's, or a blend point's.
    [[nodiscard]] Result PlayClip(const Asset::AssetGuid clipGuid, const float speed, const bool loop,
                                        double& timeSeconds, bool& started, const float deltaSeconds, const float weight,
                                        const std::optional<float> phase) {
        const Asset::AnimationClipAsset* const clip = m_clips ? m_clips(clipGuid) : nullptr;
        const bool skeletal = m_skeleton != nullptr;
        if (clip == nullptr || !(clip->durationSeconds > 0.0) || (skeletal ? !clip->IsSkeletal() : clip->samples.empty())) {
            return {};
        }
        const double duration = clip->durationSeconds;
        const double before = timeSeconds;
        const bool forward = speed >= 0.0F;
        double time = before;
        bool atEnd = false;
        bool wrapped = false;
        if (phase.has_value()) {
            // Led by a syncing parent: this clip is where the leader is, in proportion.
            time = std::clamp(static_cast<double>(*phase), 0.0, 1.0) * duration;
            wrapped = loop && (forward ? time < before : time > before);
        } else {
            time = before + static_cast<double>(deltaSeconds) * static_cast<double>(speed);
            if (loop) {
                wrapped = time >= duration || time < 0.0;
                atEnd = wrapped;
                time = std::fmod(time, duration);
                if (time < 0.0) {
                    time += duration;
                }
            } else {
                atEnd = forward ? time >= duration : time <= 0.0;
                time = std::clamp(time, 0.0, duration);
            }
        }
        const bool firstStep = !started;
        started = true;
        timeSeconds = time;
        if (weight >= 0.5F) {
            std::vector<std::string> passed =
                CollectPassedAnimationEvents(clip->events, before, time, duration, forward, wrapped, firstStep);
            m_events.insert(m_events.end(), std::make_move_iterator(passed.begin()), std::make_move_iterator(passed.end()));
        }

        Result result;
        result.atEnd = atEnd;
        result.phase = static_cast<float>(time / duration);
        // Bound the opt-in work. Reject reversed, frozen and skipped cycles.
        if (m_ground && speed > 0.F && deltaSeconds > 0.F && deltaSeconds * speed < duration &&
            clip->events.size() <= 128U && (loop || !atEnd)) {
            result.contacts = {ContactAt(*clip, time, loop, "FootPlant_L", "FootRelease_L"),
                               ContactAt(*clip, time, loop, "FootPlant_R", "FootRelease_R")};
        }
        if (!skeletal) {
            result.pose = Channels{SampleAnimationClipAsset(*clip, time)};
            return result;
        }
        if (m_collectSocket && weight > 0.0F && clip->bones.size() <= Asset::kMaximumAnimationAssetBoneTracks) {
            result.socketTracks.reserve(clip->bones.size());
            for (const auto& track : clip->bones) {
                if (track.bone.empty() || track.samples.empty()) continue;
                const Pose sample = SampleAnimationTrack(track.samples, time);
                result.socketTracks.push_back({track.bone, {sample.position, sample.rotation, sample.scale}, 1.0F});
            }
            std::ranges::sort(result.socketTracks, {}, &AnimationSocketTrack::bone);
            // Duplicate names have no unique destination. Fail closed instead of picking one.
            if (std::adjacent_find(result.socketTracks.begin(), result.socketTracks.end(),
                [](const auto& a, const auto& b) { return a.bone == b.bone; }) != result.socketTracks.end())
                result.socketTracks.clear();
        }
        const auto& tracks = TracksOf(*clip);
        const Retarget::ConformedPlayback conformed = PlanConformedPlaybackFor(*clip, *m_skeleton);
        Channels pose(m_skeleton->bones.size());
        for (std::size_t bone = 0U; bone < pose.size(); ++bone) {
            const SkeletonBone& rest = m_skeleton->bones[bone];
            const auto* track = FindTrackForBone(tracks, rest.name);
            pose[bone] = track != nullptr ? SampleAnimationTrack(track->samples, time)
                                          : Pose{rest.localPosition, rest.localRotation, rest.localScale};
            if (track != nullptr) {
                pose[bone].position = conformed.Position(rest.name, pose[bone].position, rest.localPosition);
                pose[bone].scale = conformed.Scale(pose[bone].scale, rest.localScale);
            }
        }
        // Root motion: the root bone stays over its first frame's ground position and its travel
        // this step - across a loop's wrap too - is handed up to be mixed like the pose.
        if (m_mixer.rootMotion != AnimationRootMotionMode::Off && m_mixer.animatePosition) {
            if (const std::optional<std::size_t> root = ResolveRootMotionBone(*m_skeleton, *clip, m_mixer.rootMotionBone)) {
                if (const auto* rootTrack = FindTrackForBone(tracks, m_skeleton->bones[*root].name); rootTrack != nullptr) {
                    const auto& samples = rootTrack->samples;
                    const std::string& rootName = m_skeleton->bones[*root].name;
                    const auto at = [&](const double t) {
                        return conformed.Position(rootName, SampleAnimationTrack(samples, t).position, Math::Vector3{});
                    };
                    const Math::Vector3 first = at(0.0);
                    Math::Vector3 travel = at(time) - at(before);
                    if (wrapped) {
                        travel = forward ? (at(duration) - at(before)) + (at(time) - first)
                                         : (first - at(before)) + (at(time) - at(duration));
                    }
                    if (!firstStep) {
                        result.rootMotion = Math::Vector3{travel.x, 0.0F, travel.z};
                    }
                    if (m_collectSocket) {
                        std::erase_if(result.socketTracks, [&](const AnimationSocketTrack& track) {
                            return track.bone == rootName;
                        });
                    }
                    pose[*root].position.x = m_skeleton->bones[*root].localPosition.x;
                    pose[*root].position.z = m_skeleton->bones[*root].localPosition.z;
                }
            }
        }
        result.pose = std::move(pose);
        return result;
    }

    /// Two inputs mixed by `mix` (0 the first, 1 the second). With sync the heavier input leads and
    /// the other plays at its phase.
    [[nodiscard]] Result EvaluatePair(const AnimationGraphNode& node, const float deltaSeconds,
                                            const float weight, const std::optional<float> phase, const float mix) {
        const std::array<float, 2> share{1.0F - mix, mix};
        std::array<Result, 2> results;
        if (node.sync && !phase.has_value()) {
            const std::size_t leader = mix < 0.5F ? 0U : 1U;
            results[leader] = EvaluateInput(node, leader, deltaSeconds, weight * share[leader], std::nullopt);
            results[1U - leader] =
                EvaluateInput(node, 1U - leader, deltaSeconds, weight * share[1U - leader], results[leader].phase);
        } else {
            for (std::size_t slot = 0U; slot < 2U; ++slot) {
                results[slot] = EvaluateInput(node, slot, deltaSeconds, weight * share[slot], phase);
            }
        }
        return Mix(results[0], results[1], mix);
    }

    /// Plays a blend space's points by `weights`: every point's clock runs (so each keeps its place
    /// in its cycle while unseen), or with sync the heaviest leads and the others take its phase.
    [[nodiscard]] Result PlayBlendPoints(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                                               const std::vector<float>& weights, const float deltaSeconds,
                                               const float weight, const std::optional<float> phase) {
        const std::size_t count = node.blendPoints.size();
        if (count == 0U) {
            return {};
        }
        if (state.pointTimes.size() != count) {
            state.pointTimes.assign(count, 0.0);
            state.pointStarted.assign(count, false);
        }
        std::vector<Result> results(count);
        const auto play = [&](const std::size_t slot, const std::optional<float> at) {
            const AnimationBlendPoint& point = node.blendPoints[slot];
            bool started = state.pointStarted[slot];
            results[slot] = PlayClip(point.clip, point.speed, point.loop, state.pointTimes[slot], started, deltaSeconds,
                                        weight * weights[slot], at);
            state.pointStarted[slot] = started;
        };
        if (node.sync && !phase.has_value()) {
            const auto leader = static_cast<std::size_t>(std::max_element(weights.begin(), weights.end()) - weights.begin());
            play(leader, std::nullopt);
            for (std::size_t slot = 0U; slot < count; ++slot) {
                if (slot != leader) {
                    play(slot, results[leader].phase);
                }
            }
        } else {
            for (std::size_t slot = 0U; slot < count; ++slot) {
                play(slot, phase);
            }
        }
        return MixMany(results, weights);
    }

    /// A Blend Space, 1D or 2D: its position follows the parameters (smoothed), then its blend mode
    /// turns that into weights - a mix, or the nearest point alone with a hand-over.
    [[nodiscard]] Result EvaluateBlendSpace(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                                                  const float deltaSeconds, const float weight,
                                                  const std::optional<float> phase) {
        const bool twoD = node.kind == Kind::BlendSpace2D;
        const std::size_t count = node.blendPoints.size();
        std::vector<Math::Vector2> positions;
        positions.reserve(count);
        for (const AnimationBlendPoint& point : node.blendPoints) {
            positions.push_back(twoD ? point.position : Math::Vector2{point.position.x, 0.0F});
        }
        Math::Vector2 goal{Read(node.parameter, node.value), twoD ? Read(node.parameterY, node.valueY) : 0.0F};
        // A 2D space driven by one Vector3 parameter (named after the node): its x and y.
        if (const AnimationParameter* const vector = twoD ? FindParameter(node.parameter) : nullptr;
            vector != nullptr && vector->type == AnimationParameterType::Vector3) {
            goal = Math::Vector2{vector->vector.x, vector->vector.y};
        }
        if (!state.blendAtSet) {
            state.blendAt = goal;
            state.blendVelocity = Math::Vector2{};
            state.blendAtSet = true;
        } else {
            SmoothBlendPosition(state.blendAt, state.blendVelocity, goal, node.smoothingSeconds, deltaSeconds);
        }
        std::vector<float> weights;
        if (twoD) {
            if (state.triangulatedPoints != positions) {
                state.triangles = TriangulateBlendSpace(positions);
                state.triangulatedPoints = positions;
            }
            weights = AnimationBlendSpace2DWeights(positions, state.triangles, state.blendAt);
        } else {
            std::vector<float> xs;
            xs.reserve(count);
            for (const Math::Vector2& at : positions) {
                xs.push_back(at.x);
            }
            weights = AnimationBlendSpace1DWeights(xs, state.blendAt.x);
        }
        // A plane without a triangle blends nothing: there is no pose until three points make one.
        if (std::ranges::none_of(weights, [](const float w) { return w > 0.0F; })) {
            state.pointWeights.assign(count, 0.0F);
            return {};
        }
        if (node.blendMode == AnimationBlendMode::Blend) {
            state.pointWeights = weights;
            return PlayBlendPoints(node, state, weights, deltaSeconds, weight, phase);
        }
        return PlayNearestPoint(node, state, positions, deltaSeconds, weight, phase);
    }

    /// Nearest and Nearest In Step: one point plays. Another takes over once the position is
    /// clearly nearer to it (a tenth closer, so standing on the border does not flicker), handed
    /// over as the mixer's transitions are: inertialized, or crossfaded through the weights.
    [[nodiscard]] Result PlayNearestPoint(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                                                const std::vector<Math::Vector2>& positions, const float deltaSeconds,
                                                const float weight, const std::optional<float> phase) {
        const std::size_t count = positions.size();
        const auto distanceTo = [&](const std::size_t slot) {
            const Math::Vector2 gap = state.blendAt - positions[slot];
            return gap.x * gap.x + gap.y * gap.y;
        };
        std::size_t nearest = 0U;
        for (std::size_t slot = 1U; slot < count; ++slot) {
            nearest = distanceTo(slot) < distanceTo(nearest) ? slot : nearest;
        }
        if (state.pointTimes.size() != count) {
            state.pointTimes.assign(count, 0.0);
            state.pointStarted.assign(count, false);
        }
        if (state.nearestPoint >= count) {
            state.nearestPoint = static_cast<std::uint32_t>(nearest);
            state.previousState = kAnyAnimationState;
            ClearInertial(state);
        }
        const bool fading = state.previousState < count;
        float fade = 1.0F;
        if (fading) {
            state.fadeElapsedSeconds += deltaSeconds;
            fade = state.fadeSeconds > 0.0F ? std::min(state.fadeElapsedSeconds / state.fadeSeconds, 1.0F) : 1.0F;
        }
        std::vector<float> weights(count, 0.0F);
        weights[state.nearestPoint] = fade;
        if (fading) {
            weights[state.previousState] = 1.0F - fade;
        }
        state.pointWeights = weights;
        Result result = PlayBlendPoints(node, state, weights, deltaSeconds, weight, phase);
        if (fading && fade >= 1.0F) {
            state.previousState = kAnyAnimationState;
        }
        ApplyInertial(state, result, deltaSeconds);
        constexpr float kClearlyNearer = 0.81F; // (9/10)^2: distances are squared
        if (nearest != state.nearestPoint && distanceTo(nearest) < distanceTo(state.nearestPoint) * kClearlyNearer) {
            SwitchNearestPoint(node, state, static_cast<std::uint32_t>(nearest), result);
        }
        return result;
    }

    /// Makes point `to` the one playing, from its start or, In Step, at the phase just shown.
    void SwitchNearestPoint(const AnimationGraphNode& node, AnimationGraphNodeState& state, const std::uint32_t to,
                               const Result& showing) {
        const std::uint32_t leaving = state.nearestPoint;
        const AnimationBlendPoint& point = node.blendPoints[to];
        double& time = state.pointTimes[to];
        bool started = false;
        time = 0.0;
        // Built with an `if` rather than a conditional expression on purpose: GCC 12 at -O3 then
        // reports the copy of the resulting optional as possibly uninitialized, a false positive
        // inside the standard library's storage handling that only appears once inlining happens.
        std::optional<float> startPhase;
        if (node.blendMode == AnimationBlendMode::NearestInStep) {
            startPhase = showing.phase;
        }
        // Put the point where it starts; weight 0 so no events fire for the placement.
        const Result fresh = PlayClip(point.clip, point.speed, point.loop, time, started, 0.0F, 0.0F, startPhase);
        state.pointStarted[to] = started;
        state.nearestPoint = to;
        state.fadeElapsedSeconds = 0.0F;
        state.fadeSeconds = node.fadeSeconds;
        ClearInertial(state);
        const bool inertialize = m_mixer.transition == AnimationTransitionMode::Inertialize && node.fadeSeconds > 0.0F;
        if (inertialize) {
            state.previousState = kAnyAnimationState;
            CaptureInertial(state, showing, fresh, node.fadeSeconds);
        } else {
            state.previousState = node.fadeSeconds > 0.0F ? leaving : kAnyAnimationState;
        }
    }

    [[nodiscard]] Result EvaluateAdditive(const AnimationGraphNode& node, const float deltaSeconds,
                                                const float weight, const std::optional<float> phase) {
        const float amount = std::clamp(Read(node.parameter, node.value), 0.0F, 1.0F);
        const Result base = EvaluateInput(node, 0U, deltaSeconds, weight, phase);
        const Result layer = EvaluateInput(node, 1U, deltaSeconds, weight * amount,
                                                 node.sync && !phase.has_value() ? base.phase : phase);
        if (!base.pose.has_value() || !layer.pose.has_value() || layer.pose->size() != base.pose->size()) {
            return base;
        }
        // A target-only additive bone has no source bind reference in this evaluator.
        // Keep the prop's additive pose, but refuse to publish an ambiguous absolute transfer.
        if (m_collectSocket && amount > 0.F && weight > 0.F && !layer.socketTracks.empty()) m_socketUnsupported = true;
        // The layer is a difference: from the bone's rest pose on a skeleton, as it stands on an
        // object. Its position adds, its rotation turns, its scale multiplies.
        Result result = base;
        for (std::size_t index = 0U; index < result.pose->size(); ++index) {
            Pose delta = (*layer.pose)[index];
            if (m_skeleton != nullptr) {
                const SkeletonBone& rest = m_skeleton->bones[index];
                const auto safe = [](const float value) { return std::abs(value) > 1.0e-6F ? value : 1.0F; };
                delta.position = delta.position - rest.localPosition;
                delta.rotation = Math::Multiply(delta.rotation, InverseOrIdentity(rest.localRotation));
                delta.scale = Math::Vector3{delta.scale.x / safe(rest.localScale.x), delta.scale.y / safe(rest.localScale.y),
                                               delta.scale.z / safe(rest.localScale.z)};
            }
            Pose& out = (*result.pose)[index];
            out.position = out.position + delta.position * amount;
            out.rotation = Math::Multiply(Slerp(Math::Quaternion{}, delta.rotation, amount), out.rotation);
            out.scale = out.scale * Lerp(Math::Vector3{1.0F, 1.0F, 1.0F}, delta.scale, amount);
        }
        return result;
    }

    [[nodiscard]] Result EvaluateOneShot(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                                               const float deltaSeconds, const float weight) {
        const bool fadingOut = !state.shotActive && state.fadeElapsedSeconds < state.fadeSeconds;
        // Auto restart: the next shot fires on its own once the delay after the last has passed.
        bool restartNow = false;
        if (!state.shotActive && node.autoRestart && state.sinceShotSeconds >= 0.0F) {
            state.sinceShotSeconds += deltaSeconds;
            restartNow = state.sinceShotSeconds >= node.autoRestartDelaySeconds;
        }
        if (!state.shotActive && (restartNow || ConsumeTrigger(node.parameter))) {
            state.sinceShotSeconds = -1.0F;
            state.shotActive = true;
            state.shotElapsedSeconds = 0.0F;
            state.fadeSeconds = 0.0F;
            if (const std::optional<std::size_t> shot = IndexOf(node.inputs[1])) {
                ResetSubtree(*shot);
            }
        }
        // The shot's weight this step, from its fade in or out.
        float shotWeight = 0.0F;
        if (state.shotActive) {
            const float elapsed = state.shotElapsedSeconds + deltaSeconds;
            shotWeight = node.fadeSeconds > 0.0F ? std::min(elapsed / node.fadeSeconds, 1.0F) : 1.0F;
        } else if (fadingOut) {
            shotWeight = 1.0F - std::min((state.fadeElapsedSeconds + deltaSeconds) / state.fadeSeconds, 1.0F);
        }
        const Result base = EvaluateInput(node, 0U, deltaSeconds, weight * (1.0F - shotWeight), std::nullopt);
        if (!state.shotActive && !fadingOut) {
            return base;
        }
        const Result shot = EvaluateInput(node, 1U, deltaSeconds, weight * shotWeight, std::nullopt);
        if (state.shotActive) {
            state.shotElapsedSeconds += deltaSeconds;
            if (shot.atEnd) {
                // Ends here; the shot's last pose fades back out into the base.
                state.shotActive = false;
                state.fadeSeconds = node.fadeOutSeconds < 0.0F ? node.fadeSeconds : node.fadeOutSeconds;
                state.fadeElapsedSeconds = 0.0F;
                state.sinceShotSeconds = 0.0F;
            }
        } else {
            state.fadeElapsedSeconds += deltaSeconds;
        }
        Result mixed = Mix(base, shot, shotWeight);
        mixed.atEnd = base.atEnd;
        return mixed;
    }

    /// Whether one of a transition's tests holds. A trigger is only looked at here: it is used up
    /// when the transition is taken, so a transition whose other tests fail leaves it for later.
    [[nodiscard]] bool TestHolds(const AnimationTransitionCondition& test, const bool activeAtEnd) {
        switch (test.condition) {
            case AnimationCondition::Always:
                return true;
            case AnimationCondition::AtEnd:
                return activeAtEnd;
            case AnimationCondition::ParameterGreater:
                return Read(test.parameter, 0.0F) > test.threshold;
            case AnimationCondition::ParameterLess:
                return Read(test.parameter, 0.0F) < test.threshold;
            case AnimationCondition::ParameterTrue:
            case AnimationCondition::Triggered:
                return Read(test.parameter, 0.0F) >= 0.5F;
            case AnimationCondition::ParameterFalse:
                return Read(test.parameter, 0.0F) < 0.5F;
        }
        return false;
    }

    /// A transition may be taken now: it is on, the From state has played far enough, and every
    /// test holds.
    [[nodiscard]] bool TransitionReady(const AnimationGraphTransition& transition, const Result& active) {
        if (!transition.enabled) {
            return false;
        }
        if (transition.exitPhase >= 0.0F && !active.atEnd &&
            (!active.phase.has_value() || *active.phase < transition.exitPhase)) {
            return false;
        }
        return std::ranges::all_of(transition.conditions, [&](const AnimationTransitionCondition& test) {
            return TestHolds(test, active.atEnd);
        });
    }

    /// The input a switching node (StateMachine, Select) shows: the active one, still crossfading
    /// from the one it left, or inertializing the difference from the pose it replaced.
    [[nodiscard]] Result PlayActiveInput(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                                               const float deltaSeconds, const float weight,
                                               const float activeRate = 1.0F, const float previousRate = 1.0F) {
        float fade = 1.0F;
        if (state.previousState != kAnyAnimationState) {
            state.fadeElapsedSeconds += deltaSeconds;
            fade = AnimationTransitionCurveWeight(
                state.fadeCurve, state.fadeSeconds > 0.0F ? std::min(state.fadeElapsedSeconds / state.fadeSeconds, 1.0F) : 1.0F);
        }
        state.stateSeconds += deltaSeconds;
        Result result = EvaluateInput(node, state.activeState, deltaSeconds * activeRate, weight * fade, std::nullopt);
        const bool activeAtEnd = result.atEnd;
        if (state.previousState != kAnyAnimationState) {
            const Result previous =
                EvaluateInput(node, state.previousState, deltaSeconds * previousRate, weight * (1.0F - fade), std::nullopt);
            result = Mix(previous, result, fade);
            if (fade >= 1.0F) {
                state.previousState = kAnyAnimationState;
            }
        }
        result.atEnd = activeAtEnd;
        ApplyInertial(state, result, deltaSeconds);
        return result;
    }

    /// Adds what is left of an inertialized hand-over to `result`, fading it out; clears it when done.
    static void ApplyInertial(AnimationGraphNodeState& state, Result& result, const float deltaSeconds) {
        if (!(state.inertialSeconds > 0.0F) || !result.pose.has_value() || state.inertialPosition.size() != result.pose->size()) {
            return;
        }
        // Sparse tracks have no inertial history. Never publish a misleading sample during the handover.
        result.socketTracks.clear();
        state.inertialElapsedSeconds += deltaSeconds;
        const float decay = AnimationInertialDecay(state.inertialElapsedSeconds / state.inertialSeconds);
        for (std::size_t index = 0U; index < result.pose->size(); ++index) {
            Pose& out = (*result.pose)[index];
            out.position = out.position + state.inertialPosition[index] * decay;
            out.rotation = Math::Multiply(Slerp(Math::Quaternion{}, state.inertialRotation[index], decay), out.rotation);
            out.scale = out.scale + state.inertialScale[index] * decay;
        }
        if (state.inertialElapsedSeconds >= state.inertialSeconds) {
            ClearInertial(state);
        }
    }

    /// Starts an inertialized hand-over: the gap from `fresh` (where the new source starts) to
    /// `showing` (the pose shown so far) is carried and fades out over `seconds`.
    static void CaptureInertial(AnimationGraphNodeState& state, const Result& showing, const Result& fresh,
                                   const float seconds) {
        ClearInertial(state);
        if (!showing.pose.has_value() || !fresh.pose.has_value() || fresh.pose->size() != showing.pose->size()) {
            return;
        }
        const std::size_t count = showing.pose->size();
        state.inertialPosition.resize(count);
        state.inertialRotation.resize(count);
        state.inertialScale.resize(count);
        for (std::size_t index = 0U; index < count; ++index) {
            const Pose& from = (*showing.pose)[index];
            const Pose& onto = (*fresh.pose)[index];
            state.inertialPosition[index] = from.position - onto.position;
            state.inertialRotation[index] = Math::Multiply(from.rotation, InverseOrIdentity(onto.rotation));
            state.inertialScale[index] = from.scale - onto.scale;
        }
        state.inertialSeconds = seconds;
    }

    static void ClearInertial(AnimationGraphNodeState& state) {
        state.inertialSeconds = 0.0F;
        state.inertialElapsedSeconds = 0.0F;
        state.inertialPosition.clear();
        state.inertialRotation.clear();
        state.inertialScale.clear();
    }

    /// Makes input `to` the active one over `fadeSeconds`, handing over from `showing` (the pose
    /// shown this step): inertialized or crossfaded as the mixer says. `start` places the input
    /// entered: from its beginning, at the phase `showing` had reached, or where it was left.
    void SwitchInput(const AnimationGraphNode& node, AnimationGraphNodeState& state, const std::uint32_t to,
                        const float fadeSeconds, const AnimationTransitionStart start, const Result& showing,
                        const AnimationTransitionCurve curve = AnimationTransitionCurve::Linear,
                        const bool interruptible = true) {
        const std::uint32_t leaving = state.activeState;
        // Filled with an `if` rather than a conditional expression for the same reason as
        // `startPhase` below: GCC 12 at -Os/-O3 reports the copy of the resulting optional as
        // possibly uninitialized once the standard library's storage handling is inlined.
        std::optional<std::size_t> entered;
        if (to < node.inputs.size()) {
            entered = IndexOf(node.inputs[to]);
        }
        if (entered.has_value() && start != AnimationTransitionStart::Continue) {
            ResetSubtree(*entered);
            if (start == AnimationTransitionStart::InStep && showing.phase.has_value()) {
                // Weight 0: placing it fires no events.
                static_cast<void>(Evaluate(*entered, 0.0F, 0.0F, showing.phase));
            }
        }
        state.activeState = to;
        state.fadeElapsedSeconds = 0.0F;
        state.fadeSeconds = fadeSeconds;
        state.fadeCurve = curve;
        state.fadeInterruptible = interruptible;
        state.stateSeconds = 0.0F;
        ClearInertial(state);
        const bool inertialize = m_mixer.transition == AnimationTransitionMode::Inertialize && fadeSeconds > 0.0F;
        if (inertialize) {
            state.previousState = kAnyAnimationState;
            if (entered.has_value() && showing.pose.has_value()) {
                // Hand over now: how far the pose showing is from where the new input starts.
                CaptureInertial(state, showing, Evaluate(*entered, 0.0F, 0.0F, std::nullopt), fadeSeconds);
            }
        } else {
            state.previousState = fadeSeconds > 0.0F && leaving != to ? leaving : kAnyAnimationState;
        }
    }

    [[nodiscard]] Result EvaluateStateMachine(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                                                    const float deltaSeconds, const float weight) {
        if (!state.started) {
            state.started = true;
            state.activeState = node.entryState;
            state.previousState = kAnyAnimationState;
            state.lastTransition = kAnyAnimationState;
            state.stateSeconds = 0.0F;
            RunAnimationStateEvents(node, state.activeState, AnimationStateEventWhen::OnEnter, m_tree.parameters);
        }
        const auto rateOf = [&node](const std::uint32_t slot) {
            return slot == kAnyAnimationState ? 1.0F : std::max(AnimationStateSettingsOf(node, slot).speed, 0.0F);
        };
        const Result result = PlayActiveInput(node, state, deltaSeconds, weight, rateOf(state.activeState),
                                              rateOf(state.previousState));
        RunAnimationStateEvents(node, state.activeState, AnimationStateEventWhen::OnUpdate, m_tree.parameters);
        // A transition that may not be interrupted holds the machine until its fade is over.
        const bool handingOver = state.previousState != kAnyAnimationState || state.inertialSeconds > 0.0F;
        if (handingOver && !state.fadeInterruptible) {
            return result;
        }
        // The first transition out of the active state that is ready is taken; the list order is
        // their priority. A move to the state already active is ignored, so an "any state"
        // transition cannot restart itself.
        for (std::size_t index = 0U; index < node.transitions.size(); ++index) {
            std::optional<AnimationGraphTransition> shared;
            const AnimationGraphTransition& transition = ResolveAnimationTransition(node, node.transitions[index], shared);
            const bool fromHere = AnimationTransitionLeavesFrom(node, transition.fromState, state.activeState);
            if (!fromHere || transition.toState == state.activeState || !TransitionReady(transition, result)) {
                continue;
            }
            // A move into a conduit goes on through it: it is taken only when a way out is ready too.
            const std::optional<AnimationConduitRoute> route = ResolveAnimationConduitRoute(
                node, index, state.activeState, [&](const AnimationGraphTransition& onward) {
                    std::optional<AnimationGraphTransition> onwardShared;
                    return TransitionReady(ResolveAnimationTransition(node, onward, onwardShared), result);
                });
            if (!route.has_value()) {
                continue;
            }
            for (const std::size_t taken : route->transitions) {
                std::optional<AnimationGraphTransition> takenShared;
                for (const AnimationTransitionCondition& test :
                     ResolveAnimationTransition(node, node.transitions[taken], takenShared).conditions) {
                    if (test.condition == AnimationCondition::Triggered) {
                        static_cast<void>(ConsumeTrigger(test.parameter));
                    }
                }
            }
            const std::uint32_t leaving = state.activeState;
            SwitchInput(node, state, route->toState, transition.fadeSeconds, transition.start, result,
                           transition.curve, transition.interruptible);
            state.lastTransition = static_cast<std::uint32_t>(index);
            RunAnimationStateEvents(node, leaving, AnimationStateEventWhen::OnExit, m_tree.parameters);
            RunAnimationStateEvents(node, route->toState, AnimationStateEventWhen::OnEnter, m_tree.parameters);
            break;
        }
        return result;
    }

    [[nodiscard]] Result EvaluateSelect(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                                              const float deltaSeconds, const float weight) {
        const float value = Read(node.parameter, node.value);
        const auto last = static_cast<float>(node.inputs.size() - 1U);
        const auto picked = static_cast<std::uint32_t>(std::clamp(std::round(std::isfinite(value) ? value : 0.0F), 0.0F, last));
        if (!state.started) {
            state.started = true;
            state.activeState = picked;
            state.previousState = kAnyAnimationState;
        }
        const Result result = PlayActiveInput(node, state, deltaSeconds, weight);
        if (picked != state.activeState) {
            SwitchInput(node, state, picked, node.fadeSeconds,
                           node.restart ? AnimationTransitionStart::Restart : AnimationTransitionStart::Continue, result);
        }
        return result;
    }

    /// 1 for a bone the layer reaches (a named bone or any bone under one), else 0; the one object
    /// channel always. Bones are parents first, so one pass settles every branch.
    [[nodiscard]] const std::vector<float>& LayerMask(const std::size_t index, const AnimationGraphNode& node) {
        auto [it, added] = m_masks.try_emplace(index);
        if (!added) {
            return it->second;
        }
        std::vector<float>& mask = it->second;
        if (m_skeleton == nullptr) {
            mask.assign(1U, 1.0F);
            return mask;
        }
        const std::vector<SkeletonBone>& bones = m_skeleton->bones;
        mask.assign(bones.size(), node.bones.empty() ? 1.0F : 0.0F);
        if (node.bones.empty()) {
            return mask;
        }
        for (std::size_t bone = 0U; bone < bones.size(); ++bone) {
            const bool named = std::ranges::find(node.bones, bones[bone].name) != node.bones.end();
            const std::int32_t parent = bones[bone].parentIndex;
            const bool underNamed = parent >= 0 && static_cast<std::size_t>(parent) < bone && mask[static_cast<std::size_t>(parent)] > 0.0F;
            mask[bone] = named || underNamed ? 1.0F : 0.0F;
        }
        return mask;
    }

    [[nodiscard]] Result EvaluateLayeredBlend(const std::size_t index, const AnimationGraphNode& node,
                                                    const float deltaSeconds, const float weight,
                                                    const std::optional<float> phase) {
        const float amount = std::clamp(Read(node.parameter, node.value), 0.0F, 1.0F);
        const Result base = EvaluateInput(node, 0U, deltaSeconds, weight, phase);
        const Result layer = EvaluateInput(node, 1U, deltaSeconds, weight * amount,
                                                 node.sync && !phase.has_value() ? base.phase : phase);
        if (!base.pose.has_value()) {
            return layer;
        }
        if (!layer.pose.has_value() || layer.pose->size() != base.pose->size() || amount <= 0.0F) {
            return base;
        }
        const std::vector<float>& mask = LayerMask(index, node);
        Result result = base;
        if (m_collectSocket && !layer.socketTracks.empty()) {
            // Layer only owns explicitly keyed tracks that its bone mask allows. Target-only
            // tracks are accepted by exact name (no guessed ancestry without a source bone).
            std::vector<AnimationSocketTrack> layerTracks;
            for (const auto& track : layer.socketTracks) {
                bool allowed = node.bones.empty() ||
                    std::ranges::find(node.bones, track.bone) != node.bones.end();
                if (!allowed && m_skeleton) {
                    const auto bone = std::ranges::find(m_skeleton->bones, track.bone, &SkeletonBone::name);
                    if (bone != m_skeleton->bones.end())
                        allowed = mask[static_cast<std::size_t>(bone - m_skeleton->bones.begin())] > 0.F;
                }
                if (allowed) layerTracks.push_back(track);
            }
            // Unlike an ordinary crossfade, a layer without an authored channel must not
            // yield ownership of that channel from its base.
            result.socketTracks = OverlaySocketTracks(base.socketTracks, layerTracks, amount);
        }
        for (std::size_t channel = 0U; channel < result.pose->size() && channel < mask.size(); ++channel) {
            if (mask[channel] > 0.0F) {
                (*result.pose)[channel] = MixPose((*base.pose)[channel], (*layer.pose)[channel], amount * mask[channel]);
            }
        }
        return result;
    }

    /// Puts every clip under `index` at `seconds` (clamped to each clip), as if it had played there.
    void SeekSubtree(const std::size_t index, const double seconds) {
        const AnimationGraphNode& node = m_tree.nodes[index];
        AnimationGraphNodeState& state = m_tree.nodeStates[index];
        if (node.kind == Kind::AdaptiveBodyStabilizer) state.adaptiveInfluence = 0.F;
        if (node.kind == Kind::BodyStabilizer) {
            state.stabilizedBones.clear();
            state.stabilizerSelection.clear();
            state.stabilizerSkeletonSize = 0U;
        }
        if (node.kind == Kind::LookAt) {
            state.lookAtSteering = {};
            state.shoulderFollowAngles = {};
            state.shoulderFollowNames = {};
        }
        if (node.kind == Kind::Clip) {
            const Asset::AnimationClipAsset* const clip = m_clips ? m_clips(node.clip) : nullptr;
            const double duration = clip != nullptr ? std::max(clip->durationSeconds, 0.0) : 0.0;
            state.timeSeconds = std::clamp(seconds, 0.0, duration);
            state.started = true;
            return;
        }
        for (const std::uint32_t input : node.inputs) {
            if (const std::optional<std::size_t> child = IndexOf(input)) {
                SeekSubtree(*child, seconds);
            }
        }
    }

    /// The input, with the montage playing on this node's slot laid over it by its weight.
    [[nodiscard]] Result EvaluateSlot(const AnimationGraphNode& node, const float deltaSeconds, const float weight,
                                            const std::optional<float> phase) {
        Result result = EvaluateInput(node, 0U, deltaSeconds, weight, phase);
        const std::string& slot = node.parameter.empty() ? std::string("DefaultSlot") : node.parameter;
        for (const AnimationGraphSlotPose& montage : m_tree.slotPoses) {
            if (montage.slot != slot || !(montage.weight > 0.0F) || montage.bones.empty()) {
                continue;
            }
            m_tree.slotUsed = true;
            const float w = std::clamp(montage.weight, 0.0F, 1.0F);
            if (m_collectSocket && w > 0.F) {
                if (montage.socketTrackProvenance)
                    result.socketTracks = OverlaySocketTracks(result.socketTracks, montage.socketTracks, w);
                else m_socketUnsupported = true;
            }
            if (!result.pose.has_value()) {
                Channels pose;
                pose.reserve(montage.bones.size());
                for (const AnimationGraphSlotBone& bone : montage.bones) {
                    pose.push_back(Pose{bone.position, bone.rotation, bone.scale});
                }
                result.pose = std::move(pose);
            } else if (result.pose->size() == montage.bones.size()) {
                for (std::size_t i = 0U; i < montage.bones.size(); ++i) {
                    const AnimationGraphSlotBone& bone = montage.bones[i];
                    (*result.pose)[i] = MixPose((*result.pose)[i], Pose{bone.position, bone.rotation, bone.scale}, w);
                }
            }
            break;
        }
        return result;
    }

    [[nodiscard]] Result EvaluateTimeSeek(const AnimationGraphNode& node, const float deltaSeconds,
                                                const float weight, const std::optional<float> phase) {
        if (ConsumeTrigger(node.parameter)) {
            if (const std::optional<std::size_t> child = IndexOf(node.inputs[0])) {
                SeekSubtree(*child, static_cast<double>(std::max(node.value, 0.0F)));
                return Evaluate(*child, 0.0F, weight, std::nullopt);
            }
        }
        return EvaluateInput(node, 0U, deltaSeconds, weight, phase);
    }

    // ---- Pose modifiers: Two Bone IK, Modify Bone, Look At, and Blend by Bool ---------------------

    /// A bone in the skeleton's space: where the pose puts it, all its parents applied.
    struct GlobalPose final {
        Math::Vector3 position{};
        Math::Quaternion rotation{};
        Math::Vector3 scale{1.0F, 1.0F, 1.0F};
    };

    [[nodiscard]] std::optional<std::size_t> BoneIndex(const std::string& name) const {
        if (m_skeleton == nullptr || name.empty()) {
            return std::nullopt;
        }
        const std::vector<SkeletonBone>& bones = m_skeleton->bones;
        for (std::size_t i = 0U; i < bones.size(); ++i) {
            if (bones[i].name == name) {
                return i;
            }
        }
        // The same forgiving match clips get: the name after a namespace, any case.
        const auto clean = [](std::string_view text) {
            if (const auto at = text.find_last_of(":|"); at != std::string_view::npos) {
                text = text.substr(at + 1U);
            }
            return text;
        };
        const std::string_view wanted = clean(name);
        for (std::size_t i = 0U; i < bones.size(); ++i) {
            const std::string_view candidate = clean(bones[i].name);
            if (candidate.size() == wanted.size() &&
                std::equal(candidate.begin(), candidate.end(), wanted.begin(), [](const char a, const char b) {
                    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                })) {
                return i;
            }
        }
        return std::nullopt;
    }

    /// Every bone of `pose` in the skeleton's space. Bones are parents first.
    [[nodiscard]] std::vector<GlobalPose> Globals(const Channels& pose) const {
        std::vector<GlobalPose> out(pose.size());
        for (std::size_t i = 0U; i < pose.size(); ++i) {
            const Pose& local = pose[i];
            const std::int32_t parent = i < m_skeleton->bones.size() ? m_skeleton->bones[i].parentIndex : -1;
            if (parent >= 0 && static_cast<std::size_t>(parent) < i) {
                const GlobalPose& up = out[static_cast<std::size_t>(parent)];
                const Math::Vector3 scaled{up.scale.x * local.position.x, up.scale.y * local.position.y, up.scale.z * local.position.z};
                out[i].position = up.position + Math::RotateVector(up.rotation, scaled);
                out[i].rotation = Math::Multiply(up.rotation, local.rotation);
                out[i].scale = Math::Vector3{up.scale.x * local.scale.x, up.scale.y * local.scale.y, up.scale.z * local.scale.z};
            } else {
                out[i] = GlobalPose{local.position, local.rotation, local.scale};
            }
        }
        return out;
    }

    [[nodiscard]] Math::Quaternion ParentRotation(const std::vector<GlobalPose>& globals, const std::size_t bone) const {
        const std::int32_t parent = m_skeleton->bones[bone].parentIndex;
        return parent >= 0 && static_cast<std::size_t>(parent) < globals.size() ? globals[static_cast<std::size_t>(parent)].rotation
                                                                                : Math::Quaternion{};
    }

    [[nodiscard]] float Alpha(const AnimationGraphNode& node) {
        const float alpha = Read(node.alphaParameter, node.value);
        // A ragdoll that is writing this skeleton's pose takes the IK's place by its own weight.
        const float ragdollFade =
            m_skeleton != nullptr && std::isfinite(m_skeleton->ragdollWeight)
                ? 1.0F - std::clamp(m_skeleton->ragdollWeight, 0.0F, 1.0F)
                : 1.0F;
        return std::isfinite(alpha) ? std::clamp(alpha, 0.0F, 1.0F) * ragdollFade : 0.0F;
    }

    /// The point an IK or a Look At aims at, in the skeleton's space; none when its source has none.
    [[nodiscard]] std::optional<Math::Vector3> Target(const AnimationGraphNode& node, const std::vector<GlobalPose>& globals) {
        switch (node.targetSource) {
            case AnimationGraphTargetSource::Fixed: return node.target;
            case AnimationGraphTargetSource::Parameter: {
                const AnimationParameter* const parameter = FindParameter(node.parameter);
                if (parameter != nullptr && parameter->type == AnimationParameterType::Vector3) {
                    return parameter->vector;
                }
                return std::nullopt;
            }
            case AnimationGraphTargetSource::Object:
                for (const auto& [id, point] : m_tree.resolvedObjectTargets) {
                    if (id == node.id && Math::IsFinite(point)) return point;
                }
                return std::nullopt;
            case AnimationGraphTargetSource::Bone:
                if (const std::optional<std::size_t> bone = BoneIndex(node.targetBone); bone.has_value() && *bone < globals.size()) {
                    return globals[*bone].position;
                }
                return std::nullopt;
        }
        return std::nullopt;
    }

    /// The input with a two-bone chain bent so its tip reaches the effector.
    [[nodiscard]] Result EvaluateTwoBoneIK(const AnimationGraphNode& node, const float deltaSeconds, const float weight,
                                                 const std::optional<float> phase) {
        Result result = EvaluatePoseInput(node, deltaSeconds, weight, phase);
        const float alpha = Alpha(node);
        if (!result.pose.has_value() || m_skeleton == nullptr || node.bones.size() != 3U || !(alpha > 0.0F) ||
            result.pose->size() != m_skeleton->bones.size()) {
            return result;
        }
        const std::optional<std::size_t> root = BoneIndex(node.bones[0]);
        const std::optional<std::size_t> middle = BoneIndex(node.bones[1]);
        const std::optional<std::size_t> tip = BoneIndex(node.bones[2]);
        if (!root.has_value() || !middle.has_value() || !tip.has_value() || *root == *middle || *middle == *tip) {
            return result;
        }
        Channels& pose = *result.pose;
        const std::vector<GlobalPose> globals = Globals(pose);
        const std::optional<Math::Vector3> target = Target(node, globals);
        if (!target.has_value()) {
            return result;
        }
        TwoBoneIKChain chain;
        chain.root = globals[*root].position;
        chain.middle = globals[*middle].position;
        chain.end = globals[*tip].position;
        chain.parentRotation = ParentRotation(globals, *root);
        chain.rootRotation = globals[*root].rotation;
        chain.middleRotation = globals[*middle].rotation;
        // No pole: the chain keeps bending the way the pose bends it.
        Math::Vector3 pole = node.pole;
        if (Math::LengthSquared(pole) < 1.0e-8F) {
            pole = chain.middle - (chain.root + chain.end) * 0.5F;
        }
        const std::optional<TwoBoneIKSolution> solution = SolveTwoBoneIK(chain, *target, pole);
        if (!solution.has_value()) {
            return result;
        }
        Math::Quaternion blended{};
        if (TryBlendTwoBoneIKRotation(pose[*root].rotation, solution->rootLocalRotation, alpha, blended)) {
            pose[*root].rotation = blended;
        }
        if (TryBlendTwoBoneIKRotation(pose[*middle].rotation, solution->middleLocalRotation, alpha, blended)) {
            pose[*middle].rotation = blended;
        }
        return result;
    }

    /// The input with one bone moved, turned and scaled.
    [[nodiscard]] Result EvaluateModifyBone(const AnimationGraphNode& node, const float deltaSeconds, const float weight,
                                                  const std::optional<float> phase) {
        Result result = EvaluatePoseInput(node, deltaSeconds, weight, phase);
        const float alpha = Alpha(node);
        if (!result.pose.has_value() || node.bones.empty() || !(alpha > 0.0F)) {
            return result;
        }
        // On a skeleton the named bone; on an object its one transform.
        std::size_t bone = 0U;
        if (m_skeleton != nullptr) {
            const std::optional<std::size_t> found = BoneIndex(node.bones.front());
            if (!found.has_value() || *found >= result.pose->size()) {
                return result;
            }
            bone = *found;
        }
        constexpr float kRadians = 3.14159265358979F / 180.0F;
        Math::Quaternion turn{};
        if (!Math::TryMakeEuler(node.rotationDegrees * kRadians, turn)) {
            turn = Math::Quaternion{};
        }
        Channels& pose = *result.pose;
        const Pose local = pose[bone];
        Pose wanted = local;
        const bool replace = node.modifyMode == AnimationBoneModifyMode::Replace;
        if (node.space == AnimationBoneSpace::Local || m_skeleton == nullptr) {
            wanted.position = replace ? node.target : local.position + node.target;
            wanted.rotation = replace ? turn : Math::Multiply(turn, local.rotation);
            wanted.scale = replace ? node.boneScale
                                   : Math::Vector3{local.scale.x * node.boneScale.x, local.scale.y * node.boneScale.y,
                                                      local.scale.z * node.boneScale.z};
        } else {
            // In the skeleton's space, then back into the parent's.
            const std::vector<GlobalPose> globals = Globals(pose);
            const GlobalPose& now = globals[bone];
            const std::int32_t parent = m_skeleton->bones[bone].parentIndex;
            const GlobalPose up = parent >= 0 && static_cast<std::size_t>(parent) < globals.size() ? globals[static_cast<std::size_t>(parent)]
                                                                                                      : GlobalPose{};
            const Math::Vector3 position = replace ? node.target : now.position + node.target;
            const Math::Quaternion rotation = replace ? turn : Math::Multiply(turn, now.rotation);
            const Math::Quaternion inverseUp = InverseOrIdentity(up.rotation);
            const Math::Vector3 back = Math::RotateVector(inverseUp, position - up.position);
            const auto safe = [](const float value) { return std::abs(value) > 1.0e-6F ? value : 1.0F; };
            wanted.position = Math::Vector3{back.x / safe(up.scale.x), back.y / safe(up.scale.y), back.z / safe(up.scale.z)};
            wanted.rotation = Math::Multiply(inverseUp, rotation);
            wanted.scale = replace ? node.boneScale
                                   : Math::Vector3{local.scale.x * node.boneScale.x, local.scale.y * node.boneScale.y,
                                                      local.scale.z * node.boneScale.z};
        }
        pose[bone] = MixPose(local, wanted, alpha);
        return result;
    }

    // Look At's first bone is the head. Optional ancestors after it share large yaw turns.
    // The planted turn begins unwinding before the target crosses directly behind.
    static float SteerLookAtYaw(AnimationLookAtSteeringState& state, const float rawYaw,
                                const float maxYaw, const float deltaSeconds) {
        constexpr float toRadians = 3.14159265358979F / 180.0F;
        constexpr float rearStart = 150.0F * toRadians;
        constexpr float rearNeutral = 179.0F * toRadians;
        constexpr float maxSpeed = 150.0F * toRadians;
        constexpr float acceleration = 900.0F * toRadians;
        const float magnitude = std::abs(rawYaw);
        const float approach = std::clamp((magnitude - rearStart) / (rearNeutral - rearStart), 0.0F, 1.0F);
        // Smoothly fade each side to the same forward pose. A small neutral band
        // absorbs atan2 sign jitter without latching the pose on either shoulder.
        const float rearWeight = 1.0F - approach * approach * (3.0F - 2.0F * approach);
        const float desired = std::copysign(std::min(magnitude, maxYaw) * rearWeight, rawYaw);
        const bool inRearApproach = magnitude > rearStart;
        if (!state.initialized) {
            state.initialized = true;
            state.inRearApproach = inRearApproach;
            state.yaw = desired;
            return state.yaw;
        }
        const float yawChange = std::abs(desired - state.yaw);
        const bool largeEdit = yawChange > 90.0F * toRadians;
        const bool needsTransition = state.transitioning || largeEdit ||
            ((inRearApproach || state.inRearApproach) && deltaSeconds > 0.0F &&
             yawChange > maxSpeed * std::min(deltaSeconds, 0.1F));
        if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0F) {
            return state.yaw;
        }
        if (deltaSeconds == 0.0F) {
            // A held editor pose can show a small target drag without advancing
            // an ongoing turn or jumping across the front for a large edit.
            return needsTransition ? state.yaw : desired;
        }
        state.inRearApproach = inRearApproach;
        if (!needsTransition) {
            state.yaw = desired;
            return state.yaw;
        }
        state.transitioning = true;
        // Integrate in bounded substeps; a slow frame can't teleport the look to the other side.
        float remaining = std::min(deltaSeconds, 0.1F);
        while (remaining > 0.0F) {
            const float dt = std::min(remaining, 1.0F / 120.0F);
            remaining -= dt;
            const float error = desired - state.yaw;
            if (std::abs(error) < 1.0e-5F) {
                state.transitioning = false;
                state.yaw = desired;
                state.velocity = 0.0F;
                break;
            }
            const float brakingSpeed = std::sqrt(2.0F * acceleration * std::abs(error));
            const float goalVelocity = std::copysign(std::min(maxSpeed, brakingSpeed), error);
            state.velocity += std::clamp(goalVelocity - state.velocity, -acceleration * dt, acceleration * dt);
            const float step = state.velocity * dt;
            if (std::signbit(step) == std::signbit(error) && std::abs(step) >= std::abs(error)) {
                state.transitioning = false;
                state.yaw = desired;
                state.velocity = 0.0F;
                break;
            }
            const float next = state.yaw + step;
            state.yaw = std::clamp(next, -maxYaw, maxYaw);
            if (state.yaw != next) {
                state.velocity = 0.0F;
            }
        }
        return state.yaw;
    }

    // The existing graph bone list keeps single-bone assets and serialization unchanged.
    bool ApplyLookAtSpine(const AnimationGraphNode& node, AnimationLookAtSteeringState& steering,
                         const std::size_t head, const float alpha, const float deltaSeconds,
                         Math::Vector3& target, const Math::Vector3 localAim,
                         const std::vector<GlobalPose>& globals, Channels& pose) const {
        if (node.bones.size() < 2U) {
            steering = {};
            return false;
        }
        const auto parent = [&](const std::size_t bone) {
            const auto index = m_skeleton->bones[bone].parentIndex;
            return index >= 0 && static_cast<std::size_t>(index) < bone ? static_cast<std::size_t>(index) : pose.size();
        };
        const auto ancestorOf = [&](const std::size_t upstream, std::size_t bone) {
            while (bone < pose.size()) {
                if (bone == upstream) {
                    return true;
                }
                bone = parent(bone);
            }
            return false;
        };
        const auto isBodyPivot = [&](const std::size_t bone) {
            if (parent(bone) == pose.size()) {
                return true; // Never turn the skeleton root as part of a look.
            }
            std::string_view name = m_skeleton->bones[bone].name;
            if (const auto separator = name.find_last_of(":|"); separator != std::string_view::npos) {
                name.remove_prefix(separator + 1U);
            }
            const auto equals = [&](const std::string_view token) {
                return std::ranges::equal(name, token, [](const char left, const char right) {
                    return std::tolower(static_cast<unsigned char>(left)) == right;
                });
            };
            return equals("hips") || equals("hip") || equals("pelvis") || equals("root");
        };
        std::array<std::size_t, 8> chain{};
        std::size_t count = 0;
        const auto targetBone = node.targetSource == AnimationGraphTargetSource::Bone ? BoneIndex(node.targetBone)
                                                                                       : std::nullopt;
        for (std::size_t i = 1; i < node.bones.size() && count < chain.size(); ++i) {
            const auto bone = BoneIndex(node.bones[i]);
            if (!bone || *bone == head || isBodyPivot(*bone) || !ancestorOf(*bone, head) ||
                std::find(chain.begin(), chain.begin() + count, *bone) != chain.begin() + count) {
                continue;
            }
            // A target under the driven chain would move with the aim; leave this Look At unassisted.
            if (targetBone && ancestorOf(*bone, *targetBone)) {
                steering = {};
                return false;
            }
            chain[count++] = *bone;
        }
        if (count == 0U) {
            steering = {};
            return false;
        }
        // Ancestors are laid out parents first, regardless of authoring order.
        std::sort(chain.begin(), chain.begin() + count);
        const auto upVector = globals[head].position - globals[chain.front()].position;
        if (!Math::IsFinite(upVector) || Math::LengthSquared(upVector) < 1.0e-8F) {
            steering = {};
            return false;
        }
        const auto up = Math::Normalize(upVector);
        const auto flatten = [&](const Math::Vector3 v) { return v - up * Math::Dot(up, v); };
        const auto from = flatten(Math::RotateVector(globals[head].rotation, localAim));
        const auto toward = flatten(target - globals[head].position);
        if (!Math::IsFinite(from) || !Math::IsFinite(toward) ||
            Math::LengthSquared(from) < 1.0e-8F || Math::LengthSquared(toward) < 1.0e-8F) {
            return false; // vertical aim has no meaningful yaw; retain the previous side
        }
        const auto f = Math::Normalize(from), t = Math::Normalize(toward);
        const float rawYaw = std::atan2(Math::Dot(up, Math::Cross(f, t)), Math::Dot(f, t));
        constexpr float radians = 3.14159265358979F / 180.0F;
        constexpr float assistStart = 45.0F * radians;
        const float budget = std::min(45.0F, 15.0F * static_cast<float>(count)) * radians;
        // Match the useful yaw range of this chain, rather than starting the
        // rear return with the head and torso still pinned at their limits.
        const float maxYaw = 75.0F * radians + budget;
        const float yaw = SteerLookAtYaw(steering, rawYaw, maxYaw, deltaSeconds);
        if (std::abs(yaw - rawYaw) > 1.0e-5F) {
            // Both head and spine consume the same steered target. Keep the source height
            // and horizontal range, but turn its azimuth through the front during a side change.
            const auto across = Math::Cross(up, f);
            const auto horizontal = (f * std::cos(yaw) + across * std::sin(yaw)) * Math::Length(toward);
            target = globals[head].position + horizontal + up * Math::Dot(up, target - globals[head].position);
        }
        const float excess = std::abs(yaw) - assistStart;
        if (!(excess > 0.0F)) {
            return false;
        }
        // Let the neck handle most of the initial turn. Budget the spine as a chain
        // rather than dumping the remaining yaw into the torso or a lone joint.
        // Reach full spine twist at the yaw limit, with no flat stretch at
        // the top: backing off the yaw should also start unwinding the torso.
        const float shareOfBudget = std::clamp(excess / (maxYaw - assistStart), 0.0F, 1.0F);
        const float total = std::copysign(budget * shareOfBudget, yaw) * alpha;
        const float weightSum = static_cast<float>(count * (count + 1U)) * 0.5F;
        for (std::size_t i = 0U; i < count; ++i) {
            const auto bone = chain[i];
            // All preceding twists use the same skeleton-space axis, so they leave that axis invariant.
            const auto localUp = Math::RotateVector(InverseOrIdentity(ParentRotation(globals, bone)), up);
            const float lag = count > 1U
                ? 12.0F * radians * static_cast<float>(count - 1U - i) / static_cast<float>(count - 1U) : 0.0F;
            const float blend = std::clamp((excess - lag) / (20.0F * radians), 0.0F, 1.0F);
            const float share = (blend * blend * (3.0F - 2.0F * blend)) * static_cast<float>(i + 1U) / weightSum;
            Math::Quaternion twist{};
            if (share > 0.0F && Math::TryMakeAxisAngle(localUp, total * share, twist)) {
                pose[bone].rotation = Math::Multiply(twist, pose[bone].rotation);
            }
        }
        return true;
    }

    /// An optional visual pose layer. Follow only the head turn that is not already
    /// inherited from the shoulder's animated parents, and never replace a clip's local pose.
    void ApplyShoulderFollow(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                             std::size_t head, Math::Vector3 axis, float dt,
                             const std::vector<GlobalPose>& base, Channels& pose) const {
        if (!node.shoulderFollow || base.empty()) {
            state.shoulderFollowAngles = {};
            state.shoulderFollowNames = {};
            return;
        }
        const auto final = Globals(pose);
        const auto parent = [&](std::size_t bone) {
            const auto p = m_skeleton->bones[bone].parentIndex;
            return p >= 0 && static_cast<std::size_t>(p) < bone ? static_cast<std::size_t>(p) : pose.size();
        };
        const auto ancestor = [&](std::size_t a, std::size_t b) {
            while (b < pose.size()) {
                if (a == b) return true;
                b = parent(b);
            }
            return false;
        };
        const auto sharesTorso = [&](std::size_t shoulder) {
            for (std::size_t a = parent(head); a < pose.size() && parent(a) < pose.size(); a = parent(a))
                if (ancestor(a, shoulder)) return true;
            return false;
        };
        Math::Vector3 up{0.F, 1.F, 0.F};
        for (std::size_t i = node.bones.size(); i > 1U; --i) {
            const auto b = BoneIndex(node.bones[i-1]);
            if (!b || *b == head || !ancestor(*b,head)) continue;
            const auto v = base[head].position - base[*b].position;
            if (Math::LengthSquared(v) > 1.0e-8F) { up = Math::Normalize(v); break; }
        }
        const auto flatten = [&](Math::Vector3 v) { return v - up * Math::Dot(up,v); };
        const auto baseForward = Math::Normalize(Math::RotateVector(base[head].rotation,axis));
        const auto finalForward = Math::Normalize(Math::RotateVector(final[head].rotation,axis));
        constexpr float rad = 3.14159265358979F / 180.F;
        const auto left = BoneIndex(node.shoulderBones[0]);
        const auto right = BoneIndex(node.shoulderBones[1]);
        const bool overlap = left && right && (ancestor(*left,*right) || ancestor(*right,*left));
        for (std::size_t slot=0; slot<node.shoulderBones.size(); ++slot) {
            auto& filtered = state.shoulderFollowAngles[slot];
            if (state.shoulderFollowNames[slot] != node.shoulderBones[slot]) {
                filtered = {};
                state.shoulderFollowNames[slot] = node.shoulderBones[slot];
            }
            const auto bone = BoneIndex(node.shoulderBones[slot]);
            if (!bone || node.shoulderBones[slot].empty() || parent(*bone) == pose.size() ||
                ancestor(*bone,head) || ancestor(head,*bone) || !sharesTorso(*bone) || overlap) {
                filtered = {};
                continue;
            }
            const auto parentDelta = Math::Multiply(ParentRotation(final,*bone),
                                                     InverseOrIdentity(ParentRotation(base,*bone)));
            const auto inherited = Math::Normalize(Math::RotateVector(parentDelta,baseForward));
            const auto a = flatten(inherited), b = flatten(finalForward);
            float yaw = 0.F;
            if (Math::LengthSquared(a) > 1e-8F && Math::LengthSquared(b) > 1e-8F)
                yaw = std::atan2(Math::Dot(up,Math::Cross(Math::Normalize(a),Math::Normalize(b))),
                                 Math::Dot(Math::Normalize(a),Math::Normalize(b)));
            const float pitch = std::asin(std::clamp(Math::Dot(up,finalForward),-1.F,1.F)) -
                                std::asin(std::clamp(Math::Dot(up,inherited),-1.F,1.F));
            const float yawLimit = node.shoulderYawLimit*rad, pitchLimit = node.shoulderPitchLimit*rad;
            const float wantYaw = node.shoulderFollowYaw ? std::clamp(yaw*node.shoulderYawWeight,-yawLimit,yawLimit) : 0.F;
            const float wantPitch = node.shoulderFollowPitch ? std::clamp(pitch*node.shoulderPitchWeight,-pitchLimit,pitchLimit) : 0.F;
            const float blend = node.shoulderSmoothness <= 0.F ? 1.F :
                1.F-std::exp(-std::max(0.F,std::isfinite(dt)?dt:0.F)/node.shoulderSmoothness);
            filtered.x = std::clamp(filtered.x+(wantYaw-filtered.x)*blend,-yawLimit,yawLimit);
            filtered.y = std::clamp(filtered.y+(wantPitch-filtered.y)*blend,-pitchLimit,pitchLimit);
            if (Math::LengthSquared(a) < 1.0e-8F) continue;
            Math::Quaternion y{}, p{};
            if (!Math::TryMakeAxisAngle(up,filtered.x,y)) continue;
            const auto lateral = Math::Normalize(Math::Cross(up,Math::RotateVector(y,Math::Normalize(a))));
            if (!Math::TryMakeAxisAngle(lateral,-filtered.y,p)) continue;
            const auto localDelta = Math::Multiply(InverseOrIdentity(ParentRotation(final,*bone)),
                Math::Multiply(Math::Multiply(p,y),ParentRotation(final,*bone)));
            pose[*bone].rotation = Math::Multiply(localDelta,pose[*bone].rotation);
        }
    }

    /// Dual-input visual pose stage: independently sample the locomotion pose and authored reference.
    /// The reference contributes no root motion or notifications; unrelated joints keep their incoming
    /// channels. An optional independent object frame supplies a scene-space animation reference.
    [[nodiscard]] Result EvaluateAdaptiveBodyStabilizer(const AnimationGraphNode& node, AnimationGraphNodeState& state,
        float deltaSeconds, float weight, const std::optional<float> phase) {
        namespace Adaptive = AdaptiveBodyPose;
        Result base = EvaluateInput(node, 0U, deltaSeconds, weight, phase);
        // Keep the second input's clock alive with no event ownership.
        const Result reference = EvaluateInput(node, 1U, deltaSeconds, 0.F, node.sync && !phase ? base.phase : phase);
        const float alpha = Alpha(node);
        const auto fail = [&]() -> Result { state.adaptiveInfluence = 0.F; return std::move(base); };
        if (!node.stabilizerEnabled || !(alpha > 0.F) || !(weight > 0.F) || m_collectSocket ||
            !m_mixer.animatePosition || !m_mixer.animateRotation || !m_skeleton || !base.pose || !reference.pose ||
            !std::isfinite(m_skeleton->ragdollWeight) || m_skeleton->ragdollWeight > 0.F ||
            base.pose->size()!=m_skeleton->bones.size() || reference.pose->size()!=m_skeleton->bones.size() ||
            !std::isfinite(deltaSeconds) || deltaSeconds < 0.F || deltaSeconds > .25F) return fail();

        const auto& bones=m_skeleton->bones;
        std::array<std::size_t,Adaptive::Count> indices{};
        // Exact, unique FPS-V2 names. An explicitly mapped or incompatible different rig must not
        // silently choose a similarly named joint. Helper joints between mapped nodes are allowed.
        if (!node.bones.empty() && node.bones.size()!=Adaptive::Count) return fail();
        for (std::size_t j=0;j<indices.size();++j) {
            const std::string_view name=node.bones.empty()?Adaptive::kNames[j]:std::string_view(node.bones[j]);
            std::optional<std::size_t> found;
            for (std::size_t i=0;i<bones.size();++i) if (bones[i].name==name) {
                if (found) return fail();
                found=i;
            }
            if (!found || std::find(indices.begin(),indices.begin()+j,*found)!=indices.begin()+j) return fail();
            indices[j]=*found;
        }
        constexpr std::array<std::size_t,Adaptive::Count> namedParent{
            Adaptive::Hips,Adaptive::Hips,Adaptive::S1,Adaptive::S2,Adaptive::S3,Adaptive::S4,
            Adaptive::S5,Adaptive::LC,Adaptive::LU,Adaptive::LF,
            Adaptive::S5,Adaptive::RC,Adaptive::RU,Adaptive::RF,
            Adaptive::S5,Adaptive::Neck1,Adaptive::Neck2};
        for (std::size_t j=1;j<indices.size();++j) {
            auto parent=bones[indices[j]].parentIndex;
            bool found=false;
            for (std::size_t n=0;n<bones.size() && parent>=0 && static_cast<std::size_t>(parent)<bones.size();++n) {
                if (static_cast<std::size_t>(parent)==indices[namedParent[j]]) { found=true; break; }
                if (std::ranges::find(indices,static_cast<std::size_t>(parent))!=indices.end()) break;
                parent=bones[static_cast<std::size_t>(parent)].parentIndex;
            }
            if (!found) return fail();
        }
        for (std::size_t i=0;i<bones.size();++i)
            if (bones[i].parentIndex>=0 && static_cast<std::size_t>(bones[i].parentIndex)>=i) return fail();

        const auto baseGlobals=Globals(*base.pose), refGlobals=Globals(*reference.pose);
        Adaptive::Pose baseFrames{}, refFrames{};
        for (std::size_t j=0;j<indices.size();++j) {
            const auto i=indices[j];
            const auto& a=baseGlobals[i]; const auto& b=refGlobals[i];
            baseFrames[j]={a.position,a.rotation,a.scale};
            refFrames[j]={b.position,b.rotation,b.scale};
        }
        Math::Quaternion rotation{};
        constexpr float radians=std::numbers::pi_v<float>/180.F;
        if (!Math::TryMakeEuler(node.rotationDegrees*radians,rotation)) return fail();
        Adaptive::Frame correction{node.target,rotation};
        if (node.targetSource==AnimationGraphTargetSource::Object) {
            const auto frame=std::ranges::find(m_tree.resolvedPoseFrames,node.id,
                &AnimationGraphComponent::ResolvedPoseFrame::id);
            if (frame==m_tree.resolvedPoseFrames.end()) return fail();
            const auto i=BoneIndex(node.targetBone.empty()?std::string(Adaptive::kNames[Adaptive::Head]):node.targetBone);
            if (!i || *i>=refGlobals.size()) return fail();
            const auto& authored=refGlobals[*i];
            const Adaptive::Frame authoredFrame{authored.position,authored.rotation,authored.scale};
            if (!Adaptive::Rigid(authoredFrame)) return fail();
            correction=Adaptive::Compose(Adaptive::Compose({frame->position,frame->rotation},correction),
                                         Adaptive::Inverse(authoredFrame));
        }
        const float desired=std::clamp(node.valueY,0.F,1.F);
        // The authored blend is stateful per node; a zero half-life is immediate.
        const float mix=node.smoothingSeconds>0.F ?
            1.F-std::exp2(-deltaSeconds/node.smoothingSeconds) : 1.F;
        const float influence=state.adaptiveInfluence+(desired-state.adaptiveInfluence)*mix;
        const auto solved=Adaptive::Solve(baseFrames,refFrames,correction,influence);
        if (!solved) return fail();

        Channels staged=*base.pose;
        // Convert solved component frames back to local space in topological order, including
        // intermediate helper joints. Unsampled bones retain their original local transform.
        std::vector<GlobalPose> globals(staged.size());
        for (std::size_t i=0;i<staged.size();++i) {
            const auto parent=bones[i].parentIndex;
            const GlobalPose up=parent>=0?globals[static_cast<std::size_t>(parent)]:GlobalPose{};
            const auto found=std::ranges::find(indices,i);
            if (found!=indices.end() && found!=indices.begin()) {
                const std::size_t j=static_cast<std::size_t>(found-indices.begin());
                const auto& pose=solved->pose[j];
                Math::Quaternion inverse{}, local{};
                if (!Math::TryInverse(up.rotation,inverse) ||
                    !Math::TryNormalize(Math::Multiply(inverse,pose.rotation),local) ||
                    std::abs(up.scale.x)<1.e-6F || std::abs(up.scale.y)<1.e-6F || std::abs(up.scale.z)<1.e-6F) return fail();
                const auto delta=Math::RotateVector(inverse,pose.position-up.position);
                const Math::Vector3 pos{delta.x/up.scale.x,delta.y/up.scale.y,delta.z/up.scale.z};
                if (!Math::IsFinite(pos)) return fail();
                auto& old=staged[i];
                old.position=Lerp(old.position,pos,alpha);
                old.rotation=Slerp(old.rotation,local,alpha);
            }
            const auto& current=staged[i];
            const auto translated=up.position+Math::RotateVector(up.rotation,up.scale*current.position);
            globals[i]={translated,Math::Multiply(up.rotation,current.rotation),up.scale*current.scale};
            if (!Math::IsFinite(globals[i].position) || !Math::IsFinite(globals[i].rotation)) return fail();
        }
        state.adaptiveInfluence=influence;
        const auto output=std::ranges::find(m_tree.nodes,Kind::Output,&AnimationGraphNode::kind);
        if (m_liveOwner!=kInvalidEntity && output!=m_tree.nodes.end() &&
            output->inputs.size()==1U && output->inputs.front()==node.id) {
            m_tree.adaptivePoseNode=node.id;
            m_tree.adaptivePoseSkeletonAsset=m_skeleton->skeletonAssetPath;
            for (std::size_t j=1;j<indices.size();++j) {
                const auto i=indices[j];
                const auto& joint=staged[i];
                m_tree.adaptivePoseChannels.push_back({static_cast<std::uint32_t>(i),bones[i].name,bones[i].parentIndex,
                    joint.position,joint.rotation});
            }
        }
        base.pose=std::move(staged);
        return base;
    }

    /// Optional proximal correction of an explicitly selected animation input, before unrelated gesture layers.
    [[nodiscard]] Result EvaluateBodyStabilizer(const AnimationGraphNode& node, AnimationGraphNodeState& state,
        float deltaSeconds, float weight, const std::optional<float> phase) {
        Result result = EvaluateInput(node, 0U, deltaSeconds, weight, phase);
        const auto reset = [&] {
            state.stabilizedBones.clear();
            state.stabilizerSelection.clear();
            state.stabilizerArmChain = false;
            state.stabilizerArmBones = {};
            state.stabilizerArmIndices = {};
            state.stabilizerArmTopology.clear();
            state.stabilizerSkeletonSize = 0U;
            state.stabilizerSkeletonAsset.clear();
        };
        const float strength = Read(node.alphaParameter, node.value);
        if (!node.stabilizerEnabled || !m_mixer.animateRotation || !m_skeleton || !result.pose ||
            result.pose->size() != m_skeleton->bones.size() || m_skeleton->ragdollWeight > 0.0F ||
            (!node.stabilizerArmChain && node.bones.empty()) || !std::isfinite(strength) || strength <= 0.0F || weight <= 0.0F ||
            node.smoothingSeconds <= 0.0F || !std::isfinite(node.smoothingSeconds) ||
            node.clampDegrees <= 0.0F || !std::isfinite(node.clampDegrees) ||
            deltaSeconds <= 0.0F || deltaSeconds > 0.25F) {
            reset();
            return result;
        }
        const auto& bones = m_skeleton->bones;
        auto& pose = *result.pose;
        bool changed = state.stabilizerSelection != node.bones ||
            state.stabilizerArmChain != node.stabilizerArmChain ||
            state.stabilizerArmBones != node.stabilizerArmBones ||
            state.stabilizerSkeletonSize != bones.size() ||
            state.stabilizerSkeletonAsset != m_skeleton->skeletonAssetPath;
        if (!changed) for (const auto& old : state.stabilizedBones) {
            if (old.index >= bones.size() || bones[old.index].name != old.name ||
                bones[old.index].localRotation != old.restRotation) {
                changed = true;
                break;
            }
        }
        if (node.stabilizerArmChain && !changed) {
            changed = state.stabilizedBones.empty();
            for (std::size_t slot=0U; !changed && slot<node.stabilizerArmBones.size(); ++slot) {
                if (node.stabilizerArmBones[slot].empty()) continue;
                const auto index = state.stabilizerArmIndices[slot];
                changed = index >= bones.size() || bones[index].name != node.stabilizerArmBones[slot];
            }
            for (const auto& [index,parent] : state.stabilizerArmTopology)
                if (index >= bones.size() || bones[index].parentIndex != parent) { changed = true; break; }
        }
        if (changed) {
            reset();
            state.stabilizerSelection = node.bones;
            state.stabilizerArmChain = node.stabilizerArmChain;
            state.stabilizerArmBones = node.stabilizerArmBones;
            state.stabilizerSkeletonSize = bones.size();
            state.stabilizerSkeletonAsset = m_skeleton->skeletonAssetPath;
            if (!node.stabilizerArmChain) {
                for (const auto& name : node.bones) {
                    const auto index = BoneIndex(name);
                    if (!index || bones[*index].parentIndex < 0) continue;
                    Math::Quaternion q{};
                    if (!Math::TryNormalize(pose[*index].rotation, q)) continue;
                    state.stabilizedBones.push_back({name, static_cast<std::uint32_t>(*index),
                        bones[*index].localRotation, q});
                }
                return result;
            }
            const auto exactBone = [&](const std::string& name) -> std::optional<std::size_t> {
                std::optional<std::size_t> found;
                for (std::size_t i=0U; i<bones.size(); ++i) if (bones[i].name == name) {
                    if (found) return std::nullopt;
                    found = i;
                }
                return found;
            };
            std::array<std::vector<std::size_t>,2> ancestry;
            std::array<std::optional<std::size_t>,2> roots;
            for (std::size_t arm=0U; arm<2U; ++arm) {
                const auto& startName = node.stabilizerArmBones[arm*2U];
                const auto& endName = node.stabilizerArmBones[arm*2U+1U];
                if (startName.empty() && endName.empty()) continue;
                const auto start = exactBone(startName), end = exactBone(endName);
                if (startName.empty() || endName.empty() || !start || !end || start == end || bones[*start].parentIndex < 0) {
                    reset(); return result;
                }
                roots[arm] = start;
                state.stabilizerArmIndices[arm*2U] = *start;
                state.stabilizerArmIndices[arm*2U+1U] = *end;
                auto index = *end;
                for (std::size_t step=0U; ; ++step) {
                    if (step >= bones.size() || index >= bones.size()) { reset(); return result; }
                    const auto parent = bones[index].parentIndex;
                    ancestry[arm].push_back(index);
                    state.stabilizerArmTopology.emplace_back(index,parent);
                    if (parent == -1) break;
                    if (parent < 0) { reset(); return result; }
                    index = static_cast<std::size_t>(parent);
                }
                if (std::ranges::find(ancestry[arm],*start) == ancestry[arm].end()) { reset(); return result; }
                Math::Quaternion parent{}, q{};
                if (!AnimationParentRotation(bones,pose,*start,parent) ||
                    !Math::TryNormalize(Math::Multiply(parent,pose[*start].rotation),q)) { reset(); return result; }
                state.stabilizedBones.push_back({startName,static_cast<std::uint32_t>(*start), bones[*start].localRotation,q});
            }
            if (roots[0] && roots[1] &&
                (std::ranges::find(ancestry[0],*roots[1]) != ancestry[0].end() ||
                 std::ranges::find(ancestry[1],*roots[0]) != ancestry[1].end())) { reset(); return result; }
            return result; // first sample is unchanged
        }
        if (!node.stabilizerArmChain) {
            for (auto& filter : state.stabilizedBones) {
                auto& joint = pose[filter.index];
                Math::Quaternion out{};
                if (SmoothAnimationRotation(joint.rotation, filter.filtered, deltaSeconds, strength,
                        node.smoothingSeconds, node.clampDegrees, out)) joint.rotation=out;
            }
            return result;
        }
        // Stage both proximal corrections before changing either arm; no child-local edits.
        std::array<Math::Quaternion,2> corrected{};
        if (state.stabilizedBones.size()>corrected.size()) { reset(); return result; }
        for (std::size_t i=0U; i<state.stabilizedBones.size(); ++i) {
            auto& f=state.stabilizedBones[i];
            Math::Quaternion parent{}, inverse{}, incoming{}, out{};
            if (!AnimationParentRotation(bones,pose,f.index,parent) || !Math::TryInverse(parent,inverse) ||
                !Math::TryNormalize(Math::Multiply(parent,pose[f.index].rotation),incoming) ||
                !SmoothAnimationRotation(incoming,f.filtered,deltaSeconds,strength,node.smoothingSeconds,node.clampDegrees,out) ||
                !Math::TryNormalize(Math::Multiply(inverse,out),corrected[i])) { reset(); return result; }
        }
        for (std::size_t i=0U; i<state.stabilizedBones.size(); ++i)
            pose[state.stabilizedBones[i].index].rotation=corrected[i];
        return result;
    }

    [[nodiscard]] Result EvaluateLookAt(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                                        const float deltaSeconds, const float weight, const std::optional<float> phase) {
        Result result = EvaluatePoseInput(node, deltaSeconds, weight, phase);
        result.lookTarget.reset();
        const float alpha = Alpha(node);
        if (!result.pose.has_value() || m_skeleton == nullptr || node.bones.empty() || !(alpha > 0.0F) ||
            result.pose->size() != m_skeleton->bones.size()) {
            state.lookAtSteering = {};
            state.shoulderFollowAngles = {};
            state.shoulderFollowNames = {};
            return result;
        }
        const std::optional<std::size_t> bone = BoneIndex(node.bones.front());
        if (!bone.has_value()) {
            state.lookAtSteering = {};
            state.shoulderFollowAngles = {};
            state.shoulderFollowNames = {};
            return result;
        }
        Channels& pose = *result.pose;
        std::vector<GlobalPose> globals = Globals(pose);
        std::optional<Math::Vector3> target = Target(node, globals);
        if (!target || !Math::IsFinite(*target)) {
            state.lookAtSteering = {};
            state.shoulderFollowAngles = {};
            state.shoulderFollowNames = {};
            return result;
        }
        const Math::Vector3 axis = Math::LengthSquared(node.pole) > 1.0e-8F ? Math::Normalize(node.pole) : Math::Vector3{0.0F, 0.0F, 1.0F};
        const auto targetBone = node.targetSource == AnimationGraphTargetSource::Bone
            ? BoneIndex(node.targetBone) : std::nullopt;
        result.lookTarget = AnimationLookTarget{*target, static_cast<std::int32_t>(*bone),
            targetBone ? static_cast<std::int32_t>(*targetBone) : -1, alpha};
        const std::vector<GlobalPose> shoulderBase = node.shoulderFollow ? globals : std::vector<GlobalPose>{};
        const auto follow = [&] { ApplyShoulderFollow(node,state,*bone,axis,deltaSeconds,shoulderBase,pose); };
        if (ApplyLookAtSpine(node, state.lookAtSteering, *bone, alpha, deltaSeconds, *target, axis, globals, pose)) {
            globals = Globals(pose);
        }
        const GlobalPose& now = globals[*bone];
        const Math::Vector3 toTarget = *target - now.position;
        const Math::Vector3 aim = Math::RotateVector(now.rotation, axis);
        if (Math::LengthSquared(toTarget) < 1.0e-10F || Math::LengthSquared(aim) < 1.0e-10F) {
            follow();
            return result;
        }
        const Math::Vector3 from = Math::Normalize(aim);
        const Math::Vector3 to = Math::Normalize(toTarget);
        Math::Vector3 turnAxis = Math::Cross(from, to);
        float angle = std::acos(std::clamp(Math::Dot(from, to), -1.0F, 1.0F));
        if (Math::LengthSquared(turnAxis) < 1.0e-10F) {
            if (angle < 1.0e-4F) {
                follow();
                return result;   // already looking there
            }
            // Straight behind: turn about any axis across the aim.
            turnAxis = Math::Cross(from, std::abs(from.y) < 0.9F ? Math::Vector3{0.0F, 1.0F, 0.0F} : Math::Vector3{1.0F, 0.0F, 0.0F});
        }
        // Extra spine slots opt into the bounded humanoid profile. A plain Look At
        // keeps its authored clamp for existing graphs and non-humanoid joints.
        const float headLimit = node.bones.size() > 1U ? std::min(node.clampDegrees, 75.0F) : node.clampDegrees;
        angle = std::min(angle, std::max(0.0F, headLimit) * 3.14159265358979F / 180.0F);
        Math::Quaternion delta{};
        if (!Math::TryMakeAxisAngle(Math::Normalize(turnAxis), angle, delta)) {
            follow();
            return result;
        }
        const Math::Quaternion global = Math::Multiply(delta, now.rotation);
        const Math::Quaternion local = Math::Multiply(InverseOrIdentity(ParentRotation(globals, *bone)), global);
        pose[*bone].rotation = Slerp(pose[*bone].rotation, local, alpha);
        follow();
        return result;
    }

    /// The first input while the Bool is true, the second while it is false, faded between.
    [[nodiscard]] Result EvaluateBlendByBool(const AnimationGraphNode& node, AnimationGraphNodeState& state,
                                                   const float deltaSeconds, const float weight, const std::optional<float> phase) {
        const bool on = Read(node.parameter, 0.0F) >= 0.5F;
        float& toward = state.blendAt.x;   // how far toward the first input, 0..1
        if (!state.started) {
            state.started = true;
            toward = on ? 1.0F : 0.0F;
        }
        const float goal = on ? 1.0F : 0.0F;
        const float fade = on ? node.fadeSeconds : node.fadeBackSeconds;
        if (fade <= 0.0F) {
            toward = goal;
        } else {
            const float most = deltaSeconds / fade;
            toward += std::clamp(goal - toward, -most, most);
        }
        toward = std::clamp(toward, 0.0F, 1.0F);
        // A side with no weight is not played: it starts over where it is when it fades back in.
        const Result whenTrue = toward > 0.0F ? EvaluateInput(node, 0U, deltaSeconds, weight * toward, phase) : Result{};
        const Result whenFalse = toward < 1.0F ? EvaluateInput(node, 1U, deltaSeconds, weight * (1.0F - toward), phase) : Result{};
        return Mix(whenFalse, whenTrue, toward);
    }

    AnimationGraphComponent& m_tree;
    const AnimationClipResolver& m_clips;
    const Skeleton3DComponent* m_skeleton = nullptr;
    const AnimationDriverComponent& m_mixer;
    const Entity m_liveOwner;
    const AnimationSceneGripTargetResolver* const m_resolvePrimitive;
    const AnimationGroundFrame* const m_ground;
    const bool m_previewRestPose;
    bool m_collectSocket = false;
    bool m_socketUnsupported = false;
    const CharacterAnimationMotion* m_controllerMotion;
    const Math::Quaternion* m_rigWorldRotation;
    std::unordered_map<std::uint32_t, std::size_t> m_indexById;
    std::unordered_map<const Asset::AnimationClipAsset*,
                       std::unordered_map<std::string_view, const Asset::AnimationAssetBoneTrack*>>
        m_tracks;
    std::vector<std::string> m_events;
    std::unordered_map<std::size_t, std::vector<float>> m_masks;
    std::vector<std::uint8_t> m_visiting;
    std::vector<std::uint8_t> m_resetVisited;
    /// Save Pose results made this step, by node index.
    std::vector<std::optional<Result>> m_poseCache;
};

[[nodiscard]] std::uint64_t ComputeAnimationGraphTopologyHash(const AnimationGraphComponent& tree) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    const auto mix = [&hash](const std::uint64_t value) noexcept {
        hash ^= value;
        hash *= 1099511628211ULL;
    };
    mix(static_cast<std::uint64_t>(tree.nodes.size()));
    for (const AnimationGraphNode& node : tree.nodes) {
        mix(static_cast<std::uint64_t>(node.id));
        mix(static_cast<std::uint64_t>(node.kind));
        mix(static_cast<std::uint64_t>(node.entryState));
        mix(static_cast<std::uint64_t>(node.inputs.size()));
        for (const std::uint32_t input : node.inputs) {
            mix(static_cast<std::uint64_t>(input));
        }
    }
    return hash == 0U ? 1U : hash;
}

/// Runs one step: shape check, evaluation, and the tree's per-step outputs. The pose, or nothing.
[[nodiscard]] std::optional<Channels> RunTree(AnimationGraphComponent& tree, const AnimationClipResolver& clips,
                                                    const float deltaSeconds, const Skeleton3DComponent* skeleton,
                                                    const AnimationDriverComponent& mixer, const Entity liveOwner,
                                                    const AnimationSceneGripTargetResolver* resolvePrimitive = nullptr,
                                                    const AnimationGroundFrame* ground = nullptr,
                                                    const bool previewRestPose = false,
                                                    const CharacterAnimationMotion* motion = nullptr,
                                                    const Math::Quaternion* rigRotation = nullptr) {
    tree.socketTracks.clear();
    tree.socketSource = kInvalidEntity;
    tree.adaptivePoseChannels.clear();
    tree.adaptivePoseSource=kInvalidEntity;
    tree.adaptivePoseNode=0U;
    tree.adaptivePoseSkeletonAsset.clear();
    tree.socketAnimatePosition = false;
    tree.socketAnimateRotation = false;
    tree.socketAnimateScale = false;
    tree.rootMotionDelta = Math::Vector3{};
    tree.rootWarp = {};
    if (!motion || !motion->grounded || liveOwner==kInvalidEntity) tree.swingFloor={};
    else if (std::ranges::none_of(tree.nodes,HasAnimationTrajectoryWire)) tree.swingFloor={};
    tree.firedEvents.clear();
    tree.slotUsed = false;
    if (!mixer.active || !std::isfinite(deltaSeconds) || deltaSeconds < 0.0F) {
        for (auto& state : tree.nodeStates) {
            state.stabilizedBones.clear();
            state.stabilizerSelection.clear();
            state.adaptiveInfluence=0.F;
        }
        return std::nullopt;
    }
    const std::uint64_t topologyHash = ComputeAnimationGraphTopologyHash(tree);
    if (tree.nodeStates.size() != tree.nodes.size() || tree.topologyHash != topologyHash) {
        // A new or reshaped graph: checked once here rather than every frame, then started over.
        if (!IsAnimationGraphComponentValid(tree)) {
            return std::nullopt;
        }
        ResetAnimationGraph(tree);
        tree.topologyHash = topologyHash;
    }
    for (AnimationGraphNodeState& state : tree.nodeStates) {
        state.weight = 0.0F;
    }
    Evaluator evaluator(tree, clips, skeleton, mixer, liveOwner, resolvePrimitive, ground, previewRestPose, motion, rigRotation);
    const std::optional<std::size_t> output = evaluator.OutputIndex();
    if (!output.has_value()) {
        return std::nullopt;
    }
    Result result = evaluator.Evaluate(*output, deltaSeconds, 1.0F, std::nullopt);
    const bool hostOverride = tree.hostClip.active || tree.hostClip.playRequested;
    result = evaluator.ApplyHostClip(tree.hostClip, deltaSeconds, std::move(result));
    for (auto& state : tree.nodeStates) if (hostOverride || state.weight <= 0.0F) {
        state.stabilizedBones.clear();
        state.stabilizerSelection.clear();
        state.adaptiveInfluence=0.F;
    }
    if (hostOverride || !result.pose) { tree.adaptivePoseChannels.clear(); tree.adaptivePoseNode=0U; }
    if (!hostOverride && skeleton && result.pose && liveOwner != kInvalidEntity) {
        tree.socketTracks = std::move(result.socketTracks);
        tree.socketAnimatePosition = mixer.animatePosition;
        tree.socketAnimateRotation = mixer.animateRotation;
        tree.socketAnimateScale = mixer.animateScale;
    }
    tree.activeStates = evaluator.DescribeActiveStates();
    tree.firedEvents = evaluator.TakeEvents();
    tree.rootMotionDelta = result.rootMotion;
    tree.rootWarp = result.warp;
    return std::move(result.pose);
}

} // namespace

bool IsAnimationGraphObjectDefinitionValid(const AnimationGraphObjectDefinition& value) {
    return IsAnimationGraphComponentValid(value.tree) && IsAnimationDriverComponentValid(value.mixer);
}

void ApplyAnimationGraphObjectDefinition(IEntityManager& entityManager, const Entity entity,
                                         const AnimationGraphObjectDefinition& value) {
    // The definition's mixer settings win over the base's defaults: added first, kept by the base.
    if (entityManager.IsAlive(entity) && !entityManager.HasComponent<AnimationDriverComponent>(entity)) {
        entityManager.AddComponent<AnimationDriverComponent>(entity, value.mixer);
    }
    ApplyAnimationDriverBase(entityManager, entity, AnimationGraphObjectDefinition::defaultName);
    if (entityManager.IsAlive(entity) && !entityManager.HasComponent<AnimationGraphComponent>(entity)) {
        entityManager.AddComponent<AnimationGraphComponent>(entity, value.tree);
    }
}

std::size_t FinalizeAdaptiveAnimationPoses(IEntityManager& entities, const std::vector<Entity>& affectedSkeletons) {
    struct Claim { const AnimationGraphComponent* graph = nullptr; bool conflict=false; };
    std::vector<std::pair<Entity,Claim>> claims;
    for (const Entity target:affectedSkeletons) {
        if (!entities.IsAlive(target) || !entities.HasComponent<Skeleton3DComponent>(target)) continue;
        if (std::ranges::find(claims,target,&std::pair<Entity,Claim>::first)==claims.end())
            claims.push_back({target,{}});
    }
    entities.ForEach<AnimationGraphComponent>([&](Entity owner, AnimationGraphComponent& graph) {
        if (graph.adaptivePoseChannels.empty() || graph.adaptivePoseNode==0U ||
            graph.hostClip.active || graph.hostClip.playRequested ||
            (entities.HasComponent<AnimationDriverComponent>(owner) &&
              !entities.GetComponent<AnimationDriverComponent>(owner).active)) return;
        auto target=std::ranges::find(claims,graph.adaptivePoseSource,&std::pair<Entity,Claim>::first);
        if (target==claims.end()) return;
        const auto output=std::ranges::find(graph.nodes,Kind::Output,&AnimationGraphNode::kind);
        const auto node=std::ranges::find(graph.nodes,graph.adaptivePoseNode,&AnimationGraphNode::id);
        if (node==graph.nodes.end() || node->kind!=Kind::AdaptiveBodyStabilizer || !node->stabilizerEnabled ||
            output==graph.nodes.end() || output->inputs.size()!=1U || output->inputs.front()!=node->id) return;
        if (!(node->value>0.F) && node->alphaParameter.empty()) return;
        if (target->second.graph) target->second.conflict=true;
        else target->second.graph=&graph;
    });
    std::size_t applied=0;
    for (const auto& [target,claim]:claims) {
        if (!claim.graph || claim.conflict) continue;
        auto& skeleton=entities.GetComponent<Skeleton3DComponent>(target);
        const auto& channels=claim.graph->adaptivePoseChannels;
        if (!skeleton.enabled || skeleton.ragdollWeight!=0.F ||
            skeleton.skeletonAssetPath!=claim.graph->adaptivePoseSkeletonAsset ||
            skeleton.pose.size()!=skeleton.bones.size()) continue;
        bool valid=true;
        for (const auto& joint:channels) {
            Math::Quaternion normalized{};
            if (joint.index>=skeleton.bones.size() || skeleton.bones[joint.index].name!=joint.name ||
                skeleton.bones[joint.index].parentIndex!=joint.parentIndex || joint.parentIndex<0 ||
                !Math::IsFinite(joint.position) || !Math::TryNormalize(joint.rotation,normalized)) {valid=false;break;}
        }
        if (!valid) continue;
        for (const auto& joint:channels) {
            auto& pose=skeleton.pose[joint.index];
            pose.position=joint.position;
            static_cast<void>(Math::TryNormalize(joint.rotation,pose.rotation));
        }
        ++applied;
    }
    return applied;
}

void ResetAnimationGraph(AnimationGraphComponent& tree) {
    tree.socketTracks.clear();
    tree.socketSource = kInvalidEntity;
    tree.adaptivePoseChannels.clear();
    tree.adaptivePoseSource=kInvalidEntity;
    tree.adaptivePoseNode=0U;
    tree.adaptivePoseSkeletonAsset.clear();
    tree.nodeStates.assign(tree.nodes.size(), AnimationGraphNodeState{});
    for (std::size_t index = 0U; index < tree.nodes.size(); ++index) {
        tree.nodeStates[index].activeState = tree.nodes[index].entryState;
    }
    tree.activeStates.clear();
}

std::size_t WriteCharacterAnimationParameters(AnimationGraphComponent& tree, const Math::Vector3& velocity,
                                                 const Math::Vector3& up, const Math::Quaternion& facing, const bool grounded) {
    const Math::Vector3 upAxis = Math::LengthSquared(up) > 1.0e-8F ? Math::Normalize(up) : Math::Vector3{0.0F, 1.0F, 0.0F};
    // The velocity along the ground: what a walk-run blend reads.
    const Math::Vector3 ground = velocity - upAxis * Math::Dot(velocity, upAxis);
    const float speed = Math::Length(ground);
    const Math::Vector3 forward = Math::RotateVector(facing, Math::Vector3{0.0F, 0.0F, -1.0F});
    const Math::Vector3 right = Math::RotateVector(facing, Math::Vector3{1.0F, 0.0F, 0.0F});
    float direction = 0.0F;
    if (speed > 1.0e-3F) {
        direction = std::atan2(Math::Dot(ground, right), Math::Dot(ground, forward)) * 180.0F / 3.14159265358979F;
    }
    std::size_t written = 0U;
    for (AnimationParameter& parameter : tree.parameters) {
        float value = parameter.value;
        switch (parameter.source) {
            case AnimationParameterSource::Script: continue;
            case AnimationParameterSource::CharacterSpeed: value = speed; break;
            case AnimationParameterSource::CharacterDirection: value = direction; break;
            case AnimationParameterSource::CharacterInAir: value = grounded ? 0.0F : 1.0F; break;
            case AnimationParameterSource::CharacterGrounded: value = grounded ? 1.0F : 0.0F; break;
        }
        if (std::isfinite(value)) {
            parameter.value = value;
            ++written;
        }
    }
    return written;
}

bool SetAnimationGraphVectorParameter(AnimationGraphComponent& tree, const std::string_view name,
                                         const Math::Vector3& value) {
    const auto found = std::find_if(tree.parameters.begin(), tree.parameters.end(),
                                    [name](const AnimationParameter& parameter) { return parameter.name == name; });
    if (found == tree.parameters.end() || found->type != AnimationParameterType::Vector3 || !std::isfinite(value.x) ||
        !std::isfinite(value.y) || !std::isfinite(value.z)) {
        return false;
    }
    found->vector = value;
    return true;
}

bool SetAnimationGraphParameter(AnimationGraphComponent& tree, const std::string_view name, const float value) {
    const auto found = std::find_if(tree.parameters.begin(), tree.parameters.end(),
                                    [name](const AnimationParameter& parameter) { return parameter.name == name; });
    if (found == tree.parameters.end() || !std::isfinite(value)) {
        return false;
    }
    found->value = value;
    return true;
}

bool StepAnimationGraph(AnimationGraphComponent& tree, const AnimationClipResolver& clips,
                          const float deltaSeconds, TransformComponent& target,
                          const AnimationDriverComponent& mixer, const Entity liveOwner) {
    const std::optional<Channels> pose = RunTree(tree, clips, deltaSeconds, nullptr, mixer, liveOwner);
    if (!pose.has_value() || pose->empty()) {
        return false;
    }
    WriteAnimatedPose(pose->front(), mixer.animatePosition, mixer.animateRotation, mixer.animateScale, target);
    return true;
}

static bool StepSkeletalGraph(AnimationGraphComponent& tree, const AnimationClipResolver& clips,
    float deltaSeconds, Skeleton3DComponent& skeleton, const AnimationDriverComponent& mixer, Entity liveOwner,
    const AnimationSceneGripTargetResolver& resolvePrimitive, bool previewRestPose);

bool StepSkeletalAnimationGraph(AnimationGraphComponent& tree, const AnimationClipResolver& clips,
                                  const float deltaSeconds, Skeleton3DComponent& skeleton,
                                  const AnimationDriverComponent& mixer, const Entity liveOwner,
                                  const AnimationSceneGripTargetResolver& resolvePrimitive) {
    return StepGroundedAnimationGraph(tree, clips, deltaSeconds, skeleton, mixer, liveOwner, resolvePrimitive, nullptr);
}

static bool StepSkeletalGraph(AnimationGraphComponent& tree, const AnimationClipResolver& clips,
    float deltaSeconds, Skeleton3DComponent& skeleton, const AnimationDriverComponent& mixer, Entity liveOwner,
    const AnimationSceneGripTargetResolver& resolvePrimitive, const AnimationGroundFrame* ground,
    bool previewRestPose, const CharacterAnimationMotion* motion = nullptr,
    const Math::Quaternion* rigRotation = nullptr) {
    if (skeleton.bones.empty()) return false;
    if (liveOwner == kInvalidEntity || mixer.processCallback != AnimationProcessCallback::Physics ||
        !mixer.animateRotation || !mixer.animatePosition || !mixer.animateScale ||
        tree.hostClip.active || tree.hostClip.playRequested || !tree.slotPoses.empty()) {
        ground = nullptr;
        rigRotation = nullptr;
    }
    const std::optional<Channels> pose = RunTree(tree, clips, deltaSeconds, &skeleton, mixer, liveOwner,
                                               &resolvePrimitive, ground, previewRestPose, motion, rigRotation);
    if (!pose.has_value() || pose->size() != skeleton.bones.size()) {
        return false;
    }
    // Through the channel masks: a channel the mixer leaves alone keeps what the skeleton had.
    std::vector<SkeletonBonePose> current = GetSkeletonCurrentPose(skeleton);
    for (std::size_t index = 0U; index < current.size(); ++index) {
        const Pose& bone = (*pose)[index];
        SkeletonBonePose& out = current[index];
        if (mixer.animatePosition) {
            out.position = bone.position;
        }
        Math::Quaternion normalized{};
        if (mixer.animateRotation && Math::TryNormalize(bone.rotation, normalized)) {
            out.rotation = normalized;
        }
        if (mixer.animateScale) {
            out.scale = bone.scale;
        }
    }
    skeleton.pose = std::move(current);
    return true;
}

bool StepGroundedAnimationGraph(AnimationGraphComponent& tree, const AnimationClipResolver& clips,
    float deltaSeconds, Skeleton3DComponent& skeleton, const AnimationDriverComponent& mixer, Entity liveOwner,
    const AnimationSceneGripTargetResolver& resolvePrimitive, const AnimationGroundFrame* ground) {
    return StepSkeletalGraph(tree, clips, deltaSeconds, skeleton, mixer, liveOwner, resolvePrimitive, ground, false);
}

bool StepControllerAnimationGraph(AnimationGraphComponent& tree, const AnimationClipResolver& clips,
    float deltaSeconds, Skeleton3DComponent& skeleton, const AnimationDriverComponent& mixer, Entity liveOwner,
    const AnimationSceneGripTargetResolver& resolvePrimitive, const AnimationGroundFrame* ground,
    const CharacterAnimationMotion* motion) {
    return StepControllerAnimationGraph(tree, clips, deltaSeconds, skeleton, mixer, liveOwner, resolvePrimitive,
                                        ground, motion, ground ? &ground->rotation : nullptr);
}

bool StepControllerAnimationGraph(AnimationGraphComponent& tree, const AnimationClipResolver& clips,
    float deltaSeconds, Skeleton3DComponent& skeleton, const AnimationDriverComponent& mixer, Entity liveOwner,
    const AnimationSceneGripTargetResolver& resolvePrimitive, const AnimationGroundFrame* ground,
    const CharacterAnimationMotion* motion, const Math::Quaternion* rigWorldRotation) {
    return StepSkeletalGraph(tree, clips, deltaSeconds, skeleton, mixer, liveOwner, resolvePrimitive, ground,
                             false, motion, rigWorldRotation);
}

bool StepSkeletalAnimationGraphPreview(AnimationGraphComponent& tree, const AnimationClipResolver& clips,
    float deltaSeconds, Skeleton3DComponent& skeleton, const AnimationDriverComponent& mixer,
    const AnimationSceneGripTargetResolver& resolvePrimitive) {
    return StepSkeletalGraph(tree, clips, deltaSeconds, skeleton, mixer, kInvalidEntity, resolvePrimitive, nullptr, true);
}

std::vector<std::array<std::uint32_t, 3>> TriangulateBlendSpace(const std::vector<Math::Vector2>& points) {
    using Triangle = std::array<std::uint32_t, 3>;
    std::vector<Triangle> result;
    const std::size_t count = points.size();
    if (count < 3U) {
        return result;
    }
    // Bowyer-Watson in doubles, inside a triangle far larger than the points (its corners are the
    // indices count..count+2); every triangle touching it is dropped at the end.
    double minX = points[0].x;
    double minY = points[0].y;
    double maxX = minX;
    double maxY = minY;
    for (const Math::Vector2& point : points) {
        minX = std::min(minX, static_cast<double>(point.x));
        minY = std::min(minY, static_cast<double>(point.y));
        maxX = std::max(maxX, static_cast<double>(point.x));
        maxY = std::max(maxY, static_cast<double>(point.y));
    }
    const double span = std::max({maxX - minX, maxY - minY, 1.0e-3});
    const double midX = (minX + maxX) * 0.5;
    const double midY = (minY + maxY) * 0.5;
    struct Point final {
        double x;
        double y;
    };
    std::vector<Point> at;
    at.reserve(count + 3U);
    for (const Math::Vector2& point : points) {
        at.push_back(Point{point.x, point.y});
    }
    at.push_back(Point{midX - 1000.0 * span, midY - 1000.0 * span});
    at.push_back(Point{midX + 1000.0 * span, midY - 1000.0 * span});
    at.push_back(Point{midX, midY + 1000.0 * span});
    const auto super = static_cast<std::uint32_t>(count);
    std::vector<Triangle> triangles{Triangle{super, super + 1U, super + 2U}};
    const auto inCircle = [&at](const Triangle& t, const Point& p) {
        // The circumcircle test, with the triangle's winding folded in.
        const Point& a = at[t[0]];
        const Point& b = at[t[1]];
        const Point& c = at[t[2]];
        const double ax = a.x - p.x;
        const double ay = a.y - p.y;
        const double bx = b.x - p.x;
        const double by = b.y - p.y;
        const double cx = c.x - p.x;
        const double cy = c.y - p.y;
        const double det = (ax * ax + ay * ay) * (bx * cy - cx * by) - (bx * bx + by * by) * (ax * cy - cx * ay) +
                           (cx * cx + cy * cy) * (ax * by - bx * ay);
        const double orientation = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        return orientation > 0.0 ? det > 1.0e-12 : det < -1.0e-12;
    };
    for (std::uint32_t index = 0U; index < super; ++index) {
        const Point& p = at[index];
        std::vector<std::array<std::uint32_t, 2>> edges;
        std::vector<Triangle> kept;
        kept.reserve(triangles.size());
        for (const Triangle& t : triangles) {
            if (!inCircle(t, p)) {
                kept.push_back(t);
                continue;
            }
            for (std::size_t e = 0U; e < 3U; ++e) {
                std::array<std::uint32_t, 2> edge{t[e], t[(e + 1U) % 3U]};
                if (edge[0] > edge[1]) {
                    std::swap(edge[0], edge[1]);
                }
                // An edge two removed triangles share is inside the hole; one used once is its rim.
                const auto shared = std::ranges::find(edges, edge);
                if (shared != edges.end()) {
                    edges.erase(shared);
                } else {
                    edges.push_back(edge);
                }
            }
        }
        for (const auto& edge : edges) {
            kept.push_back(Triangle{edge[0], edge[1], index});
        }
        triangles = std::move(kept);
    }
    for (const Triangle& t : triangles) {
        if (t[0] >= super || t[1] >= super || t[2] >= super) {
            continue;
        }
        const Point& a = at[t[0]];
        const Point& b = at[t[1]];
        const Point& c = at[t[2]];
        const double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::abs(area) <= 1.0e-9 * span * span) {
            continue; // a sliver along a line blends nothing
        }
        // Counter-clockwise, lowest index first: the same points always give the same list.
        Triangle ordered = area > 0.0 ? t : Triangle{t[0], t[2], t[1]};
        while (ordered[0] > ordered[1] || ordered[0] > ordered[2]) {
            ordered = Triangle{ordered[1], ordered[2], ordered[0]};
        }
        result.push_back(ordered);
    }
    std::ranges::sort(result);
    return result;
}

std::vector<float> AnimationBlendSpace2DWeights(const std::vector<Math::Vector2>& points,
                                                  const std::vector<std::array<std::uint32_t, 3>>& triangles,
                                                  const Math::Vector2 at) {
    std::vector<float> weights(points.size(), 0.0F);
    float bestDistance = FLT_MAX;
    std::array<std::uint32_t, 2> bestEdge{};
    float bestAlong = 0.0F;
    for (const auto& t : triangles) {
        if (t[0] >= points.size() || t[1] >= points.size() || t[2] >= points.size()) {
            continue;
        }
        const Math::Vector2 a = points[t[0]];
        const Math::Vector2 b = points[t[1]];
        const Math::Vector2 c = points[t[2]];
        const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::abs(area) <= 1.0e-12F) {
            continue;
        }
        const float wb = ((at.x - a.x) * (c.y - a.y) - (at.y - a.y) * (c.x - a.x)) / area;
        const float wc = ((b.x - a.x) * (at.y - a.y) - (b.y - a.y) * (at.x - a.x)) / area;
        const float wa = 1.0F - wb - wc;
        constexpr float kInside = -1.0e-5F;
        if (wa >= kInside && wb >= kInside && wc >= kInside) {
            const float total = std::max(wa, 0.0F) + std::max(wb, 0.0F) + std::max(wc, 0.0F);
            weights[t[0]] = std::max(wa, 0.0F) / total;
            weights[t[1]] = std::max(wb, 0.0F) / total;
            weights[t[2]] = std::max(wc, 0.0F) / total;
            return weights;
        }
        // Outside this one: remember the nearest place on its edges, in case it is outside all.
        for (std::size_t e = 0U; e < 3U; ++e) {
            const std::uint32_t from = t[e];
            const std::uint32_t to = t[(e + 1U) % 3U];
            const Math::Vector2 edge = points[to] - points[from];
            const Math::Vector2 offset = at - points[from];
            const float lengthSquared = edge.x * edge.x + edge.y * edge.y;
            const float along = std::clamp((offset.x * edge.x + offset.y * edge.y) / lengthSquared, 0.0F, 1.0F);
            const Math::Vector2 gap = offset - edge * along;
            const float distance = gap.x * gap.x + gap.y * gap.y;
            if (distance < bestDistance) {
                bestDistance = distance;
                bestEdge = {from, to};
                bestAlong = along;
            }
        }
    }
    if (bestDistance < FLT_MAX) {
        weights[bestEdge[0]] += 1.0F - bestAlong;
        weights[bestEdge[1]] += bestAlong;
    }
    return weights;
}

float AnimationTransitionCurveWeight(const AnimationTransitionCurve curve, const float progress) noexcept {
    const float t = std::clamp(std::isfinite(progress) ? progress : 1.0F, 0.0F, 1.0F);
    switch (curve) {
        case AnimationTransitionCurve::Linear:
            return t;
        case AnimationTransitionCurve::EaseIn:
            return t * t;
        case AnimationTransitionCurve::EaseOut:
            return 1.0F - (1.0F - t) * (1.0F - t);
        case AnimationTransitionCurve::EaseInOut:
            return t * t * (3.0F - 2.0F * t);
    }
    return t;
}

void SmoothBlendPosition(Math::Vector2& value, Math::Vector2& velocity, const Math::Vector2 goal,
                            const float halfLifeSeconds, const float deltaSeconds) noexcept {
    if (!(halfLifeSeconds > 0.0F)) {
        value = goal;
        velocity = Math::Vector2{};
        return;
    }
    // The exact step of a critically damped spring from rest toward a goal: the gap is
    // e^(-yt)(1 + yt), which is one half at yt = 1.67835, so y puts that at the half-life.
    const float y = 1.6783470F / halfLifeSeconds;
    const float decay = std::exp(-y * deltaSeconds);
    const Math::Vector2 j0 = value - goal;
    const Math::Vector2 j1 = velocity + j0 * y;
    value = (j0 + j1 * deltaSeconds) * decay + goal;
    velocity = (velocity - j1 * (y * deltaSeconds)) * decay;
}

std::vector<float> AnimationBlendSpace1DWeights(const std::vector<float>& points, const float at) {
    std::vector<float> weights(points.size(), 0.0F);
    if (points.empty()) {
        return weights;
    }
    if (at <= points.front()) {
        weights.front() = 1.0F;
    } else if (at >= points.back()) {
        weights.back() = 1.0F;
    } else {
        const auto right = static_cast<std::size_t>(std::upper_bound(points.begin(), points.end(), at) - points.begin());
        const float mix = (at - points[right - 1U]) / (points[right] - points[right - 1U]);
        weights[right - 1U] = 1.0F - mix;
        weights[right] = mix;
    }
    return weights;
}

} // namespace AE::Scene
