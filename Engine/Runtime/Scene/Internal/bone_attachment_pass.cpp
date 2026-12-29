// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "bone_attachment_pass.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include "animation_graph_component.h"
#include "animation_driver_component.h"
#include "animation_sequencer.h"

#include "hierarchy_component.h"
#include "process_component.h"
#include "transform_component.h"
#include "world_transform_component.h"
#include "i_entity_manager.h"
#include "quaternion.h"
#include "bone_attachment_3d.h"
#include "skeleton_3d.h"
#include "i_scene_graph.h"
#include "scene_world_frame.h"

namespace AE::Scene {

namespace {

/// The process mode the scene graph resolved for `entity` on its last update, or the hierarchy
/// default for an entity it has not seen yet. Asking the graph rather than the entity's own
/// ProcessComponent is what lets an entity without one inherit its ancestors' answer.
[[nodiscard]] TickMode ResolvedTickMode(const ISceneGraph& sceneGraph, const Entity entity) {
    const std::optional<ResolvedObjectModes> modes = sceneGraph.TryGetResolvedObjectModes(entity);
    return modes.has_value() ? modes->process : TickMode::Running;
}

/// How many parents a chain may have before it is treated as malformed. The walks below are bounded
/// by this rather than trusting the hierarchy to be acyclic: a corrupted parent link must terminate
/// the pass, not hang the frame.
inline constexpr int kMaximumHierarchyDepth = 1024;

} // namespace

BoneAttachmentPassReport SyncBoneAttachment3DObjects(IEntityManager& entityManager,
                                                           const ISceneGraph& sceneGraph) {
    BoneAttachmentPassReport report{};

    // Collected and ordered rather than iterated in place: two attachments can hang off one object,
    // and an author orders them the same way they order every other scene system - physicsPriority -
    // instead of archetype storage order deciding it. Ties keep that storage order (stable_sort).
    std::vector<std::pair<std::int32_t, Entity>> ordered;
    entityManager.ForEach<BoneAttachment3DComponent>(
        [&ordered, &sceneGraph, &entityManager](const Entity entity, BoneAttachment3DComponent&) {
            if (!IsTicking(ResolvedTickMode(sceneGraph, entity), /*simulationPaused=*/false)) {
                return;
            }
            const std::int32_t priority =
                entityManager.HasComponent<ProcessComponent>(entity)
                    ? entityManager.GetComponent<ProcessComponent>(entity).physicsPriority
                    : 0;
            ordered.emplace_back(priority, entity);
        });
    if (ordered.empty()) {
        return report;
    }
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const auto& left, const auto& right) { return left.first < right.first; });

    // The world frame of an entity as the scene graph will compose it, from the local transforms: see
    // ComposeSceneObjectWorldFrame(), which the IK pass composes by as well.
    const auto worldFrameOf = [&entityManager](Entity entity) {
        return ComposeSceneObjectWorldFrame(entityManager, entity);
    };
    const auto depthOf = [&entityManager](Entity entity) {
        int depth = 0;
        for (; depth < kMaximumHierarchyDepth && entity != kInvalidEntity && entityManager.IsAlive(entity);
             ++depth) {
            if (!entityManager.HasComponent<HierarchyComponent>(entity)) {
                break;
            }
            entity = entityManager.GetComponent<HierarchyComponent>(entity).parent;
        }
        return depth;
    };

    // Parents first: an attachment can ride another - a scope on a rifle that is itself in a hand -
    // and the inner one has to compose from the local transform the outer one wrote this pass.
    // Hierarchy depth is that order; the stable sort above keeps physicsPriority deciding between
    // attachments at the same depth.
    std::stable_sort(ordered.begin(), ordered.end(), [&depthOf](const auto& left, const auto& right) {
        return depthOf(left.second) < depthOf(right.second);
    });

    for (const auto& [priority, entity] : ordered) {
        static_cast<void>(priority);
        BoneAttachment3DComponent& attachment =
            entityManager.GetComponent<BoneAttachment3DComponent>(entity);
        ++report.considered;
        // Last frame's answer does not carry over: an attachment is on its bone this pass or it is
        // not, and `bound`/`resolvedBoneIndex` exist so an author can see which one it is.
        attachment.resolvedBoneIndex = kInvalidSkeletonBoneIndex;
        attachment.bound = false;
        if (!IsBoneAttachment3DObjectComponentResolvable(attachment) ||
            !entityManager.IsAlive(attachment.skeleton) ||
            !entityManager.HasComponent<Skeleton3DComponent>(attachment.skeleton) ||
            !entityManager.HasComponent<TransformComponent>(entity)) {
            ++report.unbound;
            continue;
        }
        const Skeleton3DComponent& skeleton =
            entityManager.GetComponent<Skeleton3DComponent>(attachment.skeleton);
        // A skeleton that is switched off is not posing anything, so nothing rides it.
        if (!skeleton.enabled) {
            ++report.unbound;
            continue;
        }
        // Index wins over name when it names a real bone - that is the pair's documented rule, and it
        // is what makes a renamed bone in a re-export observably lose a name-based attachment instead
        // of silently binding to whichever bone took the name.
        std::uint32_t boneIndex = kInvalidSkeletonBoneIndex;
        if (attachment.boneIndex != kInvalidSkeletonBoneIndex && attachment.boneIndex < skeleton.bones.size()) {
            boneIndex = attachment.boneIndex;
        } else if (!TryFindSkeletonBoneIndex(skeleton, attachment.boneName, boneIndex)) {
            ++report.unbound;
            continue;
        }

        const ObjectWorldFrame skeletonWorld = worldFrameOf(attachment.skeleton);
        ObjectWorldFrame boneWorld{};
        if (!TryResolveSkeletonBoneWorldFrame(skeleton, boneIndex, skeletonWorld, boneWorld)) {
            ++report.unbound;
            continue;
        }
        const ObjectWorldFrame attachmentWorld =
            ComposeBoneAttachmentWorldFrame(boneWorld, attachment.localPosition, attachment.localRotation,
                                               attachment.localScale);

        TransformComponent& local = entityManager.GetComponent<TransformComponent>(entity);
        const Entity parent = entityManager.HasComponent<HierarchyComponent>(entity)
                                     ? entityManager.GetComponent<HierarchyComponent>(entity).parent
                                     : kInvalidEntity;
        // A top-level attachment ignores its parent's transform - its local values ARE its world
        // values - so it is written in world units deliberately, exactly as propagation reads them.
        const bool composesFromParent =
            parent != kInvalidEntity && !local.topLevel &&
            entityManager.HasComponent<TransformComponent>(parent);
        Math::Vector3 localPosition = attachmentWorld.position;
        Math::Quaternion localRotation = attachmentWorld.rotation;
        Math::Vector3 localScale = attachmentWorld.scale;
        if (composesFromParent &&
            !TryMakeBoneAttachmentLocalTransform(attachmentWorld, worldFrameOf(parent), localPosition,
                                                    localRotation, localScale)) {
            ++report.unbound;
            continue;
        }
        Math::Quaternion normalized{};
        if (!Math::TryNormalize(localRotation, normalized)) {
            ++report.unbound;
            continue;
        }

        local.localPosition = localPosition;
        local.localRotation = normalized;
        // The stored angles described the rotation the object had before this write. Refreshing them
        // the way the animation write path does keeps an Inspector in Euler mode showing the pose the
        // bone is in instead of snapping the attachment back on the next edit.
        Math::Vector3 euler{};
        if (Math::TryToEulerOrdered(normalized, local.eulerOrder, euler)) {
            local.localEulerRadians = euler;
        }
        local.localScale = localScale;
        if (entityManager.HasComponent<WorldTransformComponent>(entity)) {
            entityManager.GetComponent<WorldTransformComponent>(entity).dirty = true;
        }
        attachment.resolvedBoneIndex = boneIndex;
        attachment.bound = true;
        ++report.bound;
    }
    return report;
}


namespace {
bool SamePose(const SkeletonBonePose& a, const SkeletonBonePose& b) {
    return a.position == b.position && a.rotation == b.rotation && a.scale == b.scale;
}
}
void RestoreSocketBindings(IEntityManager& entities, SocketBindingPassState& state) {
    for (const auto& entry : state) {
        if (!entities.IsAlive(entry.holder) || !entities.HasComponent<Skeleton3DComponent>(entry.holder)) continue;
        auto& skeleton = entities.GetComponent<Skeleton3DComponent>(entry.holder);
        if (skeleton.bones != entry.bones || skeleton.pose.size() != entry.written.size()) continue;
        if (std::equal(skeleton.pose.begin(), skeleton.pose.end(), entry.written.begin(), SamePose)) {
            skeleton.pose = entry.base;
            continue;
        }
        // Another writer changed a channel after us. Keep that channel; restore only ours.
        for (std::size_t i = 0; i < skeleton.pose.size(); ++i) {
            const auto base = i >= entry.base.size()
                ? SkeletonBonePose{skeleton.bones[i].localPosition, skeleton.bones[i].localRotation, skeleton.bones[i].localScale}
                : entry.base[i];
            auto& now = skeleton.pose[i];
            const auto& last = entry.written[i];
            if (now.position == last.position) now.position = base.position;
            if (now.rotation == last.rotation) now.rotation = base.rotation;
            if (now.scale == last.scale) now.scale = base.scale;
        }
    }
    state.clear();
}

std::size_t ApplySocketBindings(IEntityManager& entities, const ISceneGraph& graph, SocketBindingPassState& state,
                                 const std::vector<SocketBindingRequest>& local, bool includeGlobal) {
    struct Candidate {
        Entity source; Entity holder; const std::vector<AnimationSocketTrack>* tracks;
        bool position, rotation, scale;
    };
    std::vector<Candidate> candidates;
    for (const auto& request : local)
        candidates.push_back({request.source, request.holder, &request.tracks, request.position, request.rotation, request.scale});
    if (includeGlobal) entities.ForEach<AnimationGraphComponent>([&](const Entity graphEntity, AnimationGraphComponent& tree) {
        if (tree.socketTracks.empty() || tree.socketSource == kInvalidEntity ||
            !entities.IsAlive(tree.socketSource) || !entities.HasComponent<Skeleton3DComponent>(tree.socketSource) ||
            !entities.GetComponent<Skeleton3DComponent>(tree.socketSource).enabled ||
            !IsTicking(ResolvedTickMode(graph, graphEntity), false)) return;
        if (entities.HasComponent<AnimationDriverComponent>(graphEntity) &&
            !entities.GetComponent<AnimationDriverComponent>(graphEntity).active) return;
        // Do not reuse a cached evaluation after a terminal node has been removed or disconnected.
        const auto output = std::ranges::find(tree.nodes, AnimationGraphNodeKind::Output, &AnimationGraphNode::kind);
        if (output == tree.nodes.end() || output->inputs.size() != 1) return;
        const auto socket = std::ranges::find(tree.nodes, output->inputs.front(), &AnimationGraphNode::id);
        if (socket == tree.nodes.end() || socket->kind != AnimationGraphNodeKind::SocketBinding ||
            socket->inputs.size() != 1 || socket->inputs.front() == 0U) return;
        Entity object = tree.socketSource;
        for (int depth = 0; depth < 128 && entities.IsAlive(object); ++depth) {
            if (entities.HasComponent<BoneAttachment3DComponent>(object)) {
                const auto& attachment = entities.GetComponent<BoneAttachment3DComponent>(object);
                if (!IsTicking(ResolvedTickMode(graph, object), false) ||
                    !IsBoneAttachment3DObjectComponentResolvable(attachment) ||
                    attachment.skeleton == tree.socketSource || !entities.IsAlive(attachment.skeleton) ||
                    !entities.HasComponent<Skeleton3DComponent>(attachment.skeleton) ||
                    !entities.HasComponent<TransformComponent>(object)) return;
                const auto& holder = entities.GetComponent<Skeleton3DComponent>(attachment.skeleton);
                if (!holder.enabled || !IsTicking(ResolvedTickMode(graph, attachment.skeleton), false) || holder.ragdollWeight > 0.0F || !std::isfinite(holder.ragdollWeight)) return;
                std::uint32_t bone = attachment.boneIndex;
                if (bone >= holder.bones.size() && !TryFindSkeletonBoneIndex(holder, attachment.boneName, bone)) return;
                ObjectWorldFrame boneFrame{};
                if (!TryResolveSkeletonBoneWorldFrame(holder, bone,
                    ComposeSceneObjectWorldFrame(entities, attachment.skeleton), boneFrame)) return;
                const auto attachedFrame = ComposeBoneAttachmentWorldFrame(boneFrame, attachment.localPosition,
                    attachment.localRotation, attachment.localScale);
                const auto& transform = entities.GetComponent<TransformComponent>(object);
                if (!transform.topLevel && entities.HasComponent<HierarchyComponent>(object)) {
                    const auto parent = entities.GetComponent<HierarchyComponent>(object).parent;
                    if (entities.IsAlive(parent) && entities.HasComponent<TransformComponent>(parent)) {
                        Math::Vector3 pos{}, scale{};
                        Math::Quaternion rotation{};
                        if (!TryMakeBoneAttachmentLocalTransform(attachedFrame,
                            ComposeSceneObjectWorldFrame(entities, parent), pos, rotation, scale)) return;
                    }
                }
                candidates.push_back({tree.socketSource, attachment.skeleton, &tree.socketTracks,
                    tree.socketAnimatePosition, tree.socketAnimateRotation, tree.socketAnimateScale});
                return;
            }
            if (!entities.HasComponent<HierarchyComponent>(object)) return;
            object = entities.GetComponent<HierarchyComponent>(object).parent;
        }
    });
    std::unordered_set<Entity> sources;
    for (const auto& c : candidates) sources.insert(c.source);
    // Resolve all claims before writing. Two props requesting one holder bone both lose that bone,
    // regardless of ECS iteration order. No cascading source/holder chains.
    struct Claim { const AnimationSocketTrack* track = nullptr; const Candidate* candidate = nullptr; bool conflict = false; };
    std::unordered_map<Entity, std::unordered_map<std::size_t, Claim>> claims;
    for (const auto& candidate : candidates) {
        if (sources.contains(candidate.holder)) continue;
        const auto& holder = entities.GetComponent<Skeleton3DComponent>(candidate.holder);
        std::unordered_map<std::string_view, std::size_t> byName;
        for (std::size_t i = 0; i < holder.bones.size(); ++i) {
            auto [it, inserted] = byName.emplace(holder.bones[i].name, i);
            if (!inserted) it->second = holder.bones.size();
        }
        for (const auto& track : *candidate.tracks) {
            const auto it = byName.find(track.bone);
            if (it == byName.end() || it->second >= holder.bones.size() || !(track.weight > 0.F) ||
                !std::isfinite(track.weight) || !Math::IsFinite(track.pose.position) ||
                !Math::IsFinite(track.pose.scale)) continue;
            Math::Quaternion rotation{};
            if (!Math::TryNormalize(track.pose.rotation, rotation)) continue;
            auto [claim, inserted] = claims[candidate.holder].try_emplace(it->second, Claim{&track, &candidate, false});
            if (!inserted) claim->second.conflict = true;
        }
    }
    std::size_t applied = 0;
    for (const auto& [entity, byBone] : claims) {
        auto& holder = entities.GetComponent<Skeleton3DComponent>(entity);
        auto pose = GetSkeletonCurrentPose(holder);
        if (pose.size() != holder.bones.size()) continue;
        bool changed = false;
        for (const auto& [index, claim] : byBone) {
            if (claim.conflict) continue;
            const auto& track = *claim.track;
            auto& bone = pose[index];
            const float w = std::clamp(track.weight, 0.F, 1.F);
            if (claim.candidate->position) bone.position = bone.position + (track.pose.position - bone.position) * w;
            if (claim.candidate->scale) bone.scale = bone.scale + (track.pose.scale - bone.scale) * w;
            Math::Quaternion rotated{};
            if (claim.candidate->rotation && Math::TrySlerp(bone.rotation, track.pose.rotation, w, rotated)) {
                bone.rotation = rotated;
            }
            if (claim.candidate->position || claim.candidate->rotation || claim.candidate->scale) {
                changed = true;
                ++applied;
            }
        }
        if (changed) {
            state.push_back({entity, holder.bones, holder.pose, pose,true});
            holder.pose = std::move(pose);
        }
    }
    return applied;
}

namespace {
bool Within(IEntityManager& em, Entity child, Entity ancestor) {
    for (int depth = 0; depth < 128 && em.IsAlive(child); ++depth) {
        if (child == ancestor) return true;
        if (!em.HasComponent<HierarchyComponent>(child)) return false;
        child = em.GetComponent<HierarchyComponent>(child).parent;
    }
    return false;
}
bool UniqueBone(const Skeleton3DComponent& sk, const std::string& name, std::uint32_t& index) {
    if (name.empty()) return false;
    bool found = false;
    for (std::size_t i = 0; i < sk.bones.size(); ++i) {
        if (sk.bones[i].name != name) continue;
        if (found) return false;
        index = static_cast<std::uint32_t>(i);
        found = true;
    }
    return found;
}
bool SameTransform(const TransformComponent& a, const TransformComponent& b) {
    return a.localPosition == b.localPosition && a.localRotation == b.localRotation &&
           a.localScale == b.localScale && a.localEulerRadians == b.localEulerRadians &&
           a.topLevel == b.topLevel && a.rotationEditMode == b.rotationEditMode && a.eulerOrder == b.eulerOrder;
}
bool ResolveLocalPair(IEntityManager& em, ISceneGraph& graph, Entity owner, const LocalSocketBinding3DComponent& binding,
                      Entity& holder, Entity& source) {
    if (!em.HasComponent<HierarchyComponent>(owner)) return false;
    const Entity scope = em.GetComponent<HierarchyComponent>(owner).parent;
    if (!em.IsAlive(scope)) return false;
    holder = binding.holder; source = binding.source;
    // If just one is set, infer the other only when the selection is unique in the local subtree.
    if (holder == kInvalidEntity || source == kInvalidEntity) {
        std::vector<Entity> candidates;
        em.ForEach<Skeleton3DComponent>([&](Entity e, Skeleton3DComponent&) {
            if (Within(em, e, scope)) candidates.push_back(e);
        });
        if (candidates.size() != 2U) return false;
        if (holder == kInvalidEntity && source == kInvalidEntity) {
            // Matching named sockets choose direction without depending on ECS enumeration order.
            const auto matches = [&](Entity h, Entity s) {
                std::uint32_t a{}, b{};
                return UniqueBone(em.GetComponent<Skeleton3DComponent>(h), binding.holderBone, a) &&
                       UniqueBone(em.GetComponent<Skeleton3DComponent>(s), binding.sourceBone, b);
            };
            bool first = matches(candidates[0], candidates[1]);
            bool second = matches(candidates[1], candidates[0]);
            if (first && second) {
                // Same named sockets on both rigs: a uniquely configured prop sequencer
                // disambiguates direction, but never guess when both have their own players.
                bool plays[2]{false,false};
                em.ForEach<AnimationSequencerComponent>([&](Entity driver, AnimationSequencerComponent& player) {
                    const auto mixer=em.HasComponent<AnimationDriverComponent>(driver)
                        ? em.GetComponent<AnimationDriverComponent>(driver) : AnimationDriverComponent{};
                    if (!mixer.active || player.clip==Asset::kInvalidAssetGuid) return;
                    const auto target=ResolveSocketAnimationSkeleton(em,graph,driver,mixer.target);
                    for (std::size_t i=0;i<2U;++i) if (target==candidates[i]) plays[i]=true;
                });
                first=plays[1]&&!plays[0]; second=plays[0]&&!plays[1];
            }
            if (first == second) return false;
            holder = candidates[first ? 0 : 1]; source = candidates[first ? 1 : 0];
        } else if (holder == kInvalidEntity) {
            if (source != candidates[0] && source != candidates[1]) return false;
            holder = candidates[source == candidates[0] ? 1 : 0];
        } else {
            if (holder != candidates[0] && holder != candidates[1]) return false;
            source = candidates[holder == candidates[0] ? 1 : 0];
        }
    }
    return holder != source && em.IsAlive(holder) && em.IsAlive(source) &&
           em.HasComponent<Skeleton3DComponent>(holder) && em.HasComponent<Skeleton3DComponent>(source) &&
           em.HasComponent<TransformComponent>(source) && Within(em, holder, scope) && Within(em, source, scope) &&
           !Within(em, holder, source) && !Within(em, owner, source);
}
Entity LocalModelRoot(IEntityManager& em, Entity skeleton, Entity scope) {
    Entity e = skeleton;
    for (int depth = 0; depth < 128 && em.IsAlive(e) && em.HasComponent<HierarchyComponent>(e); ++depth) {
        Entity parent = em.GetComponent<HierarchyComponent>(e).parent;
        if (parent == scope) return e;
        e = parent;
    }
    return kInvalidEntity;
}
bool SocketLocalTransform(IEntityManager& em, Entity source, Entity modelRoot, const Skeleton3DComponent& src,
                          std::uint32_t sourceBone, bool useRestFrame, const ObjectWorldFrame& desired,
                          TransformComponent& result) {
    ObjectWorldFrame relative{};
    if (source != modelRoot && !TryMakeBoneAttachmentLocalTransform(ComposeSceneObjectWorldFrame(em, source),
            ComposeSceneObjectWorldFrame(em, modelRoot), relative.position, relative.rotation, relative.scale)) return false;
    ObjectWorldFrame from{};
    if (useRestFrame) {
        // Ignore the evaluated pose only for attachment alignment. Never edit the source rig or clip.
        if (!TryResolveSkeletonBoneRestWorldFrame(src, sourceBone, relative, from)) return false;
    } else if (!TryResolveSkeletonBoneWorldFrame(src, sourceBone, relative, from)) return false;
    Math::Quaternion inverse{};
    if (!Math::TryInverse(from.rotation, inverse) || !Math::TryNormalize(Math::Multiply(desired.rotation, inverse), result.localRotation))
        return false;
    if (std::abs(from.scale.x) < 1e-6F || std::abs(from.scale.y) < 1e-6F || std::abs(from.scale.z) < 1e-6F) return false;
    const Math::Vector3 scale{desired.scale.x / from.scale.x, desired.scale.y / from.scale.y, desired.scale.z / from.scale.z};
    const Math::Vector3 shifted{scale.x * from.position.x, scale.y * from.position.y, scale.z * from.position.z};
    const ObjectWorldFrame world{desired.position - Math::RotateVector(result.localRotation, shifted), result.localRotation, scale};
    result.localPosition = world.position;
    result.localScale = world.scale;
    if (!result.topLevel && em.HasComponent<HierarchyComponent>(modelRoot)) {
        const Entity parent = em.GetComponent<HierarchyComponent>(modelRoot).parent;
        if (em.IsAlive(parent) && em.HasComponent<TransformComponent>(parent) &&
            !TryMakeBoneAttachmentLocalTransform(world, ComposeSceneObjectWorldFrame(em, parent),
                result.localPosition, result.localRotation, result.localScale)) return false;
    }
    if (!Math::IsFinite(result.localPosition) || !Math::IsFinite(result.localScale)) return false;
    Math::Vector3 euler{};
    if (Math::TryToEulerOrdered(result.localRotation, result.eulerOrder, euler)) result.localEulerRadians = euler;
    return true;
}
}

void RestoreLocalSocketTransforms(IEntityManager& entities, LocalSocketTransformState& state) {
    for (const auto& entry : state) {
        if (!entities.IsAlive(entry.source) || !entities.HasComponent<TransformComponent>(entry.source)) continue;
        auto& current = entities.GetComponent<TransformComponent>(entry.source);
        if (!SameTransform(current, entry.written)) continue;
        current = entry.base;
        if (entities.HasComponent<WorldTransformComponent>(entry.source))
            entities.GetComponent<WorldTransformComponent>(entry.source).dirty = true;
    }
    state.clear();
}

// Match the runtime AnimationDriver target rule, including a model root containing a skeleton.
Entity ResolveSocketAnimationSkeleton(IEntityManager& em, ISceneGraph& graph, Entity driver, Entity target) {
    if (!em.IsAlive(target)) {
        target = em.HasComponent<HierarchyComponent>(driver)
            ? em.GetComponent<HierarchyComponent>(driver).parent : kInvalidEntity;
    }
    if (!em.IsAlive(target)) return kInvalidEntity;
    std::vector<Entity> queue{target};
    std::unordered_set<Entity> visited;
    for (std::size_t i = 0; i < queue.size() && i < 4096U; ++i) {
        const Entity current = queue[i];
        if (!em.IsAlive(current) || !visited.insert(current).second) continue;
        if (em.HasComponent<Skeleton3DComponent>(current)) return current;
        const auto children = graph.GetCachedChildren(em, current);
        queue.insert(queue.end(), children.begin(), children.end());
    }
    return kInvalidEntity;
}

namespace {
struct PropPlayback final {
    const Asset::AnimationClipAsset* clip = nullptr;
    double time = 0.0;
    AnimationDriverComponent mixer{};
    bool returnToRest = false;
};

// The live AnimationSequencer owns time and clip selection. Never start or advance it here.
PropPlayback FindPropPlayback(IEntityManager& em, ISceneGraph& graph, Entity source,
                             const AnimationClipResolver& clipFor) {
    PropPlayback playback{};
    unsigned claims = 0;
    em.ForEach<AnimationSequencerComponent>([&](Entity driver, AnimationSequencerComponent& player) {
        const auto mixer = em.HasComponent<AnimationDriverComponent>(driver)
            ? em.GetComponent<AnimationDriverComponent>(driver) : AnimationDriverComponent{};
        if (!mixer.active || !IsTicking(ResolvedTickMode(graph, driver), false) ||
            (!player.hasStartPose && !player.isPlaying && !player.finished &&
             player.playingClip == Asset::kInvalidAssetGuid) ||
            ResolveSocketAnimationSkeleton(em, graph, driver, mixer.target) != source) return;
        const auto guid = player.playingClip != Asset::kInvalidAssetGuid ? player.playingClip : player.clip;
        if (guid == Asset::kInvalidAssetGuid || !clipFor) return;
        const auto* clip = clipFor(guid);
        if (!clip || !clip->IsSkeletal() || !std::isfinite(player.currentTimeSeconds) ||
            !std::isfinite(clip->durationSeconds) || clip->durationSeconds <= 0.) return;
        ++claims;
        playback = {clip, std::clamp(static_cast<double>(player.currentTimeSeconds), 0.0, clip->durationSeconds),
                    mixer, player.finished && player.onFinish == AnimationFinishAction::ReturnToStart};
    });
    // Multiple active players for the same skeleton have no unique playhead; use the final pose
    // instead of guessing which clip supplied a track not present in the rig.
    return claims == 1U ? playback : PropPlayback{};
}

ObjectWorldFrame AsFrame(const SkeletonBonePose& pose) {
    return {pose.position, pose.rotation, pose.scale};
}
ObjectWorldFrame RestFrame(const SkeletonBone& bone) {
    return {bone.localPosition, bone.localRotation, bone.localScale};
}
bool RelativeFrame(const ObjectWorldFrame& world, const ObjectWorldFrame& parent, ObjectWorldFrame& result) {
    return TryMakeBoneAttachmentLocalTransform(world, parent, result.position, result.rotation, result.scale);
}
ObjectWorldFrame ComposeFrame(const ObjectWorldFrame& a, const ObjectWorldFrame& b) {
    return ComposeBoneAttachmentWorldFrame(a, b.position, b.rotation, b.scale);
}
bool SimilarFrame(const ObjectWorldFrame& a, const ObjectWorldFrame& b) {
    if (Math::Length(a.position-b.position) > 1.e-5F || Math::Length(a.scale-b.scale) > 1.e-5F) return false;
    Math::Quaternion x{}, y{};
    return Math::TryNormalize(a.rotation,x) && Math::TryNormalize(b.rotation,y) &&
        std::abs(x.x*y.x+x.y*y.y+x.z*y.z+x.w*y.w) > 0.999999F;
}

// Convert the source bone's motion relative to its closest shared ancestor into the destination
// hierarchy. Same-parent rigs reduce to ordinary local rest-corrected transfer. An inserted helper
// (e.g. source hand->helper->socket versus recipient hand->socket) never changes the meaning of a key.
bool ConvertSocketPose(const Skeleton3DComponent& sourceRig, const Skeleton3DComponent& holder,
                       std::uint32_t src, std::uint32_t dst, SkeletonBonePose& result) {
    const auto findParent = [](const Skeleton3DComponent& rig, std::uint32_t i) {
        return rig.bones[i].parentIndex;
    };
    const auto targetParent = findParent(holder,dst);
    const auto sourceParent = findParent(sourceRig,src);
    if (targetParent < 0) return false; // the prop never owns recipient root motion
    if (sourceParent >= 0 && static_cast<std::size_t>(sourceParent) < sourceRig.bones.size() &&
        static_cast<std::size_t>(targetParent) < holder.bones.size() &&
        sourceRig.bones[sourceParent].name == holder.bones[targetParent].name) {
        ObjectWorldFrame correction{};
        if (!RelativeFrame(RestFrame(holder.bones[dst]),RestFrame(sourceRig.bones[src]),correction)) return false;
        const auto live = ComposeFrame(AsFrame(sourceRig.pose[src]),correction);
        result = {live.position,live.rotation,live.scale};
        return true;
    }
    std::int32_t sa=-1, da=-1;
    for (std::int32_t d=targetParent; d>=0 && static_cast<std::size_t>(d)<holder.bones.size();
         d=holder.bones[d].parentIndex) {
        // Both imported hierarchies are validated parent-first. Guard malformed cycles regardless.
        if (holder.bones[d].parentIndex >= d) break;
        for (std::int32_t s=sourceParent; s>=0 && static_cast<std::size_t>(s)<sourceRig.bones.size();
             s=sourceRig.bones[s].parentIndex) {
            if (sourceRig.bones[s].parentIndex >= s) break;
            if (sourceRig.bones[s].name == holder.bones[d].name) { sa=s; da=d; break; }
        }
        if (da>=0) break;
    }
    // No shared ancestor means the relative motion cannot be interpreted safely.
    if (da<0) return false;
    ObjectWorldFrame sr{}, sc{}, sar{}, sac{}, dr{}, dar{}, dac{}, parent{};
    const ObjectWorldFrame identity{};
    if (!TryResolveSkeletonBoneRestWorldFrame(sourceRig,src,identity,sr) ||
        !TryResolveSkeletonBoneWorldFrame(sourceRig,src,identity,sc) ||
        !TryResolveSkeletonBoneRestWorldFrame(sourceRig,static_cast<std::uint32_t>(sa),identity,sar) ||
        !TryResolveSkeletonBoneWorldFrame(sourceRig,static_cast<std::uint32_t>(sa),identity,sac) ||
        !TryResolveSkeletonBoneRestWorldFrame(holder,dst,identity,dr) ||
        !TryResolveSkeletonBoneRestWorldFrame(holder,static_cast<std::uint32_t>(da),identity,dar) ||
        !TryResolveSkeletonBoneWorldFrame(holder,static_cast<std::uint32_t>(da),identity,dac) ||
        !TryResolveSkeletonBoneWorldFrame(holder,static_cast<std::uint32_t>(targetParent),identity,parent)) return false;
    ObjectWorldFrame srcRest{},srcLive{},dstRest{},correction{},local{};
    if (!RelativeFrame(sr,sar,srcRest) || !RelativeFrame(sc,sac,srcLive) ||
        !RelativeFrame(dr,dar,dstRest) || !RelativeFrame(dstRest,srcRest,correction) ||
        !RelativeFrame(ComposeFrame(dac,ComposeFrame(srcLive,correction)),parent,local)) return false;
    result={local.position,local.rotation,local.scale};
    return true;
}

Skeleton3DComponent BuildClipRig(const PropPlayback& playback) {
    Skeleton3DComponent rig;
    if (!playback.clip) return rig;
    for (const auto& b : playback.clip->rest)
        rig.bones.push_back({b.bone,b.parent,b.position,b.rotation,b.scale});
    rig.pose=GetSkeletonCurrentPose(rig);
    if (!playback.returnToRest)
        for (const auto& track : playback.clip->bones) {
            std::uint32_t i{};
            if (track.samples.empty() || !UniqueBone(rig,track.bone,i)) continue;
            const auto p=SampleAnimationTrack(track.samples,playback.time);
            rig.pose[i]={p.position,p.rotation,p.scale};
        }
    return rig;
}
}

void SyncLocalSocketBindings(IEntityManager& em, ISceneGraph& graph, const AnimationClipResolver& clipFor,
    bool includeGlobal, SocketBindingPassState& poses, LocalSocketTransformState& transforms,
    const std::function<void(const std::vector<Entity>&)>& finalizePoses) {
    struct Pair { Entity owner, source, holder, modelRoot; std::uint32_t from, to; };
    std::vector<Pair> pairs;
    std::unordered_map<Entity, unsigned> claims;
    em.ForEach<LocalSocketBinding3DComponent>([&](Entity owner, LocalSocketBinding3DComponent& b) {
        b.bound = false; b.matchedTracks = 0;
        if (!b.enabled || !IsLocalSocketBinding3DComponentValid(b) || !IsTicking(ResolvedTickMode(graph, owner), false)) return;
        Entity h{}, s{};
        if (!ResolveLocalPair(em, graph, owner, b, h, s)) return;
        const Entity scope = em.GetComponent<HierarchyComponent>(owner).parent;
        const Entity modelRoot = LocalModelRoot(em, s, scope);
        if (!em.IsAlive(modelRoot) || !em.HasComponent<TransformComponent>(modelRoot) ||
            Within(em, h, modelRoot) || Within(em, owner, modelRoot) ||
            em.HasComponent<BoneAttachment3DComponent>(modelRoot) || em.HasComponent<BoneAttachment3DComponent>(s)) return;
        for (Entity cursor = s; cursor != modelRoot && em.IsAlive(cursor);) {
            if (em.HasComponent<TransformComponent>(cursor) && em.GetComponent<TransformComponent>(cursor).topLevel) return;
            if (!em.HasComponent<HierarchyComponent>(cursor)) return;
            cursor = em.GetComponent<HierarchyComponent>(cursor).parent;
        }
        const auto& holder = em.GetComponent<Skeleton3DComponent>(h);
        const auto& source = em.GetComponent<Skeleton3DComponent>(s);
        if (!holder.enabled || !source.enabled || holder.ragdollWeight != 0.F || source.ragdollWeight != 0.F ||
            !IsTicking(ResolvedTickMode(graph,h),false) || !IsTicking(ResolvedTickMode(graph,s),false)) return;
        std::uint32_t from{},to{};
        if (!UniqueBone(source,b.sourceBone,from) || !UniqueBone(holder,b.holderBone,to)) return;
        pairs.push_back({owner,s,h,modelRoot,from,to});
        ++claims[s];++claims[h];
    });
    std::vector<SocketBindingRequest> requests;
    std::vector<Pair> active;
    for (const auto& p : pairs) {
        if (claims[p.source]!=1 || claims[p.holder]!=1) continue;
        auto& b=em.GetComponent<LocalSocketBinding3DComponent>(p.owner);
        const auto& src=em.GetComponent<Skeleton3DComponent>(p.source);
        const auto& holder=em.GetComponent<Skeleton3DComponent>(p.holder);
        Skeleton3DComponent working=holder;
        working.pose=GetSkeletonCurrentPose(holder);
        const auto playback=FindPropPlayback(em,graph,p.source,clipFor);
        const bool hasPose=src.pose.size()==src.bones.size() && !src.pose.empty();
        std::optional<Skeleton3DComponent> clipRig; // only if a recipient track has no live source bone
        SocketBindingRequest request{p.source,p.holder,{}};
        request.position=playback.mixer.animatePosition;
        request.rotation=playback.mixer.animateRotation;
        request.scale=playback.mixer.animateScale;
        const bool transfersChannels=request.position || request.rotation || request.scale;
        std::uint32_t maskRoot{};
        const bool maskAll=b.holderMaskRoot.empty();
        const bool maskValid=maskAll || UniqueBone(holder,b.holderMaskRoot,maskRoot);
        const auto inMask=[&](std::uint32_t index) {
            if (maskAll) return true;
            if (!maskValid) return false;
            for (std::size_t depth=0;depth<holder.bones.size() && index<holder.bones.size();++depth) {
                if (index==maskRoot) return true;
                const auto parent=holder.bones[index].parentIndex;
                if (parent<0) break;
                index=static_cast<std::uint32_t>(parent);
            }
            return false;
        };
        const auto makeIndex=[](const Skeleton3DComponent& rig) {
            std::unordered_map<std::string_view,std::uint32_t> index;
            index.reserve(rig.bones.size());
            for (std::uint32_t i=0;i<rig.bones.size();++i) {
                auto [at,inserted]=index.emplace(rig.bones[i].name,i);
                if (!inserted) at->second=kInvalidSkeletonBoneIndex;
            }
            return index;
        };
        const auto sourceIndex=makeIndex(src),holderIndex=makeIndex(holder);
        std::unordered_map<std::string_view,const Asset::AnimationAssetRestBone*> clipRestIndex;
        if (playback.clip) for (const auto& rest:playback.clip->rest) clipRestIndex.emplace(rest.bone,&rest);
        std::unordered_map<std::string_view,const Asset::AnimationAssetBoneTrack*> tracks;
        if (playback.clip)
            for (const auto& t:playback.clip->bones)
                if (!t.samples.empty()) {
                    auto [it,inserted]=tracks.emplace(t.bone,&t);
                    if (!inserted) it->second=nullptr; // fail closed for ambiguous tracks
                }
        for (std::uint32_t d=0;d<holder.bones.size();++d) {
            const auto& bone=holder.bones[d];
            if (!transfersChannels || bone.parentIndex<0 || !inMask(d)) continue;
            const auto dest=holderIndex.find(bone.name);
            if (dest==holderIndex.end() || dest->second!=d) continue;
            const auto t=tracks.find(bone.name);
            if (playback.clip && (t==tracks.end() || !t->second)) continue;
            const auto from=sourceIndex.find(bone.name);
            const bool inSource=from!=sourceIndex.end() && from->second!=kInvalidSkeletonBoneIndex;
            const std::uint32_t s=inSource?from->second:kInvalidSkeletonBoneIndex;
            std::uint32_t c{};
            const auto r=clipRestIndex.find(bone.name);
            const auto* clipRest=r==clipRestIndex.end()?nullptr:r->second;
            // The FBX importer emits a one-sample track for every unchanged rest bone.
            // These are not a prop animation claim, and must not erase independent locomotion.
            if (playback.clip && t->second->samples.size()==1U && (clipRest || inSource)) {
                const auto base=clipRest?ObjectWorldFrame{clipRest->position,clipRest->rotation,clipRest->scale}:RestFrame(src.bones[s]);
                const auto& first=t->second->samples.front().pose;
                // A static local key can still carry motion through an extra source parent.
                // Only ignore it when the two immediate parent frames actually correspond.
                bool sameParent=false;
                const auto dp=bone.parentIndex;
                if (inSource && src.bones[s].parentIndex>=0)
                    sameParent=src.bones[src.bones[s].parentIndex].name==holder.bones[dp].name;
                else if (clipRest && clipRest->parent>=0 &&
                         static_cast<std::size_t>(clipRest->parent)<playback.clip->rest.size())
                    sameParent=playback.clip->rest[clipRest->parent].bone==holder.bones[dp].name;
                if (sameParent && SimilarFrame({first.position,first.rotation,first.scale},base)) continue;
            }
            SkeletonBonePose posed{};
            if (inSource && hasPose) {
                if (!ConvertSocketPose(src,working,s,d,posed)) continue;
            } else if (playback.clip && clipRest) {
                if (!clipRig) clipRig=BuildClipRig(playback);
                if (!UniqueBone(*clipRig,bone.name,c) || !ConvertSocketPose(*clipRig,working,c,d,posed)) continue;
            } else if (playback.clip && !inSource && !playback.returnToRest) {
                // Animation-only clips may contain named recipient tracks without an embedded rig.
                // These tracks are already authored in recipient-local axes; no source bone is required.
                const auto sampled=SampleAnimationTrack(t->second->samples,playback.time);
                posed={sampled.position,sampled.rotation,sampled.scale};
            } else continue;
            Math::Quaternion q{};
            if (!Math::IsFinite(posed.position) || !Math::IsFinite(posed.scale) ||
                !Math::TryNormalize(posed.rotation,q)) continue;
            posed.rotation=q;
            auto& out=working.pose[d];
            if (request.position) out.position=posed.position;
            if (request.rotation) out.rotation=posed.rotation;
            if (request.scale) out.scale=posed.scale;
            request.tracks.push_back({bone.name,{out.position,out.rotation,out.scale},1.F});
        }
        ObjectWorldFrame holderSocket{};
        if (!TryResolveSkeletonBoneWorldFrame(working,p.to,ComposeSceneObjectWorldFrame(em,p.holder),holderSocket)) continue;
        auto result=em.GetComponent<TransformComponent>(p.modelRoot);
        if (!SocketLocalTransform(em,p.source,p.modelRoot,src,p.from,b.useSourceRestFrame,
            ComposeBoneAttachmentWorldFrame(holderSocket,b.offsetPosition,b.offsetRotation,{1.F,1.F,1.F}),result)) continue;
        b.matchedTracks=static_cast<std::uint32_t>(request.tracks.size());
        requests.push_back(std::move(request));
        active.push_back(p);
    }
    const auto firstTransfer=poses.size();
    static_cast<void>(ApplySocketBindings(em,graph,poses,requests,includeGlobal));
    if (finalizePoses) {
        std::vector<Entity> affected;
        for (std::size_t i=firstTransfer;i<poses.size();++i)
            if (poses[i].receivingTransfer) affected.push_back(poses[i].holder);
        finalizePoses(affected);
    }
    for (const auto& p:active) {
        auto& b=em.GetComponent<LocalSocketBinding3DComponent>(p.owner);
        const auto& holder=em.GetComponent<Skeleton3DComponent>(p.holder);
        const auto& source=em.GetComponent<Skeleton3DComponent>(p.source);
        ObjectWorldFrame goal{};
        if (!TryResolveSkeletonBoneWorldFrame(holder,p.to,ComposeSceneObjectWorldFrame(em,p.holder),goal)) continue;
        auto& current=em.GetComponent<TransformComponent>(p.modelRoot);
        auto result=current;
        if (!SocketLocalTransform(em,p.source,p.modelRoot,source,p.from,b.useSourceRestFrame,
            ComposeBoneAttachmentWorldFrame(goal,b.offsetPosition,b.offsetRotation,{1.F,1.F,1.F}),result)) continue;
        transforms.push_back({p.modelRoot,current,result});
        current=result;
        if (em.HasComponent<WorldTransformComponent>(p.modelRoot))
            em.GetComponent<WorldTransformComponent>(p.modelRoot).dirty=true;
        b.bound=true;
    }
}

} // namespace AE::Scene
