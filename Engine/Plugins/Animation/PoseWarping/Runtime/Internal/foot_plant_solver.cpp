// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "foot_plant_solver.h"
#include "leg_ik.h"
#include "terrain_foot_ik.h"

#include <algorithm>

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

struct Reach final {
    Vector ankleFromHipWorld;
    float minimum, maximum;
};

// Normal walking fades the last correction. Pivot release blends from
// the last solved sole to the incoming step so a rapidly changing stop
// clip cannot drag the toe away on the first release frame.
Vector UpdateLock(FootLock& lock, const FootPlantSettings& s, const AeGraphFootContact& frame,
                  Vector sole, Vector facing, float signal, float limit, float weight, const Reach& reach, bool& limited) noexcept {
    const float dt = frame.stepSeconds;
    if (lock.phase == Phase::WaitForSwing && signal <= .35F) lock = {};
    if (lock.phase == Phase::Swing && signal >= .75F) {
        if (!OnFloor(frame, sole) || std::abs(sole.y - frame.groundY) > s.tolerance) {
            limited = true;
            return {};
        }
        lock.anchor = {sole.x, frame.groundY, sole.z};
        lock.facing = Save(facing);
        lock.lastSolvedSole = Save(sole);
        lock.phase = Phase::Locked;
    }
    if (lock.phase == Phase::Locked) {
        const Vector delta = Read(lock.anchor) - sole;
        // A turn clip can move the authored ankle far from its mark even
        // though the planted point is still within the actual bend envelope.
        // Pivot mode measures *unreachable error* rather than raw drift.
        const float distance = Length(reach.ankleFromHipWorld + delta);
        const float excess = std::max({reach.minimum-distance, distance-reach.maximum, 0.F});
        const bool exceeds = !OnFloor(frame, Read(lock.anchor)) ||
            (s.pivotLock ? (!std::isfinite(distance) || excess > limit) :
                           (Length(delta) > limit || Dot(facing, Read(lock.facing)) < .819152F)); // 35° on walk mode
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
        if (lock.elapsed < s.release) {
            const Vector accepted = Read(lock.correction);
            Vector from = accepted;
            if (s.pivotLock) {
                from = (Read(lock.lastSolvedSole)-sole)*(1.F/weight);
                // Do not grow a new pull toward the old anchor as the
                // incoming swing moves away from it.
                const float reach = Length(from);
                const float previous = Length(accepted);
                if (reach > previous && reach > kEpsilon) from = from*(previous/reach);
            }
            return from * (1.F - Smooth(lock.elapsed / s.release));
        }
        lock = {};
        if (signal > .35F) lock.phase = Phase::WaitForSwing;
    }
    return {};
}
// Terrain is opt-in. Keep the original level-box path exactly intact.
FootPlantStatus ApplyTerrain(AeGraphPose& pose, const FootPlantSettings& s,
                             FootPlantState& state, float weight,
                             const AeGraphFootContact& f, Vector origin, Quaternion rotation,
                             const std::array<Leg,2>& legs, const Frames& frames) noexcept {
    using TerrainIK::Cast;
    const auto& t = s.terrain;
    if (f.version < AE_GRAPH_TERRAIN_CONTACT_VERSION ||
        f.structSize < offsetof(AeGraphFootContact, terrainDown)+sizeof(f.terrainDown) || !f.terrainDown) {
        state = {};
        return FootPlantStatus::Unavailable;
    }
    if (state.owner != f.owner || state.skeleton != f.skeleton || state.scale != f.scale ||
        Length(origin - Read(state.position)) > .5F*f.scale) state = {};
    state.owner = f.owner;
    state.skeleton = f.skeleton;
    state.scale = f.scale;
    state.position = Save(origin);
    auto invalid = [&] { state = {}; return FootPlantStatus::InvalidRig; };
    std::array<LegWrite,2> writes{};
    bool applied = false, releasing = false, limited = false;
    const auto inverse = Conjugate(rotation);
    const float slopeDot = std::cos(t.maxSlopeDegrees * std::numbers::pi_v<float>/180.F);
    for (std::size_t i=0; i<legs.size(); ++i) {
        const auto& leg = legs[i];
        const auto& foot = frames[leg[2]];
        const Vector hip = frames[leg[0]].position, knee = frames[leg[1]].position;
        const float a = Length(knee-hip), b = Length(foot.position-knee);
        if (!(a > kEpsilon && b > kEpsilon && std::isfinite(a+b))) return invalid();
        auto& lock = state.terrainFeet[i];
        const auto worldFootRot = Multiply(rotation,foot.rotation);
        auto heading = Rotate(worldFootRot,{0,0,1});
        heading.y = 0.F;
        if (!Normalize(heading)) {
            lock = {};
            limited = true;
            continue;
        }
        const auto soleOffset = Read(s.sole[i]) * foot.scale;
        const auto sole = origin + Rotate(rotation,(foot.position + Rotate(foot.rotation,soleOffset))*f.scale);
        if (!Finite(sole)) return invalid();
        const auto velocity = lock.hasPreviousSole ? (sole - Read(lock.previousSole))*(1.F/f.stepSeconds) : Vector{};
        lock.previousSole = Save(sole);
        lock.hasPreviousSole = true;
        const float signal = f.contact[i], limit = (a+b)*f.scale*s.maxCorrection;
        if (lock.phase == Phase::WaitForSwing && signal <= .35F) lock.phase = Phase::Swing;
        std::optional<TerrainIK::Support> acquired;
        if (lock.phase == Phase::Swing && signal >= .75F) {
            const auto patch = TerrainIK::Footprint(f,t,sole,heading,foot.scale*f.scale);
            if (!patch || Length(patch->point-sole) > limit) {
                lock.phase = Phase::WaitForSwing; // don't acquire mid-stance after a missed step
                limited = true;
            } else {
                lock.anchor = Save(patch->point);
                lock.normal = Save(patch->normal);
                lock.facing = Save(heading);
                lock.surface = patch->surface;
                acquired = patch;
                lock.elapsed = 0.F;
                lock.phase = Phase::Locked;
            }
        }
        Vector correction{};
        float tilt = 0.F;
        if (lock.phase == Phase::Locked) {
            const auto anchor = Read(lock.anchor);
            const auto delta = anchor-sole;
            const float margin = t.surfaceTolerance*f.scale;
            // Sample the current footprint at the fixed anchor, not under a drifting animation foot.
            // A surface which disappeared, shifted or no longer supports the sole gets a release.
            const auto support = signal > .35F && Length(delta) <= limit &&
                Dot(Read(lock.facing),heading) >= .819152F
                ? (acquired ? acquired : TerrainIK::Footprint(f,t,anchor,Read(lock.facing),foot.scale*f.scale))
                : std::nullopt;
            if (!support || support->surface != lock.surface || support->normal.y < slopeDot ||
                Length(support->point-anchor) > margin || Dot(support->normal,Read(lock.normal)) < .99F) {
                limited |= signal > .35F;
                lock.phase = Phase::Releasing;
                lock.elapsed = 0.F;
            } else {
                lock.elapsed = std::min(s.blendIn,lock.elapsed+f.stepSeconds);
                const float gain = Smooth(lock.elapsed/s.blendIn);
                correction = delta*gain + Vector{0,lock.swingLift*(1.F-gain),0};
                tilt = gain;
                lock.lastCorrection = Save(correction);
                lock.lastTilt = tilt;
                applied = true;
            }
        }
        if (lock.phase == Phase::Releasing) {
            const float gain = 1.F-Smooth(lock.elapsed/s.release);
            correction = Read(lock.lastCorrection)*gain;
            tilt = lock.lastTilt*gain;
            releasing |= gain > 0.F;
            lock.elapsed += f.stepSeconds;
            if (lock.elapsed > s.release+f.stepSeconds)
                lock.phase = signal <= .35F ? Phase::Swing : Phase::WaitForSwing;
        } else if (lock.phase == Phase::Swing) {
            // Short bounded look-ahead while swinging. This lifts for a low obstacle
            // without pinning a swinging foot or pulling it down to the surface.
            auto lead = Vector{velocity.x,0,velocity.z}*s.release;
            const float leadLength = Length(lead), maxLead = t.halfLength*foot.scale*f.scale;
            if (leadLength > maxLead && leadLength > kEpsilon) lead = lead*(maxLead/leadLength);
            const auto hit = Cast(f,sole+lead,t.maxRise*f.scale,0.F);
            const float lift = hit && hit->normal.y >= slopeDot
                ? std::clamp(hit->point.y-sole.y,0.F,limit) : 0.F;
            const float step = limit*std::min(1.F,f.stepSeconds/s.blendIn);
            lock.swingLift += std::clamp(lift-lock.swingLift,-step,step);
            correction.y = lock.swingLift;
        } else if (lock.phase == Phase::WaitForSwing) {
            lock.swingLift = std::max(0.F,lock.swingLift-limit*f.stepSeconds/s.release);
            correction.y = lock.swingLift;
        }

        Quaternion slopeRotation;
        if (tilt > kEpsilon && !FromTo({0,1,0},Read(lock.normal),heading,slopeRotation)) return invalid();
        const auto worldTilt = TerrainIK::Partial(slopeRotation,tilt*weight);
        const auto rigTilt = Multiply(Multiply(inverse,worldTilt),rotation);
        const auto newFootOrientation = Multiply(rigTilt,foot.rotation);
        // Solve ankle after accounting for the changed sole offset. Rotations only.
        const auto desired = foot.position-hip + Rotate(inverse,correction*(weight/f.scale))
            + Rotate(foot.rotation,soleOffset)-Rotate(newFootOrientation,soleOffset);
        if (Length(desired-(foot.position-hip)) < kEpsilon && tilt <= kEpsilon) continue;
        const float distance = Length(desired);
        const float inset = std::min(a,b)*kPoleTolerance;
        if (!(distance > kEpsilon && std::isfinite(distance))) return invalid();
        const float safe = std::clamp(distance,std::abs(a-b)+inset,a+b-inset);
        if (std::abs(safe-distance) > kEpsilon) limited = true;
        if (!SolveReach(pose,leg,frames,desired*(safe/distance),{0,0,1},writes[i],limited)) return invalid();
        if (writes[i].changed && tilt > kEpsilon) {
            // SolveReach retained input model-space ankle rotation; rotate it into
            // slope space without overriding authored ankle roll.
            const auto modelToAnkle = Multiply(writes[i].rotations[2],Conjugate(foot.rotation));
            auto& ankle = writes[i].rotations[2];
            ankle = Multiply(modelToAnkle,newFootOrientation);
            if (!Normalize(ankle)) return invalid();
        }
    }
    Commit(pose,legs,writes);
    if (limited) return FootPlantStatus::Limited;
    if (releasing) return FootPlantStatus::Releasing;
    return applied ? FootPlantStatus::Applied : FootPlantStatus::Swing;
}
} // namespace

bool ValidFootPlantSettings(const FootPlantSettings& s) noexcept {
    if (!(s.blendIn >= .005F && s.blendIn <= .25F && s.release >= .02F && s.release <= .25F &&
          s.maxCorrection > 0.F && s.maxCorrection <= .3F && s.tolerance > 0.F && s.tolerance <= .1F))
        return false;
    const auto& t = s.terrain;
    if (t.enabled && !(t.halfLength >= .02F && t.halfLength <= .3F && t.halfWidth >= .015F && t.halfWidth <= .15F &&
        t.maxRise >= .01F && t.maxRise <= .35F && t.maxDrop >= .01F && t.maxDrop <= .35F &&
        t.maxSlopeDegrees >= 5.F && t.maxSlopeDegrees <= 55.F &&
        t.surfaceTolerance >= .001F && t.surfaceTolerance <= .05F)) return false;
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
        !(frame.stepSeconds > 0 && frame.stepSeconds <= .1F))
        return clear(FootPlantStatus::Unavailable);
    std::array<float,2> signals{frame.contact[0],frame.contact[1]};
    for (auto& signal : signals) {
        if (signal >= 0.F && signal <= 1.F) continue;
        if (!s.pivotLock || s.terrain.enabled || signal != -1.F)
            return clear(FootPlantStatus::MissingTiming);
        // An unmarked following pose must not grab a new anchor, but it
        // can finish fading a planted pivot correction on a valid floor.
        signal = 0.F;
    }
    const bool missing = frame.contact[0] < 0.F || frame.contact[1] < 0.F;
    if (missing && std::none_of(state.feet.begin(),state.feet.end(),[](const FootLock& foot) {
            return foot.phase == Phase::Locked || foot.phase == Phase::Releasing;
        })) return clear(FootPlantStatus::MissingTiming);

    if (missing) signals = {};
    Frames frames{};
    std::array<Leg, 2> legs{};
    if (!ValidFootPlantSettings(s) || !ResolveLegs(pose, s.legs, legs, frames))
        return clear(FootPlantStatus::InvalidRig);
    if (s.terrain.enabled) return ApplyTerrain(pose,s,state,weight,frame,origin,rotation,legs,frames);
    if (!std::isfinite(frame.groundY)) return clear(FootPlantStatus::Unavailable);
    const std::array bounds{frame.minXZ[0], frame.minXZ[1], frame.maxXZ[0], frame.maxXZ[1]};
    if (!std::all_of(bounds.begin(), bounds.end(), [](float x) { return std::isfinite(x); }) ||
        bounds[0] >= bounds[2] || bounds[1] >= bounds[3]) return clear(FootPlantStatus::Unavailable);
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
        const Vector reach = foot.position - hip;
        const float inset = std::min(a, b) * kPoleTolerance;
        const Reach envelope{Rotate(rotation,reach*frame.scale),
            (std::abs(a-b)+inset)*frame.scale, (a+b-inset)*frame.scale};
        // Release from the last displayed result, not the previous unreachable request.
        const Vector delta = UpdateLock(lock, s, frame, sole, facing, signals[i],
                                        (a+b) * s.maxCorrection * frame.scale, weight, envelope, limited);
        applied |= lock.phase == Phase::Locked;
        releasing |= lock.phase == Phase::Releasing;
        if (Length(delta) < kEpsilon) {
            if (s.pivotLock && lock.phase == Phase::Locked) {
                lock.lastSolvedSole = Save(sole);
                lock.correction = {};
            }
            continue;
        }
        const Vector desired = reach + Rotate(Conjugate(rotation), delta * (weight / frame.scale));
        const float distance = Length(desired);
        if (!std::isfinite(distance) || distance <= kEpsilon) return clear(FootPlantStatus::InvalidRig);
        const float safe = std::clamp(distance, std::abs(a-b) + inset, a+b - inset);
        if (std::abs(safe - distance) > kEpsilon) limited = true;
        const Vector solved = desired * (safe / distance);
        if (!SolveReach(pose, leg, frames, solved, {0,0,1}, writes[i], limited))
            return clear(FootPlantStatus::InvalidRig);
        if (s.pivotLock && lock.phase == Phase::Locked) {
            const auto accepted = writes[i].changed ? Rotate(rotation,(solved-reach)*frame.scale) : Vector{};
            lock.lastSolvedSole = Save(sole+accepted);
            lock.correction = Save(accepted*(1.F/weight));
        }
    }
    Commit(pose, legs, writes);
    if (limited) return FootPlantStatus::Limited;
    if (releasing) return FootPlantStatus::Releasing;
    return applied ? FootPlantStatus::Applied : FootPlantStatus::Swing;
}

} // namespace AE::PoseWarping
