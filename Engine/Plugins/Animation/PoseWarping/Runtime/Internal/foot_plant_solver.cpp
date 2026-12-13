// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "foot_plant_solver.h"
#include "leg_ik.h"

namespace AE::PoseWarping {
namespace {
using namespace LegIK;
using Phase = FootLock::Phase;

Vector Read(const std::array<float, 3>& a) noexcept { return {a[0], a[1], a[2]}; }
std::array<float, 3> Save(Vector v) noexcept { return {v.x, v.y, v.z}; }

float Smooth(float t) noexcept {
    t = std::clamp(t, 0.F, 1.F);
    return t * t * (3.F - 2.F * t);
}

bool OnFloor(const AeGraphFootContact& frame, Vector p) noexcept {
    return p.x >= frame.minXZ[0] && p.x <= frame.maxXZ[0] &&
           p.z >= frame.minXZ[1] && p.z <= frame.maxXZ[1];
}

// A release fades the last correction, never pulling the outgoing swing
// back toward an increasingly remote world target.
Vector UpdateLock(FootLock& lock, const FootPlantSettings& s, const AeGraphFootContact& frame,
                  Vector sole, Vector facing, float signal, float limit, bool& limited) noexcept {
    const float dt = frame.stepSeconds;
    if (lock.phase == Phase::WaitForSwing && signal <= .35F) lock = {};
    if (lock.phase == Phase::Swing && signal >= .75F) {
        if (!OnFloor(frame, sole) || std::abs(sole.y - frame.groundY) > s.tolerance) {
            limited = true;
            return {};
        }
        lock.anchor = {sole.x, frame.groundY, sole.z};
        lock.facing = Save(facing);
        lock.phase = Phase::Locked;
    }
    if (lock.phase == Phase::Locked) {
        const Vector delta = Read(lock.anchor) - sole;
        const bool exceeds = Length(delta) > limit || Dot(facing, Read(lock.facing)) < .819152F ||
                             !OnFloor(frame, Read(lock.anchor)); // 35 degree turn
        if (signal <= .35F || exceeds) {
            // After lift-off the swing may legitimately exceed the stance limit.
            limited |= signal > .35F && exceeds;
            lock.phase = Phase::Releasing;
            lock.elapsed = 0.F;
        } else {
            lock.elapsed = std::min(s.blendIn, lock.elapsed + dt);
            lock.correction = Save(delta * Smooth(lock.elapsed / s.blendIn));
            return Read(lock.correction);
        }
    }
    if (lock.phase == Phase::Releasing) {
        lock.elapsed += dt;
        if (lock.elapsed < s.release)
            return Read(lock.correction) * (1.F - Smooth(lock.elapsed / s.release));
        lock = {};
        if (signal > .35F) lock.phase = Phase::WaitForSwing;
    }
    return {};
}
} // namespace

bool ValidFootPlantSettings(const FootPlantSettings& s) noexcept {
    if (!(s.blendIn >= .005F && s.blendIn <= .25F && s.release >= .02F && s.release <= .25F &&
          s.maxCorrection > 0.F && s.maxCorrection <= .3F && s.tolerance > 0.F && s.tolerance <= .1F))
        return false;
    for (const auto& offset : s.sole)
        if (!Finite(Read(offset)) || Length(Read(offset)) > .5F) return false;
    for (int i = 0; i < 6; ++i) {
        const auto name = s.legs[i/3][i%3];
        if (name.empty()) return false;
        for (int j = 0; j < i; ++j)
            if (name == s.legs[j/3][j%3]) return false;
    }
    return true;
}

FootPlantStatus ApplyFootPlant(AeGraphPose& pose, const FootPlantSettings& s,
                               FootPlantState& state, float weight) noexcept {
    const auto clear = [&](FootPlantStatus status) { state = {}; return status; };
    if (!(weight > 0.F && weight <= 1.F)) return clear(FootPlantStatus::Disabled);
    if (pose.structSize < offsetof(AeGraphPose, footContact) + sizeof(pose.footContact) || !pose.footContact ||
        pose.footContact->structSize < offsetof(AeGraphFootContact, stepSeconds) + sizeof(float) ||
        pose.footContact->version < AE_GRAPH_FOOT_CONTACT_VERSION) return clear(FootPlantStatus::Unavailable);
    const auto& frame = *pose.footContact;
    const Vector origin{frame.position[0], frame.position[1], frame.position[2]};
    Quaternion rotation{frame.rotation[0], frame.rotation[1], frame.rotation[2], frame.rotation[3]};
    if (!Finite(origin) || !Normalize(rotation) || !std::isfinite(frame.scale) || frame.scale < kEpsilon ||
        !std::isfinite(frame.groundY) || !(frame.stepSeconds > 0 && frame.stepSeconds <= .1F))
        return clear(FootPlantStatus::Unavailable);
    const std::array bounds{frame.minXZ[0], frame.minXZ[1], frame.maxXZ[0], frame.maxXZ[1]};
    if (!std::all_of(bounds.begin(), bounds.end(), [](float x) { return std::isfinite(x); }) ||
        bounds[0] >= bounds[2] || bounds[1] >= bounds[3]) return clear(FootPlantStatus::Unavailable);
    for (float signal : frame.contact)
        if (!(signal >= 0.F && signal <= 1.F)) return clear(FootPlantStatus::MissingTiming);

    Frames frames{};
    std::array<Leg, 2> legs{};
    if (!ValidFootPlantSettings(s) || !ResolveLegs(pose, s.legs, legs, frames))
        return clear(FootPlantStatus::InvalidRig);
    const bool sameSupport = state.scale > 0.F && state.owner == frame.owner &&
        state.skeleton == frame.skeleton && state.support == frame.support;
    // A script can move a collider even if it has no physics body. Keep the
    // previous bounds while bypassing, so continuous motion never re-arms a lock.
    const bool moved = sameSupport && (state.bounds != bounds || state.groundY != frame.groundY);
    if (!sameSupport || moved || state.scale != frame.scale ||
        Length(origin - Read(state.position)) > .5F * frame.scale) state = {};
    state.owner = frame.owner;
    state.skeleton = frame.skeleton;
    state.support = frame.support;
    state.scale = frame.scale;
    state.groundY = frame.groundY;
    state.position = Save(origin);
    state.bounds = bounds;
    if (moved) return FootPlantStatus::Unavailable;
    const auto facing = Rotate(rotation, {0, 0, 1});
    std::array<LegWrite, 2> writes{};
    bool limited = false, applied = false, releasing = false;
    for (std::size_t i = 0; i < legs.size(); ++i) {
        const auto& leg = legs[i];
        const auto hip = frames[leg[0]].position;
        const auto knee = frames[leg[1]].position;
        const auto& foot = frames[leg[2]];
        const float a = Length(knee - hip), b = Length(foot.position - knee);
        if (!(a > kEpsilon && b > kEpsilon && std::isfinite(a+b))) return clear(FootPlantStatus::InvalidRig);
        const auto local = foot.position + Rotate(foot.rotation, Read(s.sole[i]) * foot.scale);
        const auto sole = origin + Rotate(rotation, local * frame.scale);
        if (!Finite(sole)) return clear(FootPlantStatus::InvalidRig);
        auto& lock = state.feet[i];
        const Vector delta = UpdateLock(lock, s, frame, sole, facing, frame.contact[i],
                                        (a+b) * s.maxCorrection * frame.scale, limited);
        applied |= lock.phase == Phase::Locked;
        releasing |= lock.phase == Phase::Releasing;
        if (Length(delta) < kEpsilon) continue;
        const Vector reach = foot.position - hip;
        const Vector desired = reach + Rotate(Conjugate(rotation), delta * (weight / frame.scale));
        const float distance = Length(desired);
        const float inset = std::min(a, b) * kPoleTolerance;
        if (!std::isfinite(distance) || distance <= kEpsilon) return clear(FootPlantStatus::InvalidRig);
        const float safe = std::clamp(distance, std::abs(a-b) + inset, a+b - inset);
        if (std::abs(safe - distance) > kEpsilon) limited = true;
        if (!SolveReach(pose, leg, frames, desired * (safe / distance), {0,0,1}, writes[i], limited))
            return clear(FootPlantStatus::InvalidRig);
    }
    Commit(pose, legs, writes);
    if (limited) return FootPlantStatus::Limited;
    if (releasing) return FootPlantStatus::Releasing;
    return applied ? FootPlantStatus::Applied : FootPlantStatus::Swing;
}

} // namespace AE::PoseWarping
