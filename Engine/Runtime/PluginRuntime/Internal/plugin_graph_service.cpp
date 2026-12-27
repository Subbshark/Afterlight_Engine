// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "plugin_runtime_internal.h"

#include "animation_external_node.h"
#include "collider_component.h"
#include "animation_graph_component.h"
#include "plugin_host_context.h"
#include "skeleton_3d.h"
#include "time_pose_contract.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_set>

/// What a plugin sees of a node and of a step: windows onto the engine's own records, valid for one call.
struct AeGraphNodeView {
    const AE::Scene::AnimationGraphNode* node = nullptr;
};

struct AeGraphStepContext {
    const std::vector<AE::Scene::AnimationParameter>* parameters = nullptr;
};

namespace AE::PluginRuntime {

namespace {

std::uint32_t CopyOut(const std::string& text, char* buffer, const std::uint32_t capacity) {
    const std::uint32_t needed = static_cast<std::uint32_t>(text.size() + 1U);
    if (buffer != nullptr && capacity > 0U) {
        const std::uint32_t count = std::min<std::uint32_t>(capacity - 1U, static_cast<std::uint32_t>(text.size()));
        std::memcpy(buffer, text.data(), count);
        buffer[count] = '\0';
    }
    return needed;
}

std::string TextOut(std::uint32_t (*copy)(void*, char*, std::uint32_t), void* user) {
    std::string text(256U, '\0');
    std::uint32_t needed = copy(user, text.data(), static_cast<std::uint32_t>(text.size()));
    if (needed == 0U) {
        return {};
    }
    if (needed > text.size()) {
        text.assign(needed, '\0');
        copy(user, text.data(), static_cast<std::uint32_t>(text.size()));
    }
    text.resize(std::strlen(text.c_str()));
    return text;
}

Math::Vector3 RouteVector(const float v[3]) { return {v[0],v[1],v[2]}; }
void CopyRouteVector(Math::Vector3 v,float out[3]) { out[0]=v.x; out[1]=v.y; out[2]=v.z; }
uint64_t RouteEntity(Scene::Entity e) {
    if (e == Scene::kInvalidEntity) return 0;
    return (static_cast<uint64_t>(e.generation)<<32U) | e.index;
}
Scene::Entity RouteEntity(uint64_t id) {
    return id ? Scene::Entity{static_cast<uint32_t>(id),static_cast<uint32_t>(id>>32U)} : Scene::kInvalidEntity;
}

/// What a registered type shares with its instances. The instances may outlive the plugin's library only as empty shells:
/// when the plugin unloads, `Retire` destroys what is alive through the plugin and the shells do nothing after.
struct Binding final {
    AeGraphNodeType type{};
    std::string name;
    std::string displayName, category, sceneTargetLabel;
    Scene::AnimationExternalPresentation::Icon icon{};
    Scene::AnimationExternalPresentation::Target target{};
    std::mutex mutex;
    mutable std::shared_mutex calls;
    std::unordered_set<void*> live;
    std::atomic<bool> alive{true};

    void* Adopt(void* instance) {
        if (instance != nullptr) {
            std::scoped_lock lock(mutex);
            live.insert(instance);
        }
        return instance;
    }
    /// Destroys `instance` through the plugin if it is still the plugin's to destroy.
    void Release(void* instance) {
        std::unique_lock call(calls);
        if (instance == nullptr) {
            return;
        }
        {
            std::scoped_lock lock(mutex);
            if (!alive.load() || live.erase(instance) == 0U) {
                return;
            }
        }
        type.destroy(type.user, instance);
    }
    void Retire() {
        std::unique_lock call(calls);
        std::unordered_set<void*> rest;
        {
            std::scoped_lock lock(mutex);
            alive.store(false);
            rest.swap(live);
        }
        for (void* instance : rest) {
            type.destroy(type.user, instance);
        }
    }
};

class Instance final : public Scene::IAnimationExternalNodeInstance {
public:
    Instance(std::shared_ptr<Binding> binding, void* handle) : m_binding(std::move(binding)), m_handle(handle) {}
    ~Instance() override {
        m_binding->Release(m_handle);
    }
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;

    [[nodiscard]] std::unique_ptr<Scene::IAnimationExternalInstance> Clone() const override {
        std::scoped_lock instanceGuard(m_instanceMutex);
        std::shared_lock callGuard(m_binding->calls);
        if (!m_binding->alive.load()) {
            return nullptr;
        }
        void* const copy = m_binding->Adopt(m_binding->type.clone(m_binding->type.user, m_handle));
        return copy != nullptr ? std::make_unique<Instance>(m_binding, copy) : nullptr;
    }

    [[nodiscard]] std::optional<Scene::AnimationExternalPlayback> Step(const Scene::AnimationExternalContext& context) override {
        std::scoped_lock instanceGuard(m_instanceMutex);
        std::shared_lock callGuard(m_binding->calls);
        if (!m_binding->alive.load()) {
            return std::nullopt;
        }
        AeGraphStepContext view{&context.parameters};
        AeGraphStep step{};
        step.structSize = sizeof(step);
        step.playbackCapabilities = AE_GRAPH_PLAYBACK_RATE_ONLY;
        step.deltaSeconds = context.deltaSeconds;
        step.playingClip = context.playingClip.value;
        step.playingTimeSeconds = context.playingTimeSeconds;
        step.playing = context.playing ? 1 : 0;
        step.graphNodeId = context.node.id;
        if (context.liveOwner != Scene::kInvalidEntity) {
            step.ownerIndex = context.liveOwner.index;
            step.ownerGeneration = context.liveOwner.generation;
            step.isLive = 1;
        }
        AeGraphControllerMotion motion{};
        if (const auto* m = context.controllerMotion) {
            motion = {sizeof(motion), m->grounded ? 1U : 0U, m->braking ? 1U : 0U, m->blocked ? 1U : 0U,
                (static_cast<uint64_t>(m->source.generation) << 32U) | m->source.index, m->sequence,
                m->seconds,m->remainingStopMetres,
                {m->actual.x,m->actual.y,m->actual.z}, {m->desired.x,m->desired.y,m->desired.z},
                {m->travel.x,m->travel.y,m->travel.z}, {m->position.x,m->position.y,m->position.z},
                {m->right.x,m->right.y,m->right.z}, {m->forward.x,m->forward.y,m->forward.z}};
            step.controllerMotion = &motion;
        }
        if (context.publishTrajectory) {
            step.trajectoryContext=const_cast<Scene::AnimationExternalContext*>(&context);
            step.publishTrajectory=[](void* opaque,const AeGraphTrajectoryTrace* trace) {
                if (!opaque || !trace || trace->pastCount>3) return;
                const auto& ctx=*static_cast<const Scene::AnimationExternalContext*>(opaque);
                std::array<std::array<float,4>,5> query{};
                std::array<Math::Vector3,3> past{};
                std::array<std::int32_t,5> stages{};
                for (std::size_t i=0;i<query.size();++i) {
                    for (std::size_t j=0;j<query[i].size();++j) {
                        if (!std::isfinite(trace->query[i][j])) return;
                        query[i][j]=trace->query[i][j];
                    }
                    if (query[i][0]<=0.F || (i && query[i][0]<=query[i-1][0])) return;
                    stages[i]=trace->stageRows[i];
                }
                for (std::size_t i=0;i<trace->pastCount;++i) {
                    past[i]={trace->past[i][0],trace->past[i][1],trace->past[i][2]};
                    if (!Math::IsFinite(past[i])) return;
                }
                ctx.publishTrajectory(query,past,trace->pastCount,stages);
            };
        }
        AeGraphPlaybackStatus playbackStatus{};
        if (context.hasPlaybackStatus) {
            playbackStatus = {sizeof(playbackStatus), context.playingAtEnd ? 1U : 0U,
                context.pendingClip.value, context.unavailableClip.value, context.playingDurationSeconds};
            step.playbackStatus = &playbackStatus;
        }
        AeGraphPlayback out{};
        out.structSize = sizeof(out);
        if (m_binding->type.step(m_binding->type.user, m_handle, &view, &step, &out) == 0) {
            return std::nullopt;
        }
        Scene::AnimationExternalPlayback playback;
        playback.clip = Asset::AssetGuid{out.clip};
        playback.timeSeconds = out.timeSeconds;
        playback.speed = out.speed;
        playback.loop = out.loop != 0;
        playback.fadeSeconds = out.fadeSeconds;
        if (!std::isfinite(playback.timeSeconds) || playback.timeSeconds < 0.0 ||
            !std::isfinite(playback.speed) || !std::isfinite(playback.fadeSeconds) || playback.fadeSeconds < 0.0F)
            return std::nullopt;
        if (out.structSize >= offsetof(AeGraphPlayback, flags) + sizeof(out.flags)) {
            constexpr auto known = AE_GRAPH_PLAYBACK_RATE_ONLY | AE_GRAPH_PLAYBACK_POSE_SETTLE |
                AE_GRAPH_PLAYBACK_PLANTED_SETTLE | AE_GRAPH_PLAYBACK_KEEP_SETTLE_FACING;
            if ((out.flags & ~known) != 0U) return std::nullopt;
            playback.rateOnly = (out.flags & AE_GRAPH_PLAYBACK_RATE_ONLY) != 0U;
            playback.poseSettle = (out.flags & AE_GRAPH_PLAYBACK_POSE_SETTLE) != 0U;
            playback.plantedSettle = (out.flags & AE_GRAPH_PLAYBACK_PLANTED_SETTLE) != 0U;
            playback.keepSettleFacing = (out.flags & AE_GRAPH_PLAYBACK_KEEP_SETTLE_FACING) != 0U;
            if ((playback.rateOnly && playback.poseSettle) ||
                ((playback.plantedSettle || playback.keepSettleFacing) && !playback.poseSettle))
                return std::nullopt;
        }
        return playback;
    }

    [[nodiscard]] bool IsPoseModifier() const noexcept override { return m_binding->type.modifyPose != nullptr; }
    [[nodiscard]] bool IsRootWarp() const noexcept override { return m_binding->type.stepRootWarp != nullptr; }
    [[nodiscard]] bool WaitsForRootWarp() const noexcept override {
        return (m_binding->type.flags & AE_GRAPH_NODE_WAIT_FOR_ROOT_WARP) != 0U;
    }
    [[nodiscard]] std::optional<Scene::AnimationRootWarpWindow> RootWarpWindow() override {
        std::scoped_lock guard(m_instanceMutex);
        std::shared_lock calls(m_binding->calls);
        AeGraphWarpWindow out{};
        if (!m_binding->alive.load() || !IsRootWarp() ||
            m_binding->type.rootWarpWindow(m_binding->type.user, m_handle, &out) == 0) return std::nullopt;
        if (!std::isfinite(out.startSeconds) || !std::isfinite(out.endSeconds) || out.startSeconds < 0 ||
            out.endSeconds <= out.startSeconds || !std::isfinite(out.markerOffsetXZ[0]) ||
            !std::isfinite(out.markerOffsetXZ[1]) || !std::isfinite(out.markerYawOffset)) return std::nullopt;
        return Scene::AnimationRootWarpWindow{out.startSeconds, out.endSeconds,
            {out.markerOffsetXZ[0], out.markerOffsetXZ[1]}, out.markerYawOffset};
    }
    [[nodiscard]] Scene::AnimationRootWarpOutput StepRootWarp(const Scene::AnimationRootWarpFrame& f) override {
        std::scoped_lock guard(m_instanceMutex);
        std::shared_lock calls(m_binding->calls);
        if (!m_binding->alive.load() || !IsRootWarp()) return {};
        const AeGraphWarpStep in{f.before, f.now, f.deltaSeconds, {f.rawBefore.x,f.rawBefore.y},
            {f.rawNow.x,f.rawNow.y}, {f.rawEnd.x,f.rawEnd.y}, {f.actor.x,f.actor.y}, {f.target.x,f.target.y},
            f.actorYaw,f.targetYaw,f.skeletonYaw,f.skeletonScale,f.clip.value,f.valid ? 1U : 0U};
        AeGraphWarpOutput out{AE_GRAPH_WARP_UNAVAILABLE,{},0};
        m_binding->type.stepRootWarp(m_binding->type.user, m_handle, &in, &out);
        if (out.status > AE_GRAPH_WARP_UNAVAILABLE || !std::isfinite(out.moveXZ[0]) ||
            !std::isfinite(out.moveXZ[1]) || !std::isfinite(out.yaw)) return {};
        return {static_cast<Scene::AnimationRootWarpStatus>(out.status), {out.moveXZ[0],out.moveXZ[1]}, out.yaw};
    }

    void ModifyPose(const Scene::AnimationExternalContext &context, std::span<const Scene::SkeletonBone> bones,
                    std::span<Core::TransformPose> pose) override {
        std::scoped_lock instanceGuard(m_instanceMutex);
        std::shared_lock callGuard(m_binding->calls);
        if (!m_binding->alive.load() || !IsPoseModifier() || bones.size() != pose.size() ||
            pose.size() > Scene::kMaximumSkeletonBones)
            return;
        std::array<AeGraphPoseBone, Scene::kMaximumSkeletonBones> names{};
        std::array<AeBoneTransform, Scene::kMaximumSkeletonBones> local{};
        std::array<AeBoneTransform, Scene::kMaximumSkeletonBones> rest{};
        for (std::size_t i = 0; i < pose.size(); ++i) {
            names[i] = {bones[i].name.c_str(), bones[i].parentIndex};
            const auto &p = pose[i];
            local[i] = {{p.position.x, p.position.y, p.position.z},
                        {p.rotation.x, p.rotation.y, p.rotation.z, p.rotation.w},
                        {p.scale.x, p.scale.y, p.scale.z}};
            const auto &b = bones[i];
            rest[i] = {{b.localPosition.x, b.localPosition.y, b.localPosition.z},
                       {b.localRotation.x, b.localRotation.y, b.localRotation.z, b.localRotation.w},
                       {b.localScale.x, b.localScale.y, b.localScale.z}};
        }
        static_assert(static_cast<uint32_t>(Scene::ColliderShapeType::Box) == AE_GRAPH_TARGET_BOX &&
                      static_cast<uint32_t>(Scene::ColliderShapeType::Sphere) == AE_GRAPH_TARGET_SPHERE &&
                      static_cast<uint32_t>(Scene::ColliderShapeType::Capsule) == AE_GRAPH_TARGET_CAPSULE &&
                      static_cast<uint32_t>(Scene::ColliderShapeType::Cylinder) == AE_GRAPH_TARGET_CYLINDER);
        AeGraphTargetSphere sphere{};
        AeGraphTargetPrimitive primitive{};
        if (context.targetPrimitive && !context.targetPrimitive->sampleMesh) {
            const auto &s = *context.targetPrimitive;
            sphere = {{s.center.x, s.center.y, s.center.z}, s.radius};
            primitive = {{s.center.x, s.center.y, s.center.z},
                         {s.rotation.x, s.rotation.y, s.rotation.z, s.rotation.w},
                         {s.halfExtents.x, s.halfExtents.y, s.halfExtents.z}, s.radius, s.height, s.shape};
        }
        AeGraphTargetMesh mesh{
            context.targetPrimitive ? &*context.targetPrimitive : nullptr,
            [](const void* raw, const float a[3], const float b[3], float nearest[3]) -> float {
                const auto& target = *static_cast<const Scene::AnimationSceneGripTarget*>(raw);
                Math::Vector3 out{};
                const float distance = target.sampleMesh({a[0], a[1], a[2]}, {b[0], b[1], b[2]},
                    nearest ? &out : nullptr);
                if (nearest) {
                    nearest[0] = out.x; nearest[1] = out.y; nearest[2] = out.z;
                }
                return distance;
            }};
        const bool hasMesh = context.targetPrimitive && context.targetPrimitive->sampleMesh;
        AeGraphTargetMotion motion{};
        const bool hasMotion = context.targetPrimitive && context.targetPrimitive->sourceEntity != Scene::kInvalidEntity;
        if (hasMotion) {
            const auto& s = *context.targetPrimitive;
            motion.entity = (static_cast<uint64_t>(s.sourceEntity.generation) << 32) | s.sourceEntity.index;
            motion.geometry = s.meshRevision;
            motion.origin[0] = s.center.x;
            motion.origin[1] = s.center.y;
            motion.origin[2] = s.center.z;
            if (hasMesh) {
                std::copy_n(s.meshBasis, 9, motion.signature);
            } else {
                if (s.shape != AE_GRAPH_TARGET_SPHERE)
                    std::copy_n(primitive.rotation, 4, motion.signature);
                std::copy_n(primitive.halfExtents, 3, motion.signature + 4);
                motion.signature[7] = s.radius;
                motion.signature[8] = s.height;
                motion.geometry = UINT64_MAX - s.shape;
            }
        }
        AeGraphFootContact contact{};
        const bool requested = (m_binding->type.flags & AE_GRAPH_NODE_FOOT_CONTACT) != 0U;
        const bool terrain = (m_binding->type.flags & AE_GRAPH_NODE_TERRAIN_CONTACT) != 0U;
        struct TerrainCall { const Scene::AnimationGroundFrame* ground; mutable unsigned remaining; };
        TerrainCall terrainCall{context.ground, 16};
        if (requested && context.ground && (context.ground->levelBox || terrain) &&
            context.liveOwner != Scene::kInvalidEntity) {
            const auto& g = *context.ground;
            const auto token = [](Scene::Entity e) {
                return (static_cast<uint64_t>(e.generation) << 32U) | e.index;
            };
            contact = {sizeof(contact), AE_GRAPH_FOOT_CONTACT_VERSION, token(context.liveOwner),
                token(g.skeleton), token(g.support), {g.position.x, g.position.y, g.position.z},
                {g.rotation.x, g.rotation.y, g.rotation.z, g.rotation.w}, g.scale, g.groundY,
                {g.minXZ.x, g.minXZ.y}, {g.maxXZ.x, g.maxXZ.y},
                {context.contacts.left, context.contacts.right}, g.stepSeconds, nullptr, nullptr};
            if (!g.levelBox) {
                // v4-style consumers must not solve a flat plane on terrain.
                contact.minXZ[0] = contact.maxXZ[0] = 0.F;
            }
            if (terrain && g.terrainDown) {
                contact.version = AE_GRAPH_TERRAIN_CONTACT_VERSION;
                contact.terrainContext = &terrainCall;
                contact.terrainDown = [](const void* raw, const float* from, float distance, AeGraphTerrainHit* out) -> int32_t {
                    if (!raw || !from || !out || !(distance > 0.F && distance <= 1.5F)) return 0;
                    const auto& call = *static_cast<const TerrainCall*>(raw);
                    const Math::Vector3 origin{from[0],from[1],from[2]};
                    if (!call.remaining || !Math::IsFinite(origin) ||
                        Math::LengthSquared(origin - call.ground->position) > 9.F * call.ground->scale * call.ground->scale)
                        return 0;
                    --call.remaining;
                    try {
                        const auto hit = call.ground->terrainDown(origin, distance);
                        if (!hit || hit->surface == Scene::kInvalidEntity ||
                            !Math::IsFinite(hit->position) || !Math::IsFinite(hit->normal)) return 0;
                        out->surface = (static_cast<uint64_t>(hit->surface.generation) << 32U) | hit->surface.index;
                        CopyRouteVector(hit->position, out->position);
                        CopyRouteVector(hit->normal, out->normal);
                        return 1;
                    } catch (...) { return 0; }
                };
            }
        }
        AeGraphLookTarget look{};
        if (const auto& source = context.lookTarget) {
            look = {sizeof(look), source->alpha > 0.F ? 1U : 0U,
                {source->position.x, source->position.y, source->position.z},
                source->aimedBone, source->targetBone, source->alpha};
        }
        AeGraphPose view{sizeof(AeGraphPose), static_cast<uint32_t>(pose.size()), names.data(), local.data(), rest.data(),
                         context.targetPrimitive && !hasMesh && primitive.shape == AE_GRAPH_TARGET_SPHERE ? &sphere : nullptr,
                         context.targetPrimitive && !hasMesh ? &primitive : nullptr, hasMesh ? &mesh : nullptr,
                         hasMotion ? &motion : nullptr, contact.structSize ? &contact : nullptr,
                         look.structSize ? &look : nullptr};
        const AeGraphStepContext step{&context.parameters};
        if (m_binding->type.modifyPose(m_binding->type.user, m_handle, &step, context.deltaSeconds, &view) != AE_OK)
            return;
        // Validate the entire output before committing any bone. Plugins cannot stretch the skeleton.
        for (std::size_t i = 0; i < pose.size(); ++i) {
            float length = 0.0F;
            for (float q : local[i].rotation) {
                if (!std::isfinite(q))
                    return;
                length += q * q;
            }
            if (!std::isfinite(length) || length < 1.0e-8F)
                return;
        }
        for (std::size_t i = 0; i < pose.size(); ++i) {
            const auto &q = local[i].rotation;
            const auto &original = pose[i].rotation;
            if (q[0] == original.x && q[1] == original.y && q[2] == original.z && q[3] == original.w)
                continue;
            const float inverse = 1.0F / std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
            pose[i].rotation = Math::Quaternion{q[0] * inverse, q[1] * inverse, q[2] * inverse, q[3] * inverse};
        }
    }
    [[nodiscard]] std::string Explain() const override {
        std::scoped_lock instanceGuard(m_instanceMutex);
        std::shared_lock callGuard(m_binding->calls);
        if (!m_binding->alive.load() || m_binding->type.explain == nullptr) {
            return {};
        }
        struct Call {
            const Binding *binding;
            void *handle;
        } call{m_binding.get(), m_handle};
        return TextOut(
            [](void* raw, char* buffer, const std::uint32_t capacity) {
                const auto* c = static_cast<Call*>(raw);
                return c->binding->type.explain(c->binding->type.user, c->handle, buffer, capacity);
            },
            &call);
    }

private:
    std::shared_ptr<Binding> m_binding;
    void* m_handle;
    mutable std::mutex m_instanceMutex;
};

/// How much of `AeGraphNodeType` a plugin built before `describe` filled in.
constexpr std::uint32_t DescribeEnd() {
    return static_cast<std::uint32_t>(offsetof(AeGraphNodeType, describe) + sizeof(AeGraphNodeType::describe));
}
constexpr std::uint32_t kRequiredTypeSize = static_cast<std::uint32_t>(offsetof(AeGraphNodeType, describe));

class NodeType final : public Scene::IAnimationExternalNodeType {
public:
    explicit NodeType(std::shared_ptr<Binding> binding) : m_binding(std::move(binding)) {}

    [[nodiscard]] bool IsPoseModifier() const noexcept override { return m_binding->type.modifyPose != nullptr; }
    [[nodiscard]] bool IsRootWarp() const noexcept override { return m_binding->type.stepRootWarp != nullptr; }
    [[nodiscard]] std::string_view TypeName() const noexcept override {
        return m_binding->name;
    }
    [[nodiscard]] Scene::AnimationExternalPresentation Presentation() const noexcept override {
        return {m_binding->displayName, m_binding->category, m_binding->sceneTargetLabel,
                m_binding->icon, m_binding->target};
    }
    [[nodiscard]] std::optional<Scene::AnimationTargetGuide> TargetGuide(const Scene::AnimationGraphNode& node) const override {
        std::shared_lock guard(m_binding->calls);
        if (!m_binding->alive.load()) return std::nullopt;
        const AeGraphNodeView view{&node};
        AeGraphTargetGuide out{};
        const bool translate = m_binding->type.targetGuide &&
            m_binding->type.targetGuide(m_binding->type.user, &view, &out) == 1;
        const auto asString=[](auto& text) { text[sizeof(text)-1]='\0'; return std::string{text}; };
        Scene::AnimationTargetGuide g;
        g.canTranslate = translate;
        if (m_binding->type.targetGuideRotation) {
            AeGraphTargetRotation offered{};
            if (m_binding->type.targetGuideRotation(m_binding->type.user, &view, &offered) == 1) {
                Scene::AnimationTargetRotation rotation;
                rotation.frameBone = asString(offered.frameBone);
                rotation.pivotBone = asString(offered.pivotBone);
                rotation.rotation = {offered.rotation[0], offered.rotation[1], offered.rotation[2], offered.rotation[3]};
                Math::Quaternion normalized;
                bool valid = Math::TryNormalize(rotation.rotation, normalized);
                for (std::size_t i = 0; i < rotation.keys.size(); ++i) {
                    rotation.keys[i] = asString(offered.rotationKeys[i]);
                    const auto previousEnd = rotation.keys.begin() + i;
                    valid = valid && !rotation.keys[i].empty() &&
                            std::find(rotation.keys.begin(), previousEnd, rotation.keys[i]) == previousEnd;
                }
                if (valid) g.rotation = std::move(rotation);
            }
        }
        if (!translate) {
            if (!g.rotation || g.rotation->pivotBone.empty()) return std::nullopt;
            return g;
        }
        g.label=asString(out.label); g.frameBone=asString(out.frameBone); g.distanceKey=asString(out.distanceKey);
        for (std::size_t i=0;i<3;++i) {
            g.measureBones[i]=asString(out.measureBones[i]); g.offsetKeys[i]=asString(out.offsetKeys[i]);
            if (g.distanceKey.empty() && g.offsetKeys[i].empty()) return std::nullopt;
        }
        g.offset=RouteVector(out.offset); g.aimAxis=RouteVector(out.aimAxis);
        g.aimDistance=out.aimDistance; g.sphereRadius=out.sphereRadius;
        if (!Math::IsFinite(g.offset) || !Math::IsFinite(g.aimAxis) ||
            !std::isfinite(g.aimDistance) || g.aimDistance<0 ||
            !std::isfinite(g.sphereRadius) || g.sphereRadius<0) return std::nullopt;
        if (m_binding->type.targetGuideLines) {
            AeGraphGuideLines lines{};
            m_binding->type.targetGuideLines(m_binding->type.user,&view,&lines);
            if (lines.count<=AE_GRAPH_GUIDE_MAX_LINES) for (std::uint32_t i=0;i<lines.count;++i) {
                auto& l=lines.lines[i];
                if (l.from>AE_GRAPH_GUIDE_TARGET || l.to>AE_GRAPH_GUIDE_TARGET ||
                    l.measureFrom>AE_GRAPH_GUIDE_TARGET || l.measureTo>AE_GRAPH_GUIDE_TARGET ||
                    l.tone>AE_GRAPH_GUIDE_DIM || !(l.minimumLength>=0.F && l.minimumLength<=100.F)) continue;
                g.lines.push_back({l.from,l.to,l.measureFrom,l.measureTo,static_cast<Scene::AnimationOverlayTone>(l.tone),
                    (l.flags&AE_GRAPH_GUIDE_DASHED)!=0,(l.flags&AE_GRAPH_GUIDE_DOT_FROM)!=0,
                    (l.flags&AE_GRAPH_GUIDE_DOT_TO)!=0,l.minimumLength,asString(l.label)});
            }
        }
        return g;
    }
    [[nodiscard]] std::uint32_t SetupActions() const noexcept override { return m_binding->type.quickSetupActions; }
    [[nodiscard]] Scene::AnimationSetupPlan QuickSetup(const Scene::AnimationSetupRig& rig,
            Scene::AnimationSetupAction action) const override {
        const auto bit=static_cast<uint32_t>(action);
        std::shared_lock guard(m_binding->calls);
        if (!m_binding->alive.load() || !m_binding->type.quickSetup || !(SetupActions() & bit) ||
            rig.bones.empty() || rig.bones.size()>Scene::kMaximumSkeletonBones) return {};
        std::vector<AeGraphSetupBone> bones; bones.reserve(rig.bones.size());
        for (const auto& b : rig.bones)
            bones.push_back({b.name.c_str(),b.parent,{b.position.x,b.position.y,b.position.z},
                             {b.rotation.x,b.rotation.y,b.rotation.z,b.rotation.w}});
        const AeGraphSetupRig view{sizeof(AeGraphSetupRig),static_cast<uint32_t>(bones.size()),bones.data(),&rig,
            [](const void* raw,const char* role)->int32_t {
                const auto& r=static_cast<const Scene::AnimationSetupRig*>(raw)->role;
                if (!r || !role) return -1;
                try { return r(role); } catch (...) { return -1; }
            }};
        AeGraphSetupOutput out{};
        m_binding->type.quickSetup(m_binding->type.user,&view,bit,&out);
        Scene::AnimationSetupPlan answer;
        out.message[sizeof(out.message)-1]='\0'; answer.message=out.message;
        if (out.count>AE_GRAPH_SETUP_MAX_FIELDS) return {};
        for (uint32_t i=0;i<out.count;++i) {
            auto& f=out.fields[i]; f.key[sizeof(f.key)-1]='\0';
            if (!*f.key || std::ranges::any_of(answer.values,[&](const auto& v){return v.name==f.key;})) return {};
            if (f.isBone == 1 && f.bone<rig.bones.size())
                answer.values.push_back({f.key,Scene::AnimationExternalValueKind::Text,0,rig.bones[f.bone].name});
            else if (!f.isBone && std::isfinite(f.value))
                answer.values.push_back({f.key,Scene::AnimationExternalValueKind::Float,f.value,{}});
            else return {};
        }
        return answer;
    }
    [[nodiscard]] Scene::AnimationRoutePolicy RoutePolicy(const Scene::AnimationGraphNode& node) const override {
        std::shared_lock guard(m_binding->calls);
        if (!m_binding->alive.load() || !m_binding->type.routePolicy) return {};
        AeGraphRoutePolicy out{};
        const AeGraphNodeView view{&node};
        m_binding->type.routePolicy(m_binding->type.user,&view,&out);
        out.rootBone[sizeof(out.rootBone)-1]='\0';
        for (auto& wrist : out.wrist) wrist[sizeof(wrist)-1]='\0';
        return {(out.flags&AE_GRAPH_ROUTE_DEBUG)!=0,(out.flags&AE_GRAPH_ROUTE_AUTHORED_ROOT)!=0,
            (out.flags&AE_GRAPH_ROUTE_PLANT_HANDS)!=0,out.rootBone,{out.wrist[0],out.wrist[1]},
            out.reach,out.inset,out.lift,out.maxAdjustment};
    }
    [[nodiscard]] std::optional<Scene::AnimationContactWindow> ContactWindow(const Scene::AnimationGraphNode& node,
            double seconds,std::span<const Scene::AnimationContactMarker> markers) const override {
        std::shared_lock guard(m_binding->calls);
        if (!m_binding->alive.load() || !m_binding->type.contactWindow || markers.size()>4096) return std::nullopt;
        std::vector<AeGraphTimedMarker> in; in.reserve(markers.size());
        for (const auto& m:markers) in.push_back({m.name.c_str(),m.seconds});
        AeGraphContactWindow out{};
        const AeGraphNodeView view{&node};
        if (m_binding->type.contactWindow(m_binding->type.user,&view,seconds,in.data(),
                static_cast<uint32_t>(in.size()),&out)!=1 ||
            !(out.blend>0 && out.plant>=out.blend && out.release>out.plant && out.release+out.blend<=1.00001F))
            return std::nullopt;
        return Scene::AnimationContactWindow{out.plant,out.release,out.blend};
    }
    [[nodiscard]] bool CanPlanCharacterRoute() const noexcept override {
        return m_binding->type.planCharacterRoute != nullptr;
    }
    [[nodiscard]] Scene::AnimationCharacterRoute PlanCharacterRoute(const Scene::AnimationGraphNode& node,
            const Scene::AnimationCharacterRouteRequest& route) const override {
        std::shared_lock guard(m_binding->calls);
        const auto plan = m_binding->type.planCharacterRoute;
        if (!m_binding->alive.load() || !plan || !route.occupied || !route.sweep || !route.staticBounds ||
            !route.supported) return {};
        using Request = Scene::AnimationCharacterRouteRequest;
        const AeGraphRouteWorld world{sizeof(AeGraphRouteWorld),&route,
            [](const void* raw,const float* center)->int32_t {
                if (!center || !Math::IsFinite(RouteVector(center))) return 1;
                try { return static_cast<const Request*>(raw)->occupied(RouteVector(center)) ? 1 : 0; }
                catch (...) { return 1; }
            },
            [](const void* raw,const float* center,const float* move,float skin,AeGraphRouteHit* out)->int32_t {
                if (!center || !move || !out || !Math::IsFinite(RouteVector(center)) ||
                    !Math::IsFinite(RouteVector(move)) || !(skin >= 0 && skin <= .1F)) return 0;
                try {
                    const auto hit = static_cast<const Request*>(raw)->sweep(RouteVector(center),RouteVector(move),skin);
                    if (!hit) return 0;
                    out->entity=RouteEntity(hit->entity);
                    CopyRouteVector(hit->position,out->position); CopyRouteVector(hit->normal,out->normal);
                    out->travel=hit->travel;
                    return 1;
                } catch (...) { return 0; }
            },
            [](const void* raw,uint64_t entity,float* lo,float* hi)->int32_t {
                if (!entity || !lo || !hi) return 0;
                try {
                    const auto bounds=static_cast<const Request*>(raw)->staticBounds(RouteEntity(entity));
                    if (!bounds) return 0;
                    CopyRouteVector((*bounds)[0],lo); CopyRouteVector((*bounds)[1],hi);
                    return 1;
                } catch (...) { return 0; }
            },
            [](const void* raw,uint64_t entity,const float* center,const float* half)->int32_t {
                if (!entity || !center || !half || !Math::IsFinite(RouteVector(center)) ||
                    !Math::IsFinite(RouteVector(half))) return 0;
                try { return static_cast<const Request*>(raw)->supported(RouteEntity(entity),RouteVector(center),RouteVector(half)) ? 1 : 0; }
                catch (...) { return 0; }
            }};
        AeGraphCharacterRouteRequest request{sizeof(AeGraphCharacterRouteRequest),&world,{},{},{},route.canMantle ? 1U : 0U};
        CopyRouteVector(route.start,request.start); CopyRouteVector(route.half,request.half);
        CopyRouteVector(route.forward,request.forward);
        AeGraphCharacterRoute out{};
        const AeGraphNodeView view{&node};
        plan(m_binding->type.user,&view,&request,&out);
        Scene::AnimationCharacterRoute cooked;
        using Result = Scene::AnimationCharacterRouteResult;
        switch (out.result) {
            case AE_GRAPH_ROUTE_NO_OBSTACLE: cooked.result=Result::NoObstacle; break;
            case AE_GRAPH_ROUTE_UNSUPPORTED: cooked.result=Result::Unsupported; break;
            case AE_GRAPH_ROUTE_OUTSIDE_REACH: cooked.result=Result::OutsideReach; break;
            case AE_GRAPH_ROUTE_NO_LANDING: cooked.result=Result::NoLanding; break;
            case AE_GRAPH_ROUTE_ACCEPTED: cooked.result=Result::Accepted; break;
            default: return {};
        }
        const auto point = [flags=out.flags](uint32_t bit, const float v[3])->std::optional<Math::Vector3> {
            const auto p = RouteVector(v);
            return (flags & bit) && Math::IsFinite(p) ? std::optional{p} : std::nullopt;
        };
        cooked.probeEnd=point(AE_GRAPH_ROUTE_PROBED,out.probeEnd);
        cooked.obstacleCenter=point(AE_GRAPH_ROUTE_OBSTACLE,out.obstacleCenter);
        cooked.landing=point(AE_GRAPH_ROUTE_LANDING,out.landing);
        cooked.blocked=point(AE_GRAPH_ROUTE_BLOCKED,out.blocked);
        cooked.obstacleHalf=RouteVector(out.obstacleHalf);
        if (!Math::IsFinite(cooked.obstacleHalf) || cooked.obstacleHalf.x<0 || cooked.obstacleHalf.y<0 ||
            cooked.obstacleHalf.z<0) cooked.obstacleCenter.reset();
        cooked.mantle=(out.flags & AE_GRAPH_ROUTE_MANTLE)!=0;
        cooked.obstacle=RouteEntity(out.obstacle); cooked.support=RouteEntity(out.support);
        cooked.apexY=out.apexY; cooked.duration=out.duration;
        return cooked;
    }
    [[nodiscard]] std::optional<Scene::AnimationRouteCurve> RouteCurve(
            const Scene::AnimationGraphNode& node) const override {
        std::shared_lock guard(m_binding->calls);
        if (!m_binding->alive.load() || !m_binding->type.routeCurve) return std::nullopt;
        AeGraphRouteCurve out{};
        const AeGraphNodeView view{&node};
        if (m_binding->type.routeCurve(m_binding->type.user,&view,&out)!=1) return std::nullopt;
        return Scene::AnimationRouteCurve{out.horizontalStart,out.horizontalEnd,out.riseEnd,out.descentStart};
    }
    [[nodiscard]] std::optional<Math::Vector3> SurfaceContact(const Scene::AnimationGraphNode& node,
            const Scene::AnimationSurfaceContactRequest& contact) const override {
        std::shared_lock guard(m_binding->calls);
        if (!m_binding->alive.load() || !m_binding->type.surfaceContact || !contact.raycast ||
            contact.surface==Scene::kInvalidEntity || !Math::IsFinite(contact.authoredPoint) ||
            !Math::IsFinite(contact.characterStart) || !Math::IsFinite(contact.forward) ||
            !std::isfinite(contact.surfaceTop) || !(contact.probeReach>0 && contact.probeReach<=8.F)) return std::nullopt;
        const AeGraphSurfaceContactRequest request{sizeof(AeGraphSurfaceContactRequest),RouteEntity(contact.surface),
            {contact.characterStart.x,contact.characterStart.y,contact.characterStart.z},
            {contact.forward.x,contact.forward.y,contact.forward.z},
            {contact.authoredPoint.x,contact.authoredPoint.y,contact.authoredPoint.z},
            contact.surfaceTop,contact.probeReach,&contact,
            [](const void* raw,const float* from,const float* direction,float distance,AeGraphSurfaceHit* out)->int32_t {
                if (!out || !from || !direction || !(distance>0 && distance<=8.F)) return 0;
                const auto origin=RouteVector(from), axis=RouteVector(direction);
                if (!Math::IsFinite(origin) || !Math::IsFinite(axis) ||
                    std::abs(Math::LengthSquared(axis)-1.F)>.001F) return 0;
                try {
                    const auto hit=static_cast<const Scene::AnimationSurfaceContactRequest*>(raw)->raycast(origin,axis,distance);
                    if (!hit || !Math::IsFinite(hit->position) || !Math::IsFinite(hit->normal)) return 0;
                    out->entity=RouteEntity(hit->entity);
                    CopyRouteVector(hit->position,out->position); CopyRouteVector(hit->normal,out->normal);
                    return 1;
                } catch (...) { return 0; }
            }};
        const AeGraphNodeView view{&node};
        float out[3]{};
        if (m_binding->type.surfaceContact(m_binding->type.user,&view,&request,out)!=1 ||
            !Math::IsFinite(RouteVector(out))) return std::nullopt;
        return RouteVector(out);
    }
    [[nodiscard]] Scene::AnimationRouteOverlay RouteOverlay(const Scene::TraversalDebugTrace& trace) const override {
        std::shared_lock guard(m_binding->calls);
        if (!m_binding->alive.load() || !m_binding->type.routeOverlay ||
            trace.path.size()>AE_GRAPH_MAX_ROOT_ROUTE_KEYS) return {};
        const auto point=[](Math::Vector3 v) { return AeGraphPoint3{{v.x,v.y,v.z}}; };
        std::vector<AeGraphPoint3> path; path.reserve(trace.path.size());
        for (const auto p : trace.path) path.push_back(point(p));
        const std::uint32_t flags=(trace.mantle?AE_GRAPH_ROUTE_MANTLE:0U) |
            (trace.probed?AE_GRAPH_ROUTE_PROBED:0U) | (trace.obstacleCenter?AE_GRAPH_ROUTE_OBSTACLE:0U) |
            (trace.landingCenter?AE_GRAPH_ROUTE_LANDING:0U) | (trace.blockedCenter?AE_GRAPH_ROUTE_BLOCKED:0U);
        const AeGraphRouteTrace info{sizeof(AeGraphRouteTrace),static_cast<std::uint32_t>(trace.state),flags,
            static_cast<std::uint32_t>(path.size()),point(trace.start),point(trace.probeEnd),point(trace.halfExtents),
            point(trace.reached),point(trace.obstacleCenter.value_or(Math::Vector3{})),point(trace.obstacleHalf),
            point(trace.landingCenter.value_or(Math::Vector3{})),point(trace.blockedCenter.value_or(Math::Vector3{})),
            path.data(),trace.reason.c_str()};
        using Cmd=Scene::AnimationOverlayCommand;
        using Tone=Scene::AnimationOverlayTone;
        struct Writer {
            Scene::AnimationRouteOverlay result;
            void Draw(Cmd::Kind kind,const float* a,const float* b,std::uint32_t tone,float pixels,float size=0.F) {
                if (result.commands.size()>=2U*AE_GRAPH_MAX_ROOT_ROUTE_KEYS || !a ||
                    tone>AE_GRAPH_OVERLAY_ERROR || !(pixels>0.F && pixels<=12.F) ||
                    !Math::IsFinite(RouteVector(a)) || (b && !Math::IsFinite(RouteVector(b)))) return;
                const auto end=b ? RouteVector(b) : Math::Vector3{};
                if (kind==Cmd::Kind::Box && (end.x<0 || end.y<0 || end.z<0)) return;
                result.commands.push_back({kind,RouteVector(a),end,static_cast<Tone>(tone),pixels,size});
            }
            static Scene::AnimationOverlayLabel Text(const char* text,std::uint32_t tone) {
                constexpr std::size_t limit=240;
                if (!text || tone>AE_GRAPH_OVERLAY_ERROR) return {};
                std::size_t n=0; while (n<limit && text[n]) ++n;
                return {std::string(text,n),static_cast<Tone>(tone)};
            }
        } writer;
        const AeGraphOverlaySink sink{sizeof(AeGraphOverlaySink),&writer,
            [](void* w,const float* a,const float* b,std::uint32_t tone,float width) {
                if (b) static_cast<Writer*>(w)->Draw(Cmd::Kind::Line,a,b,tone,width);
            },
            [](void* w,const float* a,const float* b,std::uint32_t tone,float width) {
                if (b) static_cast<Writer*>(w)->Draw(Cmd::Kind::Box,a,b,tone,width);
            },
            [](void* w,const float* a,std::uint32_t tone,float size,float width) {
                if (size>0.F && size<=32.F) static_cast<Writer*>(w)->Draw(Cmd::Kind::Cross,a,nullptr,tone,width,size);
            },
            [](void* w,const char* title,std::uint32_t tone) {
                static_cast<Writer*>(w)->result.title=Writer::Text(title,tone);
            },
            [](void* w,const char* label,std::uint32_t tone) {
                auto& labels=static_cast<Writer*>(w)->result.labels;
                if (labels.size()<8) {
                    auto text=Writer::Text(label,tone);
                    if (!text.text.empty()) labels.push_back(std::move(text));
                }
            }};
        m_binding->type.routeOverlay(m_binding->type.user,&info,&sink);
        return std::move(writer.result);
    }
    [[nodiscard]] bool PrefersMeshSurface(const Scene::AnimationGraphNode& node) const override {
        std::shared_lock guard(m_binding->calls);
        const AeGraphNodeView view{&node};
        return m_binding->alive.load() && m_binding->type.preferMeshSurface &&
            m_binding->type.preferMeshSurface(m_binding->type.user,&view)==1;
    }
    [[nodiscard]] bool CanFitRootRoute() const noexcept override { return m_binding->type.fitRootRoute != nullptr; }
    [[nodiscard]] std::vector<Scene::MantleRootKey> FitRootRoute(const Scene::AnimationGraphNode& node,
            const Scene::AnimationRootRouteFit& route) const override {
        std::shared_lock guard(m_binding->calls);
        const auto fit = m_binding->type.fitRootRoute;
        if (!m_binding->alive.load() || !fit || route.samples.size() < 2 ||
            route.samples.size() > AE_GRAPH_MAX_ROOT_ROUTE_KEYS) return {};
        std::vector<AeGraphRootRouteKey> in, out(route.samples.size());
        in.reserve(route.samples.size());
        for (const auto& k : route.samples) in.push_back({k.phase, {k.center.x, k.center.y, k.center.z}});
        const AeGraphRootRouteRequest request{sizeof(AeGraphRootRouteRequest), static_cast<uint32_t>(in.size()), in.data(),
            {route.start.x,route.start.y,route.start.z}, {route.landing.x,route.landing.y,route.landing.z},
            {route.forward.x,route.forward.y,route.forward.z}};
        const AeGraphNodeView view{&node};
        if (fit(m_binding->type.user, &view, &request, out.data()) != 1) return {};
        std::vector<Scene::MantleRootKey> result;
        result.reserve(out.size());
        for (std::size_t i=0; i<out.size(); ++i) {
            const auto& key = out[i];
            const Math::Vector3 position{key.position[0],key.position[1],key.position[2]};
            if (key.phase != in[i].phase || !std::isfinite(key.phase) || !Math::IsFinite(position) ||
                (i && key.phase <= out[i-1].phase)) return {};
            result.push_back({key.phase,position});
        }
        if (result.front().phase != 0.F || result.back().phase != 1.F ||
            result.front().center != route.start || result.back().center != route.landing) return {};
        return result;
    }
    [[nodiscard]] std::vector<Scene::AnimationJointGuide> JointGuides(const Scene::AnimationGraphNode& node,
            std::span<const Scene::SkeletonBone> bones) const override {
        std::shared_lock guard(m_binding->calls);
        if (!m_binding->alive.load() || !m_binding->type.jointGuides ||
            bones.empty() || bones.size() > Scene::kMaximumSkeletonBones) return {};
        std::array<AeGraphPoseBone, Scene::kMaximumSkeletonBones> input{};
        for (std::size_t i = 0; i < bones.size(); ++i)
            input[i] = {bones[i].name.c_str(), bones[i].parentIndex};
        const AeGraphNodeView view{&node};
        AeGraphJointGuides out{};
        m_binding->type.jointGuides(m_binding->type.user, &view, input.data(),
                                   static_cast<std::uint32_t>(bones.size()), &out);
        if (out.count > AE_GRAPH_MAX_JOINT_GUIDES) return {};
        std::vector<Scene::AnimationJointGuide> guides;
        guides.reserve(out.count);
        for (std::uint32_t i = 0; i < out.count; ++i) {
            const auto& edge = out.edges[i];
            if (edge.fromBone >= bones.size() || edge.toBone >= bones.size() ||
                edge.fromBone == edge.toBone || edge.tone > AE_GRAPH_GUIDE_DIM) continue;
            if (std::ranges::any_of(guides, [&](const auto& old) {
                    return (old.from == edge.fromBone && old.to == edge.toBone) ||
                           (old.from == edge.toBone && old.to == edge.fromBone);
                })) continue;
            guides.push_back({edge.fromBone, edge.toBone, static_cast<Scene::AnimationOverlayTone>(edge.tone)});
        }
        return guides;
    }
    [[nodiscard]] bool AcceptsRestPose() const noexcept override {
        return (m_binding->type.flags & AE_GRAPH_NODE_ACCEPTS_REST_POSE) != 0U;
    }
    [[nodiscard]] bool WantsFootContact() const noexcept override {
        return (m_binding->type.flags & AE_GRAPH_NODE_FOOT_CONTACT) != 0U;
    }
    [[nodiscard]] bool OfferedInPalette() const noexcept override {
        return (m_binding->type.flags & AE_GRAPH_NODE_HIDE_FROM_PALETTE) == 0U;
    }
    [[nodiscard]] std::string Validate(const Scene::AnimationGraphNode& node) const override {
        std::shared_lock callGuard(m_binding->calls);
        if (!m_binding->alive.load()) {
            return {};
        }
        struct Call {
            const Binding* binding;
            AeGraphNodeView view;
        } call{m_binding.get(), AeGraphNodeView{&node}};
        return TextOut(
            [](void* raw, char* buffer, const std::uint32_t capacity) {
                const auto* c = static_cast<Call*>(raw);
                return c->binding->type.validate(c->binding->type.user, &c->view, buffer, capacity);
            },
            &call);
    }
    [[nodiscard]] std::vector<Scene::AnimationExternalField> Fields(const Scene::AnimationGraphNode& node) const override {
        std::shared_lock callGuard(m_binding->calls);
        if (!m_binding->alive.load() || m_binding->type.structSize < DescribeEnd() || m_binding->type.describe == nullptr) {
            return {};
        }
        struct Call {
            const Binding* binding;
            AeGraphNodeView view;
        } call{m_binding.get(), AeGraphNodeView{&node}};
        const std::string text = TextOut(
            [](void* raw, char* buffer, const std::uint32_t capacity) {
                const auto* c = static_cast<Call*>(raw);
                return c->binding->type.describe(c->binding->type.user, &c->view, buffer, capacity);
            },
            &call);
        return Scene::ParseAnimationExternalFields(text);
    }
    [[nodiscard]] std::unique_ptr<Scene::IAnimationExternalNodeInstance> Create(const Scene::AnimationGraphNode& node) const override {
        std::shared_lock callGuard(m_binding->calls);
        if (!m_binding->alive.load()) {
            return nullptr;
        }
        const AeGraphNodeView view{&node};
        void* const handle = m_binding->Adopt(m_binding->type.create(m_binding->type.user, &view));
        return handle != nullptr ? std::make_unique<Instance>(m_binding, handle) : nullptr;
    }

private:
    std::shared_ptr<Binding> m_binding;
};

AeResult RegisterNodeType(const AeHost* host, const AeGraphNodeType* type) {
    Plugins::PluginHostContext* const context = Plugins::PluginHostContext::From(host);
    if (context == nullptr || !context->HasCapability(AE_CAPABILITY_RUNTIME_GRAPH)) {
        return AE_ERR_DENIED;
    }
    if (context->IsShuttingDown()) {
        return AE_ERR_SHUTTING_DOWN;
    }
    if (type == nullptr || type->structSize < kRequiredTypeSize || type->typeName == nullptr || *type->typeName == '\0' ||
        type->validate == nullptr || type->create == nullptr || type->clone == nullptr || type->destroy == nullptr ||
        type->step == nullptr) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    auto binding = std::make_shared<Binding>();
    // Older plugins may only provide the original prefix. Read only complete advertised fields.
    std::memcpy(&binding->type, type, kRequiredTypeSize);
    if (type->structSize >= DescribeEnd()) {
        binding->type.describe = type->describe;
    }
    constexpr auto flagsEnd = offsetof(AeGraphNodeType, flags) + sizeof(AeGraphNodeType::flags);
    if (type->structSize >= flagsEnd) {
        binding->type.flags = type->flags;
    }
    constexpr auto modifyPoseEnd = offsetof(AeGraphNodeType, modifyPose) + sizeof(AeGraphNodeType::modifyPose);
    if (type->structSize >= modifyPoseEnd) {
        binding->type.modifyPose = type->modifyPose;
    } else if ((binding->type.flags & ~std::uint64_t{AE_GRAPH_NODE_HIDE_FROM_PALETTE}) != 0U) {
        // The pre-merge experimental descriptor put a callback in the upstream flags slot.
        // Refuse reserved flags in that old layout instead of registering an inert playback node.
        return AE_ERR_INVALID_ARGUMENT;
    }
    if ((binding->type.flags & AE_GRAPH_NODE_TERRAIN_CONTACT) &&
        !(binding->type.flags & AE_GRAPH_NODE_FOOT_CONTACT)) return AE_ERR_INVALID_ARGUMENT;
    if ((binding->type.flags & (AE_GRAPH_NODE_WAIT_FOR_ROOT_WARP | AE_GRAPH_NODE_FOOT_CONTACT |
                                AE_GRAPH_NODE_ACCEPTS_REST_POSE)) &&
        !binding->type.modifyPose)
        return AE_ERR_INVALID_ARGUMENT;
    constexpr auto warpEnd = offsetof(AeGraphNodeType, stepRootWarp) + sizeof(AeGraphNodeType::stepRootWarp);
    if (type->structSize >= warpEnd) {
        if ((type->rootWarpWindow == nullptr) != (type->stepRootWarp == nullptr) ||
            (type->stepRootWarp && binding->type.modifyPose)) return AE_ERR_INVALID_ARGUMENT;
        binding->type.rootWarpWindow = type->rootWarpWindow;
        binding->type.stepRootWarp = type->stepRootWarp;
    }
    const auto readLabel = [type](auto member, std::size_t offset, std::string& out) {
        if (type->structSize < offset + sizeof(const char*) || !(type->*member)) return true;
        const char* label = type->*member;
        constexpr std::size_t maxLabel = 96;
        std::size_t length = 0;
        while (length <= maxLabel && label[length] != '\0') ++length;
        if (length > maxLabel) return false;
        out.assign(label, length);
        return true;
    };
    if (!readLabel(&AeGraphNodeType::displayName, offsetof(AeGraphNodeType, displayName), binding->displayName) ||
        !readLabel(&AeGraphNodeType::category, offsetof(AeGraphNodeType, category), binding->category) ||
        !readLabel(&AeGraphNodeType::sceneTargetLabel, offsetof(AeGraphNodeType, sceneTargetLabel), binding->sceneTargetLabel))
        return AE_ERR_INVALID_ARGUMENT;
    if (type->structSize >= offsetof(AeGraphNodeType, editorIcon) + sizeof(type->editorIcon) &&
        type->editorIcon <= AE_GRAPH_ICON_MARKER)
        binding->icon = static_cast<Scene::AnimationExternalPresentation::Icon>(type->editorIcon);
    if (type->structSize >= offsetof(AeGraphNodeType, sceneTargetKind) + sizeof(type->sceneTargetKind) &&
        type->sceneTargetKind <= AE_GRAPH_SCENE_TARGET_SURFACE)
        binding->target = static_cast<Scene::AnimationExternalPresentation::Target>(type->sceneTargetKind);
    if (type->structSize >= offsetof(AeGraphNodeType, fitRootRoute) + sizeof(type->fitRootRoute))
        binding->type.fitRootRoute = type->fitRootRoute;
    if (type->structSize >= offsetof(AeGraphNodeType, planCharacterRoute) + sizeof(type->planCharacterRoute))
        binding->type.planCharacterRoute = type->planCharacterRoute;
    if (type->structSize >= offsetof(AeGraphNodeType, quickSetup) + sizeof(type->quickSetup) && type->quickSetup) {
        binding->type.quickSetup=type->quickSetup;
        binding->type.quickSetupActions=type->quickSetupActions &
            (AE_GRAPH_SETUP_STANCE|AE_GRAPH_SETUP_LEFT|AE_GRAPH_SETUP_RIGHT);
    }
    if (type->structSize >= offsetof(AeGraphNodeType, targetGuide) + sizeof(type->targetGuide))
        binding->type.targetGuide=type->targetGuide;
    if (type->structSize >= offsetof(AeGraphNodeType, routePolicy) + sizeof(type->routePolicy))
        binding->type.routePolicy=type->routePolicy;
    if (type->structSize >= offsetof(AeGraphNodeType, contactWindow) + sizeof(type->contactWindow))
        binding->type.contactWindow=type->contactWindow;
    if (type->structSize >= offsetof(AeGraphNodeType, routeCurve) + sizeof(type->routeCurve))
        binding->type.routeCurve=type->routeCurve;
    if (type->structSize >= offsetof(AeGraphNodeType, surfaceContact) + sizeof(type->surfaceContact))
        binding->type.surfaceContact=type->surfaceContact;
    if (type->structSize >= offsetof(AeGraphNodeType, routeOverlay) + sizeof(type->routeOverlay))
        binding->type.routeOverlay=type->routeOverlay;
    if (type->structSize >= offsetof(AeGraphNodeType, targetGuideLines) + sizeof(type->targetGuideLines))
        binding->type.targetGuideLines=type->targetGuideLines;
    if (type->structSize >= offsetof(AeGraphNodeType, preferMeshSurface) + sizeof(type->preferMeshSurface))
        binding->type.preferMeshSurface=type->preferMeshSurface;
    if (type->structSize >= offsetof(AeGraphNodeType, targetGuideRotation) + sizeof(type->targetGuideRotation))
        binding->type.targetGuideRotation = type->targetGuideRotation;
    if (type->structSize >= offsetof(AeGraphNodeType, jointGuides) + sizeof(type->jointGuides))
        binding->type.jointGuides = type->jointGuides;
    binding->name = type->typeName;
    // Whatever the plugin passed by pointer stays its own; the name is ours.
    binding->type.typeName = binding->name.c_str();
    if (!Scene::AnimationExternalNodes().Register(std::make_shared<NodeType>(binding))) {
        return AE_ERR_BUSY;
    }
    // Before the library goes: the type leaves the registry and every instance still alive is destroyed by the plugin.
    context->OnUnload([binding] {
        Scene::AnimationExternalNodes().Unregister(binding->name);
        binding->Retire();
    });
    return AE_OK;
}

const Scene::AnimationGraphNode* NodeOf(const AeGraphNodeView* view) {
    return view != nullptr ? view->node : nullptr;
}

const Scene::AnimationParameter* ParameterOf(const AeGraphStepContext* context, const char* name) {
    if (context == nullptr || context->parameters == nullptr || name == nullptr) {
        return nullptr;
    }
    const auto it = std::ranges::find_if(*context->parameters, [name](const Scene::AnimationParameter& parameter) {
        return parameter.name == name;
    });
    return it == context->parameters->end() ? nullptr : &*it;
}

const Scene::AnimationExternalParameter* SettingOf(const AeGraphNodeView* view, const char* name) {
    const Scene::AnimationGraphNode* node = NodeOf(view);
    if (node == nullptr || name == nullptr) {
        return nullptr;
    }
    const auto it = std::ranges::find_if(node->externalParameters,
                                         [name](const Scene::AnimationExternalParameter& setting) { return setting.name == name; });
    return it == node->externalParameters.end() ? nullptr : &*it;
}

std::uint32_t SettingCount(const AeGraphNodeView* view) {
    const Scene::AnimationGraphNode* node = NodeOf(view);
    return node != nullptr ? static_cast<std::uint32_t>(node->externalParameters.size()) : 0U;
}

std::uint32_t SettingName(const AeGraphNodeView* view, const std::uint32_t index, char* buffer, const std::uint32_t capacity,
                          std::int32_t* kind) {
    const Scene::AnimationGraphNode* node = NodeOf(view);
    if (node == nullptr || index >= node->externalParameters.size()) {
        return 0U;
    }
    const Scene::AnimationExternalParameter& setting = node->externalParameters[index];
    if (kind != nullptr) {
        switch (setting.kind) {
        case Scene::AnimationExternalValueKind::Bool:
            *kind = AE_GRAPH_SETTING_BOOL;
            break;
        case Scene::AnimationExternalValueKind::Text:
            *kind = AE_GRAPH_SETTING_TEXT;
            break;
        default:
            *kind = AE_GRAPH_SETTING_FLOAT;
            break;
        }
    }
    return CopyOut(setting.name, buffer, capacity);
}

AeResult SettingNumber(const AeGraphNodeView* view, const char* name, double* value) {
    const Scene::AnimationExternalParameter* setting = SettingOf(view, name);
    if (value == nullptr) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    if (setting == nullptr || setting->kind == Scene::AnimationExternalValueKind::Text) {
        return AE_ERR_NOT_FOUND;
    }
    *value = setting->kind == Scene::AnimationExternalValueKind::Bool ? (setting->value >= 0.5F ? 1.0 : 0.0) : setting->value;
    return AE_OK;
}

std::uint32_t SettingText(const AeGraphNodeView* view, const char* name, char* buffer, const std::uint32_t capacity) {
    const Scene::AnimationExternalParameter* setting = SettingOf(view, name);
    if (setting == nullptr || setting->kind != Scene::AnimationExternalValueKind::Text) {
        return 0U;
    }
    return CopyOut(setting->text, buffer, capacity);
}

std::uint32_t NodeName(const AeGraphNodeView* view, char* buffer, const std::uint32_t capacity) {
    const Scene::AnimationGraphNode* node = NodeOf(view);
    return node != nullptr ? CopyOut(node->name, buffer, capacity) : 0U;
}

AeResult ParameterNumber(const AeGraphStepContext* context, const char* name, double* value) {
    const Scene::AnimationParameter* parameter = ParameterOf(context, name);
    if (value == nullptr) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    if (parameter == nullptr || parameter->type == Scene::AnimationParameterType::Vector3) {
        return AE_ERR_NOT_FOUND;
    }
    *value = parameter->value;
    return AE_OK;
}

AeResult ParameterVector(const AeGraphStepContext* context, const char* name, float* xyz) {
    const Scene::AnimationParameter* parameter = ParameterOf(context, name);
    if (xyz == nullptr) {
        return AE_ERR_INVALID_ARGUMENT;
    }
    if (parameter == nullptr || parameter->type != Scene::AnimationParameterType::Vector3) {
        return AE_ERR_NOT_FOUND;
    }
    xyz[0] = parameter->vector.x;
    xyz[1] = parameter->vector.y;
    xyz[2] = parameter->vector.z;
    return AE_OK;
}

const AeGraphService kTable{
    {static_cast<std::uint32_t>(sizeof(AeGraphService)), AE_GRAPH_LABELED_CHOICES_VERSION},
    &RegisterNodeType,
    &SettingCount,
    &SettingName,
    &SettingNumber,
    &SettingText,
    &NodeName,
    &ParameterNumber,
    &ParameterVector,
    sizeof(AeGraphNodeType),
};

} // namespace

const AeGraphService* GraphServiceTable() noexcept {
    return &kTable;
}

} // namespace AE::PluginRuntime
