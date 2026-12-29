// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "vfx_instance.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <chrono>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "math_random.h"
#include "matrix4x4.h"
#include "scalar.h"
#include "vfx_shapes.h"

namespace AE::VFX {
namespace {

constexpr float kMaxFrameDt = 0.1F;
constexpr float kMaxSubStepDt = 1.0F / 30.0F;
constexpr float kWarmUpStepDt = 1.0F / 30.0F;

[[nodiscard]] VfxParameterValue ConvertParameter(const Asset::ParticleUserParameter& param) noexcept {
    VfxParameterValue out;
    out.type = param.type;
    out.vector = param.value;
    out.alpha = param.alpha;
    return out;
}

[[nodiscard]] std::uint32_t EffectiveSeed(const ParticleProgram& program,
                                             const std::uint32_t instanceSeed) noexcept {
    return program.seed != 0U ? program.seed : instanceSeed;
}

[[nodiscard]] Math::Vector3 LerpVec3(const Math::Vector3& a,
                                           const Math::Vector3& b,
                                           const float t) noexcept {
    return Math::Vector3{
        Math::Lerp(a.x, b.x, t),
        Math::Lerp(a.y, b.y, t),
        Math::Lerp(a.z, b.z, t),
    };
}

[[nodiscard]] Math::Vector3 SampleVelocityInCone(Math::Random& rng,
                                                     const Math::Vector3& axisInput,
                                                     const float angleDegrees,
                                                     const float speed) noexcept {
    Math::Vector3 w{0.0F, 1.0F, 0.0F};
    if (Math::LengthSquared(axisInput) > 1e-12F) {
        w = Math::Normalize(axisInput);
    }
    const Math::Vector3 ref = std::abs(w.y) < 0.99F ? Math::Vector3{0.0F, 1.0F, 0.0F}
                                                       : Math::Vector3{1.0F, 0.0F, 0.0F};
    const Math::Vector3 uBasis = Math::Normalize(Math::Cross(ref, w));
    const Math::Vector3 vBasis = Math::Cross(w, uBasis);

    const float clampedAngle = std::clamp(angleDegrees, 0.0F, 180.0F);
    const float cosMax = std::cos(Math::DegToRad(clampedAngle));
    const float u = rng.NextFloat();
    const float v = rng.NextFloat();
    const float cosTheta = Math::Lerp(1.0F, cosMax, u);
    const float sinTheta = std::sqrt(std::max(0.0F, 1.0F - cosTheta * cosTheta));
    const float phi = 2.0F * Math::kPi * v;
    const Math::Vector3 dir =
        w * cosTheta + (uBasis * std::cos(phi) + vBasis * std::sin(phi)) * sinTheta;
    return dir * speed;
}

// Bounded analytic curl of a periodic vector potential. Each component is independent of its
// corresponding coordinate, so the mathematical divergence is zero. The low tier uses one
// harmonic rather than a second octave; no per-particle allocation or noise texture is needed.
[[nodiscard]] Math::Vector3 CurlField(Math::Vector3 position, float frequency, float phase,
                                      std::uint8_t quality) noexcept {
    frequency = std::clamp(frequency, 0.0F, 64.0F);
    const auto x = std::remainder(position.x * frequency + phase, 2.0F * Math::kPi);
    const auto y = std::remainder(position.y * frequency + phase, 2.0F * Math::kPi);
    const auto z = std::remainder(position.z * frequency + phase, 2.0F * Math::kPi);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return {};
    Math::Vector3 result{std::sin(y), std::sin(z), std::sin(x)};
    if (quality >= 1U) {
        result = (result + Math::Vector3{std::cos(z), std::cos(x), std::cos(y)}) * 0.5F;
    }
    return result;
}

[[nodiscard]] Math::Vector3 BoundedVector(Math::Vector3 value, float limit) noexcept {
    if (!Math::IsFinite(value) || !std::isfinite(limit) || limit <= 0.0F) return {};
    const float lenSq = Math::LengthSquared(value);
    if (!std::isfinite(lenSq)) return {};
    return lenSq > limit * limit ? value * (limit / std::sqrt(lenSq)) : value;
}

[[nodiscard]] float ColliderSurfaceDistance(const VfxColliderVolume& col, const Math::Vector3& world) noexcept {
    const Math::Vector3 delta = world - col.center;
    if (col.kind == VfxColliderShapeKind::Sphere) {
        return std::max(0.0F, std::sqrt(Math::LengthSquared(delta)) - col.radius);
    }
    if (col.kind == VfxColliderShapeKind::Capsule) {
        const auto up = Math::RotateVector(col.rotation, {0.0F, 1.0F, 0.0F});
        const float half = std::max(0.0F, col.height * 0.5F - col.radius);
        const auto near = delta - up * std::clamp(Math::Dot(delta, up), -half, half);
        return std::max(0.0F, std::sqrt(Math::LengthSquared(near)) - col.radius);
    }
    const auto local = Math::RotateVector(Math::Conjugate(col.rotation), delta);
    const Math::Vector3 outside{std::max(0.0F, std::abs(local.x) - col.halfExtents.x),
                               std::max(0.0F, std::abs(local.y) - col.halfExtents.y),
                               std::max(0.0F, std::abs(local.z) - col.halfExtents.z)};
    return std::sqrt(Math::LengthSquared(outside));
}

// Segment entry against a radius-expanded oriented box (in its local coordinates).
// An outside particle returns to its entry face even if its endpoint passes the center.
// If already overlapping, inward motion is corrected at time zero while outward escape is legal.
[[nodiscard]] bool SweepBoxEntry(const Math::Vector3& start, const Math::Vector3& end,
    const Math::Vector3& ext, Math::Vector3& contact, Math::Vector3& normal, float& time) noexcept {
    if (!Math::IsFinite(start) || !Math::IsFinite(end)) return false;
    const auto delta = end - start;
    if (std::abs(start.x) < ext.x && std::abs(start.y) < ext.y && std::abs(start.z) < ext.z) {
        const float px=ext.x-std::abs(start.x), py=ext.y-std::abs(start.y), pz=ext.z-std::abs(start.z);
        float penetration{};
        if (py<=px && py<=pz) { normal={0.0F,start.y>=0.0F?1.0F:-1.0F,0.0F}; penetration=py; }
        else if (px<=pz) { normal={start.x>=0.0F?1.0F:-1.0F,0.0F,0.0F}; penetration=px; }
        else { normal={0.0F,0.0F,start.z>=0.0F?1.0F:-1.0F}; penetration=pz; }
        if (Math::Dot(delta,normal)>=0.0F) return false;
        contact=start+normal*(penetration+1.0e-4F); time=0.0F; return true;
    }
    const float p[3]{start.x,start.y,start.z};
    const float d[3]{delta.x,delta.y,delta.z};
    const float e[3]{ext.x,ext.y,ext.z};
    float enter=0.0F, leave=1.0F;
    int entryAxis=-1;
    float entrySign=0.0F;
    for (int axis=0; axis<3; ++axis) {
        if (std::abs(d[axis]) < 1.0e-7F) {
            if (p[axis] < -e[axis] || p[axis] > e[axis]) return false;
            continue;
        }
        float a=(-e[axis]-p[axis])/d[axis];
        float b=(e[axis]-p[axis])/d[axis];
        const float sign=d[axis]>0.0F ? -1.0F : 1.0F;
        if (a>b) std::swap(a,b);
        if (a>=enter) { enter=a; entryAxis=axis; entrySign=sign; }
        leave=std::min(leave,b);
        if (enter>leave) return false;
    }
    if (entryAxis<0 || enter>1.0F || leave<0.0F) return false;
    normal={};
    if (entryAxis==0) normal.x=entrySign;
    else if (entryAxis==1) normal.y=entrySign;
    else normal.z=entrySign;
    time=enter;
    contact=start+delta*enter+normal*1.0e-4F;
    return true;
}

[[nodiscard]] bool SweepSphereEntry(const Math::Vector3& start, const Math::Vector3& end,
    const Math::Vector3& center, float radius, Math::Vector3& contact,
    Math::Vector3& normal, float& time) noexcept {
    const auto offset=start-center, delta=end-start;
    const float c=Math::Dot(offset,offset)-radius*radius;
    const float a=Math::Dot(delta,delta), b=Math::Dot(offset,delta);
    if (c<0.0F) {
        const float distance=Math::Length(offset);
        if (distance<=1.0e-6F) return false;
        normal=offset*(1.0F/distance);
        if (Math::Dot(delta,normal)>=0.0F) return false;
        contact=center+normal*(radius+1.0e-4F); time=0.0F; return true;
    }
    if (a <= 1.0e-12F || b >= 0.0F) return false;
    const float disc=b*b-a*c;
    if (disc<0.0F) return false;
    const float t=(-b-std::sqrt(disc))/a;
    if (!(t>=0.0F && t<=1.0F)) return false;
    const auto hit=start+delta*t;
    normal=Math::Normalize(hit-center);
    contact=hit+normal*1.0e-4F;
    time=t;
    return true;
}

[[nodiscard]] bool SweepCapsuleEntry(const Math::Vector3& start, const Math::Vector3& end,
    float halfSeg, float radius, Math::Vector3& contact, Math::Vector3& normal, float& time) noexcept {
    const auto nearest=Math::Vector3{0.0F,std::clamp(start.y,-halfSeg,halfSeg),0.0F};
    const auto delta=end-start;
    const auto offset=start-nearest;
    if (Math::LengthSquared(offset)<radius*radius) {
        const float distance=Math::Length(offset);
        if (distance<=1.0e-6F) return false;
        normal=offset*(1.0F/distance);
        if (Math::Dot(delta,normal)>=0.0F) return false;
        contact=nearest+normal*(radius+1.0e-4F); time=0.0F; return true;
    }
    float best=2.0F;
    const float a=delta.x*delta.x+delta.z*delta.z;
    const float b=start.x*delta.x+start.z*delta.z;
    const float c=start.x*start.x+start.z*start.z-radius*radius;
    const float disc=b*b-a*c;
    if (a>1.0e-12F && c>=0.0F && b<0.0F && disc>=0.0F) {
        const float t=(-b-std::sqrt(disc))/a;
        const auto hit=start+delta*t;
        if (t>=0.0F && t<=1.0F && std::abs(hit.y)<=halfSeg) {
            best=t; normal=Math::Normalize(Math::Vector3{hit.x,0.0F,hit.z});
            contact=hit+normal*1.0e-4F;
        }
    }
    for (const float y : {-halfSeg,halfSeg}) {
        Math::Vector3 hit{}, n{}; float t{};
        if (SweepSphereEntry(start,end,{0.0F,y,0.0F},radius,hit,n,t) && t<best) {
            best=t; contact=hit; normal=n;
        }
    }
    if (best>1.0F) return false;
    time=best;
    return true;
}

struct CollisionEntry {
    float time=2.0F;
    Math::Vector3 point{}, normal{};
    const VfxColliderVolume* collider=nullptr;
};
[[nodiscard]] CollisionEntry FindCollisionEntry(const Math::Vector3& start, const Math::Vector3& end,
    float radius, float dt, std::span<const VfxColliderVolume> colliders) noexcept {
    CollisionEntry best;
    for (const auto& col : colliders) {
        if (!Math::IsFinite(col.center)||!Math::IsFinite(col.velocity)) continue;
        const auto from=start-(col.center-col.velocity*dt), to=end-col.center;
        Math::Vector3 hit{}, normal{}; float time{}; bool found=false;
        if (col.kind==VfxColliderShapeKind::Sphere) {
            found=SweepSphereEntry(from,to,{},std::max(0.001F,col.radius)+radius,hit,normal,time);
        } else {
            const auto inv=Math::Conjugate(col.rotation);
            const auto a=Math::RotateVector(inv,from), b=Math::RotateVector(inv,to);
            if (col.kind==VfxColliderShapeKind::Box) {
                const Math::Vector3 ext{std::max(0.001F,col.halfExtents.x)+radius,
                    std::max(0.001F,col.halfExtents.y)+radius,std::max(0.001F,col.halfExtents.z)+radius};
                found=SweepBoxEntry(a,b,ext,hit,normal,time);
            } else if (col.kind==VfxColliderShapeKind::Capsule) {
                found=SweepCapsuleEntry(a,b,std::max(0.0F,col.height*0.5F-col.radius),
                    std::max(0.001F,col.radius)+radius,hit,normal,time);
            }
            if (found) { hit=Math::RotateVector(col.rotation,hit); normal=Math::RotateVector(col.rotation,normal); }
        }
        if (found && time<best.time) best={time,col.center+hit,normal,&col};
    }
    return best;
}

[[nodiscard]] std::uint32_t CollisionSpawnCapacity(const ParticleProgram& program,
    std::uint8_t quality, std::uint32_t capacity) noexcept {
    const bool collides=std::any_of(program.particleUpdateOps.begin(),program.particleUpdateOps.end(),
        [](const auto& op){return op.type==Asset::ParticleModuleType::CollisionPhysics;});
    constexpr std::uint32_t limits[]{2000U,8000U,16384U};
    return collides ? std::min(capacity,limits[std::min<std::uint8_t>(quality,2U)]) : capacity;
}

constexpr std::size_t kInitialParticleStorageReserve = 128U;

void ReserveParticleStateStorage(const ParticleProgram& program, VfxEmitterState& state) {
    // Reserve a small warm-start block instead of the full authored maximum. This avoids
    // repeated early-frame reallocations without committing large amounts of memory for
    // emitters that are configured for high particle counts but rarely reach them.
    const std::size_t reserveCount = std::min<std::size_t>(
        program.maxParticles, kInitialParticleStorageReserve);
    if (reserveCount == 0U) {
        return;
    }

    state.id.reserve(reserveCount);
    state.seed.reserve(reserveCount);
    state.age.reserve(reserveCount);
    state.lifetime.reserve(reserveCount);
    state.normalizedAge.reserve(reserveCount);

    const VfxAttributeMask mask = program.attributeMask;
    if (HasVfxAttribute(mask, VfxAttributeBit::Position)) {
        state.posX.reserve(reserveCount);
        state.posY.reserve(reserveCount);
        state.posZ.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Velocity)) {
        state.velX.reserve(reserveCount);
        state.velY.reserve(reserveCount);
        state.velZ.reserve(reserveCount);
        state.accX.reserve(reserveCount);
        state.accY.reserve(reserveCount);
        state.accZ.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Color)) {
        state.colR.reserve(reserveCount);
        state.colG.reserve(reserveCount);
        state.colB.reserve(reserveCount);
        state.colA.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnColor)) {
        state.spawnColR.reserve(reserveCount);
        state.spawnColG.reserve(reserveCount);
        state.spawnColB.reserve(reserveCount);
        state.spawnColA.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Size)) {
        state.sizeX.reserve(reserveCount);
        state.sizeY.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnSize)) {
        state.spawnSizeX.reserve(reserveCount);
        state.spawnSizeY.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Rotation)) {
        state.rotation.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Spin)) {
        state.spin.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Frame)) {
        state.frame.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Mass)) {
        state.mass.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::PrevPosition)) {
        state.prevX.reserve(reserveCount);
        state.prevY.reserve(reserveCount);
        state.prevZ.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnOrigin)) {
        state.spawnX.reserve(reserveCount);
        state.spawnY.reserve(reserveCount);
        state.spawnZ.reserve(reserveCount);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnOrientation)) {
        state.spawnOrientation.reserve(reserveCount);
    }

    const bool needsCollisionScratch = std::any_of(
        program.particleUpdateOps.begin(), program.particleUpdateOps.end(),
        [](const VfxParticleUpdateOp& op) {
            return op.type == Asset::ParticleModuleType::CollisionPlane ||
                   op.type == Asset::ParticleModuleType::CollisionDepth ||
                   op.type == Asset::ParticleModuleType::CollisionPhysics ||
                   op.type == Asset::ParticleModuleType::EventOnCollision;
        });
    if (needsCollisionScratch) {
        state.collidedThisStep.reserve(reserveCount);
    }
}

void ResetEmitterStateArrays(const ParticleProgram& program,
                                VfxEmitterState& state,
                                const VfxOwner& initialOwner) {
    state.liveCount = 0U;
    state.nextId = 0U;
    state.emitterAge = 0.0F;
    state.completed = false;
    state.hasLastOwnerPos = true;
    state.lastOwnerPos = initialOwner.position;
    state.spawnCarry.assign(program.emitterUpdateOps.size(), 0.0);
    state.stepCounter = 0U;

    state.posX.clear();
    state.posY.clear();
    state.posZ.clear();
    state.velX.clear();
    state.velY.clear();
    state.velZ.clear();
    state.age.clear();
    state.lifetime.clear();
    state.colR.clear();
    state.colG.clear();
    state.colB.clear();
    state.colA.clear();
    state.spawnColR.clear();
    state.spawnColG.clear();
    state.spawnColB.clear();
    state.spawnColA.clear();
    state.sizeX.clear();
    state.sizeY.clear();
    state.spawnSizeX.clear();
    state.spawnSizeY.clear();
    state.rotation.clear();
    state.spin.clear();
    state.frame.clear();
    state.mass.clear();
    state.prevX.clear();
    state.prevY.clear();
    state.prevZ.clear();
    state.spawnX.clear();
    state.spawnY.clear();
    state.spawnZ.clear();
    state.spawnOrientation.clear();
    state.id.clear();
    state.seed.clear();
    state.accX.clear();
    state.accY.clear();
    state.accZ.clear();
    state.normalizedAge.clear();

    state.liveBounds = Math::Aabb{};
    state.hasLiveBounds = false;
}

void SwapRemoveParticleAt(VfxEmitterState& state,
                             const VfxAttributeMask mask,
                             const std::size_t index) {
    const std::size_t last = state.liveCount - 1U;
    auto removeFrom = [index, last](auto& vec) {
        if (index < last) {
            vec[index] = vec[last];
        }
        vec.pop_back();
    };

    removeFrom(state.id);
    removeFrom(state.seed);
    removeFrom(state.age);
    removeFrom(state.lifetime);

    if (HasVfxAttribute(mask, VfxAttributeBit::Position)) {
        removeFrom(state.posX);
        removeFrom(state.posY);
        removeFrom(state.posZ);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Velocity)) {
        removeFrom(state.velX);
        removeFrom(state.velY);
        removeFrom(state.velZ);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Color)) {
        removeFrom(state.colR);
        removeFrom(state.colG);
        removeFrom(state.colB);
        removeFrom(state.colA);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnColor)) {
        removeFrom(state.spawnColR);
        removeFrom(state.spawnColG);
        removeFrom(state.spawnColB);
        removeFrom(state.spawnColA);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Size)) {
        removeFrom(state.sizeX);
        removeFrom(state.sizeY);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnSize)) {
        removeFrom(state.spawnSizeX);
        removeFrom(state.spawnSizeY);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Rotation)) {
        removeFrom(state.rotation);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Spin)) {
        removeFrom(state.spin);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Frame)) {
        removeFrom(state.frame);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Mass)) {
        removeFrom(state.mass);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::PrevPosition)) {
        removeFrom(state.prevX);
        removeFrom(state.prevY);
        removeFrom(state.prevZ);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnOrigin)) {
        removeFrom(state.spawnX);
        removeFrom(state.spawnY);
        removeFrom(state.spawnZ);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnOrientation)) {
        removeFrom(state.spawnOrientation);
    }

    --state.liveCount;
}

void PushSpawnedParticle(const std::size_t emitterIndex,
                            const ParticleProgram& program,
                            VfxEmitterState& state,
                            const std::uint32_t instanceSeed,
                            const Math::Vector3& spawnOriginPos,
                            const VfxOwner& owner,
                            const std::vector<VfxParameterValue>& parameters) {
    const std::uint32_t particleId = state.nextId++;
    const std::uint32_t particleSeed = HashVfxSeed(EffectiveSeed(program, instanceSeed), particleId);
    Math::Random rng(particleSeed, static_cast<std::uint64_t>(emitterIndex));

    Math::Vector3 localPos{};
    Math::Vector3 localVel{};
    float inheritOwnerVelScale = 0.0F;
    float particleLifetime = 1.0F;
    VfxLinearColorAlpha color{{1.0F, 1.0F, 1.0F}, 1.0F};
    float sizeX = 1.0F;
    float sizeY = 1.0F;
    float rotationDeg = 0.0F;
    float spinDeg = 0.0F;
    float spriteFrame = 0.0F;
    float particleMass = 1.0F;

    for (const VfxParticleSpawnOp& op : program.particleSpawnOps) {
        switch (op.type) {
            case Asset::ParticleModuleType::ShapePoint: {
                const VfxShapeSample sample = SampleShapePoint(rng);
                localPos = sample.position;
                const float ns = EvaluateCompiledFloatInput(op.normalSpeed, 0.0F, &rng,
                                                               program.curveTables, parameters);
                if (ns != 0.0F) {
                    localVel += sample.normal * ns;
                }
                break;
            }
            case Asset::ParticleModuleType::ShapeSphere: {
                const float radius = EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng,
                                                                   program.curveTables, parameters);
                const VfxShapeSample sample = SampleShapeSphere(rng, radius, op.surface != 0, op.hemisphere != 0);
                localPos = sample.position;
                const float ns = EvaluateCompiledFloatInput(op.normalSpeed, 0.0F, &rng,
                                                               program.curveTables, parameters);
                if (ns != 0.0F) {
                    localVel += sample.normal * ns;
                }
                break;
            }
            case Asset::ParticleModuleType::ShapeBox: {
                const Math::Vector3 size = EvaluateCompiledVectorInput(op.vecA, &rng, parameters);
                const VfxShapeSample sample = SampleShapeBox(rng, size, op.surface != 0);
                localPos = sample.position;
                const float ns = EvaluateCompiledFloatInput(op.normalSpeed, 0.0F, &rng,
                                                               program.curveTables, parameters);
                if (ns != 0.0F) {
                    localVel += sample.normal * ns;
                }
                break;
            }
            case Asset::ParticleModuleType::ShapeCone: {
                const float angle = EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng,
                                                                  program.curveTables, parameters);
                const float length = EvaluateCompiledFloatInput(op.floatB, 0.0F, &rng,
                                                                   program.curveTables, parameters);
                const float radius = EvaluateCompiledFloatInput(op.floatC, 0.0F, &rng,
                                                                   program.curveTables, parameters);
                const VfxShapeSample sample = SampleShapeCone(rng, angle, length, radius, op.surface != 0);
                localPos = sample.position;
                const float ns = EvaluateCompiledFloatInput(op.normalSpeed, 0.0F, &rng,
                                                               program.curveTables, parameters);
                if (ns != 0.0F) {
                    localVel += sample.normal * ns;
                }
                break;
            }
            case Asset::ParticleModuleType::ShapeCylinder: {
                const float radius = EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng,
                                                                   program.curveTables, parameters);
                const float height = EvaluateCompiledFloatInput(op.floatB, 0.0F, &rng,
                                                                   program.curveTables, parameters);
                const VfxShapeSample sample = SampleShapeCylinder(rng, radius, height, op.surface != 0);
                localPos = sample.position;
                const float ns = EvaluateCompiledFloatInput(op.normalSpeed, 0.0F, &rng,
                                                               program.curveTables, parameters);
                if (ns != 0.0F) {
                    localVel += sample.normal * ns;
                }
                break;
            }
            case Asset::ParticleModuleType::ShapeTorus: {
                const float majorRadius = EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng,
                                                                        program.curveTables, parameters);
                const float minorRadius = EvaluateCompiledFloatInput(op.floatB, 0.0F, &rng,
                                                                        program.curveTables, parameters);
                const VfxShapeSample sample = SampleShapeTorus(rng, majorRadius, minorRadius, op.surface != 0);
                localPos = sample.position;
                const float ns = EvaluateCompiledFloatInput(op.normalSpeed, 0.0F, &rng,
                                                               program.curveTables, parameters);
                if (ns != 0.0F) {
                    localVel += sample.normal * ns;
                }
                break;
            }
            case Asset::ParticleModuleType::SpawnTransform: {
                const auto offset=EvaluateCompiledVectorInput(op.vecA,&rng,parameters);
                const auto axis=EvaluateCompiledVectorInput(op.vecB,&rng,parameters);
                const float angle=EvaluateCompiledFloatInput(op.floatA,0.0F,&rng,program.curveTables,parameters);
                Math::Quaternion q;
                if (Math::IsFinite(axis) && Math::LengthSquared(axis)>1.0e-8F && std::isfinite(angle) &&
                    Math::TryMakeAxisAngle(Math::Normalize(axis),std::remainder(angle,360.0F)*Math::kPi/180.0F,q)) {
                    localPos=Math::RotateVector(q,localPos);
                    localVel=Math::RotateVector(q,localVel);
                }
                if(Math::IsFinite(offset)) localPos+=offset;
                break;
            }
            case Asset::ParticleModuleType::InitialVelocity:
                localVel = EvaluateCompiledVectorInput(op.vecA, &rng, parameters);
                break;
            case Asset::ParticleModuleType::VelocityInCone: {
                const Math::Vector3 axis = EvaluateCompiledVectorInput(op.vecA, &rng, parameters);
                const float angle = EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng,
                                                                  program.curveTables, parameters);
                const float speed = EvaluateCompiledFloatInput(op.floatB, 0.0F, &rng,
                                                                  program.curveTables, parameters);
                localVel = SampleVelocityInCone(rng, axis, angle, speed);
                break;
            }
            case Asset::ParticleModuleType::InitialLifetime:
                particleLifetime = std::max(
                    0.0F, EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng, program.curveTables, parameters));
                break;
            case Asset::ParticleModuleType::InitialColor:
                color = EvaluateCompiledColorInput(op.colorA, 0.0F, &rng, program.gradientTables, parameters);
                break;
            case Asset::ParticleModuleType::InitialSize: {
                const float sFloat = EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng,
                                                                   program.curveTables, parameters);
                const Math::Vector3 sVec = EvaluateCompiledVectorInput(op.vecA, &rng, parameters);
                sizeX = sFloat * sVec.x;
                sizeY = sFloat * sVec.y;
                break;
            }
            case Asset::ParticleModuleType::InitialRotation:
                rotationDeg = EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng,
                                                            program.curveTables, parameters);
                break;
            case Asset::ParticleModuleType::InitialSpin:
                spinDeg = EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng,
                                                        program.curveTables, parameters);
                break;
            case Asset::ParticleModuleType::InitialSpriteFrame:
                spriteFrame = EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng,
                                                            program.curveTables, parameters);
                break;
            case Asset::ParticleModuleType::InitialMass:
                particleMass = std::max(
                    1e-4F, EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng, program.curveTables, parameters));
                break;
            case Asset::ParticleModuleType::InheritOwnerVelocity:
                inheritOwnerVelScale += EvaluateCompiledFloatInput(op.floatA, 0.0F, &rng,
                                                                      program.curveTables, parameters);
                break;
            default:
                break;
        }
    }

    Math::Vector3 finalPos = localPos;
    Math::Vector3 finalVel = localVel;
    if (program.space == Asset::ParticleSimSpace::World) {
        finalPos = spawnOriginPos + Math::RotateVector(owner.rotation, localPos);
        finalVel = Math::RotateVector(owner.rotation, localVel) + owner.velocity * inheritOwnerVelScale;
    } else if (inheritOwnerVelScale != 0.0F) {
        finalVel += Math::RotateVector(Math::Conjugate(owner.rotation), owner.velocity) *
                    inheritOwnerVelScale;
    }

    const VfxAttributeMask mask = program.attributeMask;
    state.id.push_back(particleId);
    state.seed.push_back(particleSeed);
    state.age.push_back(0.0F);
    state.lifetime.push_back(particleLifetime);

    if (HasVfxAttribute(mask, VfxAttributeBit::Position)) {
        state.posX.push_back(finalPos.x);
        state.posY.push_back(finalPos.y);
        state.posZ.push_back(finalPos.z);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Velocity)) {
        state.velX.push_back(finalVel.x);
        state.velY.push_back(finalVel.y);
        state.velZ.push_back(finalVel.z);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Color)) {
        state.colR.push_back(color.color.r);
        state.colG.push_back(color.color.g);
        state.colB.push_back(color.color.b);
        state.colA.push_back(color.alpha);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnColor)) {
        state.spawnColR.push_back(color.color.r);
        state.spawnColG.push_back(color.color.g);
        state.spawnColB.push_back(color.color.b);
        state.spawnColA.push_back(color.alpha);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Size)) {
        state.sizeX.push_back(sizeX);
        state.sizeY.push_back(sizeY);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnSize)) {
        state.spawnSizeX.push_back(sizeX);
        state.spawnSizeY.push_back(sizeY);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Rotation)) {
        state.rotation.push_back(rotationDeg);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Spin)) {
        state.spin.push_back(spinDeg);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Frame)) {
        state.frame.push_back(spriteFrame);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::Mass)) {
        state.mass.push_back(particleMass);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::PrevPosition)) {
        state.prevX.push_back(finalPos.x);
        state.prevY.push_back(finalPos.y);
        state.prevZ.push_back(finalPos.z);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnOrigin)) {
        state.spawnX.push_back(finalPos.x);
        state.spawnY.push_back(finalPos.y);
        state.spawnZ.push_back(finalPos.z);
    }
    if (HasVfxAttribute(mask, VfxAttributeBit::SpawnOrientation)) {
        state.spawnOrientation.push_back(owner.rotation);
    }

    ++state.liveCount;
}

[[nodiscard]] std::uint64_t EvaluateBurstCrossings(const VfxEmitterUpdateOp& op,
                                                      const ParticleProgram& program,
                                                      const std::vector<VfxParameterValue>& parameters,
                                                      const float sliceStart,
                                                      const float sliceEnd,
                                                      const float sliceNormAge,
                                                      const float effectiveSpawnScale) noexcept {
    const std::int32_t rawCount = op.count;
    if (rawCount <= 0 || effectiveSpawnScale <= 0.0F || sliceEnd <= sliceStart) {
        return 0ULL;
    }

    const std::uint32_t scaledCount = effectiveSpawnScale == 1.0F
        ? static_cast<std::uint32_t>(rawCount)
        : static_cast<std::uint32_t>(std::max(0.0F, std::floor(static_cast<float>(rawCount) * effectiveSpawnScale)));
    if (scaledCount == 0U) {
        return 0ULL;
    }

    const float time = std::max(
        0.0F, EvaluateCompiledFloatInput(op.time, sliceNormAge, nullptr, program.curveTables, parameters));
    const float interval = std::max(
        0.0F, EvaluateCompiledFloatInput(op.interval, sliceNormAge, nullptr, program.curveTables, parameters));

    if (interval <= 1e-6F) {
        if (time >= sliceStart && time < sliceEnd) {
            const std::uint32_t repeatCount = op.cycles <= 1 ? 1U : static_cast<std::uint32_t>(op.cycles);
            return static_cast<std::uint64_t>(scaledCount) * static_cast<std::uint64_t>(repeatCount);
        }
        return 0ULL;
    }

    const std::int64_t maxK = op.cycles > 0 ? static_cast<std::int64_t>(op.cycles - 1) : 100000LL;
    const double dStart =
        std::floor((static_cast<double>(sliceStart) - static_cast<double>(time)) / static_cast<double>(interval)) -
        1.0;
    const double dEnd =
        std::ceil((static_cast<double>(sliceEnd) - static_cast<double>(time)) / static_cast<double>(interval)) + 1.0;
    const std::int64_t kStart = std::max<std::int64_t>(0, static_cast<std::int64_t>(dStart));
    const std::int64_t kEnd = std::min<std::int64_t>(maxK, static_cast<std::int64_t>(dEnd));

    std::uint64_t firings = 0ULL;
    for (std::int64_t k = kStart; k <= kEnd; ++k) {
        const float burstTime = time + static_cast<float>(k) * interval;
        if (burstTime >= sliceStart && burstTime < sliceEnd) {
            ++firings;
        }
    }
    return firings * static_cast<std::uint64_t>(scaledCount);
}

void RunKillPass(const ParticleProgram& program,
                    VfxEmitterState& state,
                    const VfxOwner& owner,
                    const std::vector<VfxParameterValue>& parameters,
                    const std::span<const VfxParticleUpdateOp* const> killBoundsOps,
                    const std::span<const VfxParticleUpdateOp* const> deathEventOps,
                    std::vector<VfxSubEmitEvent>& outSubEmits) {
    if (state.liveCount == 0U) {
        return;
    }

    const bool hasPosition = HasVfxAttribute(program.attributeMask, VfxAttributeBit::Position);
    const bool isLocalSpace = program.space == Asset::ParticleSimSpace::Local;
    for (std::size_t reverseIdx = state.liveCount; reverseIdx > 0U; --reverseIdx) {
        const std::size_t i = reverseIdx - 1U;
        bool shouldKill = !(state.age[i] < state.lifetime[i]);

        if (!shouldKill && !killBoundsOps.empty()) {
            const float px = state.posX[i];
            const float py = state.posY[i];
            const float pz = state.posZ[i];
            for (const VfxParticleUpdateOp* op : killBoundsOps) {
                const Math::Vector3 minV = EvaluateCompiledVectorInput(op->vecA, nullptr, parameters);
                const Math::Vector3 maxV = EvaluateCompiledVectorInput(op->vecB, nullptr, parameters);
                const bool inside = (px >= minV.x && px <= maxV.x) &&
                                    (py >= minV.y && py <= maxV.y) &&
                                    (pz >= minV.z && pz <= maxV.z);
                if (op->intA != 0 ? inside : !inside) {
                    shouldKill = true;
                    break;
                }
            }
        }

        if (shouldKill) {
            if (!deathEventOps.empty()) {
                const Math::Vector3 simPos = hasPosition
                    ? Math::Vector3{state.posX[i], state.posY[i], state.posZ[i]}
                    : Math::Vector3{};
                const Math::Vector3 worldPos = isLocalSpace
                    ? (owner.position + Math::RotateVector(owner.rotation, simPos))
                    : simPos;
                for (const VfxParticleUpdateOp* eventOp : deathEventOps) {
                    outSubEmits.push_back(VfxSubEmitEvent{
                        eventOp->targetEmitterIndex,
                        static_cast<std::uint32_t>(eventOp->intA),
                        worldPos,
                    });
                }
            }
            SwapRemoveParticleAt(state, program.attributeMask, i);
        }
    }
}

void UpdateLiveBounds(const ParticleProgram& program,
                         VfxEmitterState& state,
                         const VfxOwner& owner) {
    if (state.liveCount == 0U) {
        state.liveBounds = Math::Aabb{};
        state.hasLiveBounds = false;
        return;
    }

    if (!HasVfxAttribute(program.attributeMask, VfxAttributeBit::Position)) {
        const Math::Vector3 origin =
            program.space == Asset::ParticleSimSpace::World ? owner.position : Math::Vector3{};
        state.liveBounds = Math::Aabb{origin, origin};
        state.hasLiveBounds = true;
        return;
    }

    float minX = state.posX[0];
    float minY = state.posY[0];
    float minZ = state.posZ[0];
    float maxX = minX;
    float maxY = minY;
    float maxZ = minZ;

    for (std::size_t i = 1U; i < state.liveCount; ++i) {
        minX = std::min(minX, state.posX[i]);
        minY = std::min(minY, state.posY[i]);
        minZ = std::min(minZ, state.posZ[i]);
        maxX = std::max(maxX, state.posX[i]);
        maxY = std::max(maxY, state.posY[i]);
        maxZ = std::max(maxZ, state.posZ[i]);
    }
    state.liveBounds = Math::Aabb{
        Math::Vector3{minX, minY, minZ},
        Math::Vector3{maxX, maxY, maxZ},
    };
    state.hasLiveBounds = true;
}

} // namespace

bool IsVfxColliderMoving(const VfxColliderVolume& col) noexcept {
    return (Math::IsFinite(col.velocity)&&Math::LengthSquared(col.velocity)>=1e-6F)||
           (Math::IsFinite(col.angularVelocity)&&Math::LengthSquared(col.angularVelocity)>=1e-6F);
}
Math::Vector3 VfxColliderSurfaceVelocity(const VfxColliderVolume& col,const Math::Vector3& p) noexcept {
    const auto linear=Math::IsFinite(col.velocity)?col.velocity:Math::Vector3{};
    const auto angular=Math::IsFinite(col.angularVelocity)&&Math::IsFinite(p)&&Math::IsFinite(col.center)
        ? Math::Cross(col.angularVelocity,p-col.center):Math::Vector3{};
    return BoundedVector(linear+angular,60.F);
}

bool VfxInstance::Initialize(const Asset::ParticleSystemAsset& system,
                                   const VfxOwner& initialOwner,
                                   const std::uint32_t instanceSeed,
                                   const VfxCompileContext& compileContext,
                                   std::vector<ParticleCompileMessage>* const outMessages,
                                   const std::span<const Asset::ParticleUserParameter> initialOverrides) {
    if (outMessages != nullptr) {
        outMessages->clear();
    }
    Math::Quaternion normalizedInitialRotation;
    if (!Math::IsFinite(initialOwner.position) || !Math::IsFinite(initialOwner.velocity) ||
        !Math::TryNormalize(initialOwner.rotation, normalizedInitialRotation)) {
        if (outMessages != nullptr) {
            outMessages->clear();
            outMessages->push_back(ParticleCompileMessage{
                ParticleCompileMessage::Severity::Error,
                0U,
                "Initial VFX owner transform must contain finite position and velocity and a valid rotation.",
            });
        }
        return false;
    }
    if (!Asset::IsParticleSystemAssetValid(system)) {
        if (outMessages != nullptr) {
            outMessages->push_back(ParticleCompileMessage{
                ParticleCompileMessage::Severity::Error,
                0U,
                "Particle system asset failed structural validation.",
            });
        }
        return false;
    }

    std::vector<EmitterRuntime> compiledEmitters;
    compiledEmitters.resize(system.emitters.size());
    for (std::size_t idx = 0U; idx < system.emitters.size(); ++idx) {
        std::vector<ParticleCompileMessage> emitterMessages;
        const bool ok = CompileParticleEmitter(system, idx, compileContext, compiledEmitters[idx].program,
                                                  emitterMessages);
        if (outMessages != nullptr) {
            outMessages->insert(outMessages->end(), emitterMessages.begin(), emitterMessages.end());
        }
        if (!ok) {
            return false;
        }
    }

    m_emitters = std::move(compiledEmitters);
    m_simulationOwnership.Reset(m_emitters.size());
    for (auto& emitter : m_emitters) {
        emitter.backendSelectionPending=emitter.program.target!=Asset::ParticleSimTarget::Cpu;
        emitter.backendStatus=emitter.backendSelectionPending
            ? "CPU (GPU selection pending)" : "CPU (authored)";
    }
    for (EmitterRuntime& emitter : m_emitters) {
        ReserveParticleStateStorage(emitter.program, emitter.state);
        emitter.tracksCollisionEvents = std::any_of(
            emitter.program.particleUpdateOps.begin(), emitter.program.particleUpdateOps.end(),
            [](const VfxParticleUpdateOp& op) {
                return op.type == Asset::ParticleModuleType::CollisionPlane ||
                       op.type == Asset::ParticleModuleType::CollisionDepth ||
                       op.type == Asset::ParticleModuleType::CollisionPhysics ||
                       op.type == Asset::ParticleModuleType::EventOnCollision;
            });
        const bool hasPosition = HasVfxAttribute(emitter.program.attributeMask, VfxAttributeBit::Position);
        for (const VfxParticleUpdateOp& op : emitter.program.particleUpdateOps) {
            emitter.hasFluidFlow |= op.type == Asset::ParticleModuleType::FluidFlow;
            if (op.type == Asset::ParticleModuleType::KillByBounds && hasPosition) {
                emitter.killBoundsOps.push_back(&op);
            } else if (op.type == Asset::ParticleModuleType::EventOnDeath && op.intA > 0 &&
                       op.targetEmitterIndex != std::numeric_limits<std::uint32_t>::max()) {
                emitter.deathEventOps.push_back(&op);
            }
        }
    }
    m_profileSamples.clear();
    m_lastTickCpuMs = 0.0F;
    m_profileFrameActive = false;
    m_instanceSeed = instanceSeed != 0U ? instanceSeed : 1U;
    m_duration = system.duration;
    m_looping = system.looping;
    m_warmUpSeconds = system.warmUpSeconds;
    m_fixedBounds = system.fixedBounds;
    m_scalability = system.scalability;

    m_defaultParameters.clear();
    m_parameterIndices.clear();
    m_defaultParameters.reserve(system.parameters.size());
    for (std::uint32_t idx = 0U; idx < static_cast<std::uint32_t>(system.parameters.size()); ++idx) {
        m_defaultParameters.push_back(ConvertParameter(system.parameters[idx]));
        m_parameterIndices.emplace(system.parameters[idx].name, idx);
    }
    m_parameters = m_defaultParameters;
    ApplyParameterValues(initialOverrides);
    m_initialized = true;

    VfxOwner safeInitialOwner = initialOwner;
    safeInitialOwner.rotation = normalizedInitialRotation;
    Reset(safeInitialOwner);
    return true;
}

void VfxInstance::Reset(const VfxOwner& initialOwner) {
    m_gpuSubEmitScratch.clear();
    VfxOwner safeOwner = initialOwner;
    Math::Quaternion normalizedRotation;
    if (!Math::IsFinite(safeOwner.position) || !Math::IsFinite(safeOwner.velocity) ||
        !Math::TryNormalize(safeOwner.rotation, normalizedRotation)) {
        return;
    }
    safeOwner.rotation = normalizedRotation;
    const bool profilingWasEnabled = m_profilingEnabled;
    m_profilingEnabled = false; // Warm-up is initialization work, not a live-frame sample.
    m_profileFrameActive = false;
    m_profileSamples.clear();
    m_lastTickCpuMs = 0.0F;
    m_stopped = false;
    m_killed = false;
    m_lastOwnerPos = safeOwner.position;
    for (EmitterRuntime& emitter : m_emitters) {
        ResetEmitterStateArrays(emitter.program, emitter.state, safeOwner);
        emitter.fluidFlow.Reset();
        emitter.gpuFluidCells=0U;
    }

    AssignFluidFieldBudget(safeOwner.qualityLevel == 0U ? 0U : safeOwner.fluidFieldBudget);
    if (m_initialized && m_warmUpSeconds > 0.0F) {
        float remaining = m_warmUpSeconds;
        while (remaining > 1e-6F) {
            const float step = std::min(remaining, kWarmUpStepDt);
            StepSingleSubstep(step, safeOwner.position, safeOwner, 1.0F, {});
            remaining -= step;
        }
    }
    m_profilingEnabled = profilingWasEnabled;
}

void VfxInstance::Stop() noexcept {
    m_stopped = true;
}

void VfxInstance::Kill() noexcept {
    m_stopped = true;
    m_killed = true;
    for (EmitterRuntime& emitter : m_emitters) {
        emitter.fluidFlow.Reset();
        emitter.state.completed = true;
        emitter.state.liveCount = 0U;
        emitter.state.posX.clear();
        emitter.state.posY.clear();
        emitter.state.posZ.clear();
        emitter.state.velX.clear();
        emitter.state.velY.clear();
        emitter.state.velZ.clear();
        emitter.state.age.clear();
        emitter.state.lifetime.clear();
        emitter.state.colR.clear();
        emitter.state.colG.clear();
        emitter.state.colB.clear();
        emitter.state.colA.clear();
        emitter.state.spawnColR.clear();
        emitter.state.spawnColG.clear();
        emitter.state.spawnColB.clear();
        emitter.state.spawnColA.clear();
        emitter.state.sizeX.clear();
        emitter.state.sizeY.clear();
        emitter.state.spawnSizeX.clear();
        emitter.state.spawnSizeY.clear();
        emitter.state.rotation.clear();
        emitter.state.spin.clear();
        emitter.state.frame.clear();
        emitter.state.mass.clear();
        emitter.state.prevX.clear();
        emitter.state.prevY.clear();
        emitter.state.prevZ.clear();
        emitter.state.spawnX.clear();
        emitter.state.spawnY.clear();
        emitter.state.spawnZ.clear();
        emitter.state.spawnOrientation.clear();
        emitter.state.id.clear();
        emitter.state.seed.clear();
        emitter.state.liveBounds = Math::Aabb{};
        emitter.state.hasLiveBounds = false;
    }
}

void VfxInstance::Tick(const float dt,
                             const VfxOwner& owner,
                             const float externalSpawnScale,
                             const std::span<const VfxColliderVolume> sceneColliders,
                             const SubstepHook& beforeSubstep) {
    if (!m_initialized || m_killed || !std::isfinite(dt) ||
        !Math::IsFinite(owner.position) || !Math::IsFinite(owner.velocity)) {
        return;
    }
    VfxOwner safeOwner = owner;
    Math::Quaternion normalizedRotation;
    if (!Math::TryNormalize(owner.rotation, normalizedRotation)) {
        return;
    }
    safeOwner.rotation = normalizedRotation;
    AssignFluidFieldBudget(safeOwner.qualityLevel == 0U ? 0U : safeOwner.fluidFieldBudget);
    const float safeExternalSpawnScale =
        std::isfinite(externalSpawnScale) ? std::max(0.0F, externalSpawnScale) : 0.0F;
    const bool ownsProfileFrame = m_profilingEnabled && !m_profileFrameActive;
    if (ownsProfileFrame) {
        BeginProfilingFrame();
    }
    if (!m_profilingEnabled) {
        m_profileSamples.clear();
        m_lastTickCpuMs = 0.0F;
    }
    const float clampedDt = std::clamp(dt, 0.0F, kMaxFrameDt);
    if (clampedDt <= 0.0F) {
        if (ownsProfileFrame) {
            EndProfilingFrame();
        }
        return;
    }

    std::uint32_t substeps = 1U;
    if (clampedDt > kMaxSubStepDt + 1e-6F) {
        substeps = static_cast<std::uint32_t>(std::ceil(clampedDt * 30.0F));
        while (clampedDt / static_cast<float>(substeps) > kMaxSubStepDt + 1e-6F) {
            ++substeps;
        }
    }

    const float subDt = clampedDt / static_cast<float>(substeps);
    const Math::Vector3 frameStartPos = m_lastOwnerPos;

    for (std::uint32_t step = 0U; step < substeps; ++step) {
        const float startFrac = static_cast<float>(step) / static_cast<float>(substeps);
        const float endFrac = static_cast<float>(step + 1U) / static_cast<float>(substeps);
        VfxOwner stepOwner = safeOwner;
        stepOwner.position = LerpVec3(frameStartPos, safeOwner.position, endFrac);
        const Math::Vector3 prevStepPos = LerpVec3(frameStartPos, safeOwner.position, startFrac);
        if (beforeSubstep) beforeSubstep(*this,subDt,stepOwner,safeExternalSpawnScale);
        StepSingleSubstep(subDt, prevStepPos, stepOwner, safeExternalSpawnScale, sceneColliders);
    }
    m_lastOwnerPos = safeOwner.position;
    if (m_profilingEnabled) {
        m_lastTickCpuMs = static_cast<float>(
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - m_profileTickStart).count());
    }
    if (ownsProfileFrame) {
        EndProfilingFrame();
    }
}

bool VfxInstance::SetParameterFloat(const std::string_view name, const float value) noexcept {
    if (!std::isfinite(value)) {
        return false;
    }
    const auto it = m_parameterIndices.find(std::string(name));
    if (it == m_parameterIndices.end() ||
        m_parameters[it->second].type != Asset::ParticleUserParameterType::Float) {
        return false;
    }
    m_parameters[it->second].vector.x = value;
    return true;
}

bool VfxInstance::SetParameterVector(const std::string_view name,
                                           const Math::Vector3& value) noexcept {
    if (!Math::IsFinite(value)) {
        return false;
    }
    const auto it = m_parameterIndices.find(std::string(name));
    if (it == m_parameterIndices.end() ||
        m_parameters[it->second].type != Asset::ParticleUserParameterType::Vector) {
        return false;
    }
    m_parameters[it->second].vector = value;
    return true;
}

bool VfxInstance::SetParameterColor(const std::string_view name,
                                          const Math::Color& color,
                                          const float alpha) noexcept {
    if (!std::isfinite(color.r) || !std::isfinite(color.g) || !std::isfinite(color.b) ||
        !std::isfinite(alpha)) {
        return false;
    }
    const auto it = m_parameterIndices.find(std::string(name));
    if (it == m_parameterIndices.end() ||
        m_parameters[it->second].type != Asset::ParticleUserParameterType::Color) {
        return false;
    }
    m_parameters[it->second].vector = Math::Vector3{color.r, color.g, color.b};
    m_parameters[it->second].alpha = alpha;
    return true;
}

bool VfxInstance::SetParameterBool(const std::string_view name, const bool value) noexcept {
    const auto it = m_parameterIndices.find(std::string(name));
    if (it == m_parameterIndices.end() ||
        m_parameters[it->second].type != Asset::ParticleUserParameterType::Bool) {
        return false;
    }
    m_parameters[it->second].vector.x = value ? 1.0F : 0.0F;
    return true;
}

bool VfxInstance::SetParameterInt(const std::string_view name, const std::int32_t value) noexcept {
    const auto it = m_parameterIndices.find(std::string(name));
    if (it == m_parameterIndices.end() ||
        m_parameters[it->second].type != Asset::ParticleUserParameterType::Int) {
        return false;
    }
    m_parameters[it->second].vector.x = static_cast<float>(value);
    return true;
}

void VfxInstance::ApplyParameterValues(const std::span<const Asset::ParticleUserParameter> values) noexcept {
    for(const auto& value:values) {
        if(!Math::IsFinite(value.value) || !std::isfinite(value.alpha))continue;
        const auto it=m_parameterIndices.find(value.name);
        if(it==m_parameterIndices.end() || m_parameters[it->second].type!=value.type)continue;
        m_parameters[it->second]=ConvertParameter(value);
    }
}

void VfxInstance::ClearParameterOverrides() noexcept {
    m_parameters = m_defaultParameters;
}

void VfxInstance::SetProfilingEnabled(const bool enabled) noexcept {
    m_profilingEnabled = enabled;
    if (!enabled) {
        m_profileFrameActive = false;
        m_profileSamples.clear();
        m_lastTickCpuMs = 0.0F;
    }
}

void VfxInstance::BeginProfilingFrame() noexcept {
    if (!m_profilingEnabled) {
        return;
    }
    m_profileSamples.clear();
    m_lastTickCpuMs = 0.0F;
    m_profileTickStart = std::chrono::steady_clock::now();
    m_profileFrameActive = true;
}

void VfxInstance::EndProfilingFrame() noexcept {
    if (!m_profilingEnabled || !m_profileFrameActive) {
        return;
    }
    m_lastTickCpuMs = static_cast<float>(
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - m_profileTickStart).count());
    m_profileFrameActive = false;
}

bool VfxInstance::IsAlive() const noexcept {
    if (!m_initialized || m_killed) {
        return false;
    }
    for (const EmitterRuntime& emitter : m_emitters) {
        if (!emitter.program.enabled) {
            continue;
        }
        const std::size_t emitterIndex = static_cast<std::size_t>(&emitter - m_emitters.data());
        const VfxEmitterOwnership* const ownership = m_simulationOwnership.TryGet(emitterIndex);
        if (ownership != nullptr && ownership->CanSimulateGpu()) {
            // CPU liveCount is stale after GPU ownership. A stopped emitter remains alive until
            // a synchronized backend counter readback explicitly reports zero particles.
            if (emitter.state.liveCount > 0U || !emitter.state.completed) {
                return true;
            }
            continue;
        }
        if (emitter.state.liveCount > 0U) {
            return true;
        }
        if (!m_stopped && !emitter.state.completed) {
            return true;
        }
    }
    return false;
}

std::size_t VfxInstance::GetLiveCount() const noexcept {
    std::size_t total = 0U;
    for (const EmitterRuntime& emitter : m_emitters) {
        total += emitter.state.liveCount;
    }
    return total;
}

std::size_t VfxInstance::GetBudgetParticleCount() const noexcept {
    std::size_t total=0U;
    for (std::size_t i=0;i<m_emitters.size();++i) {
        const auto* ownership=m_simulationOwnership.TryGet(i);
        total+=ownership!=nullptr && ownership->CanSimulateGpu()
             ? m_emitters[i].gpuReservedCapacity : m_emitters[i].state.liveCount;
    }
    return total;
}

std::size_t VfxInstance::GetGpuReservedSlots() const noexcept {
    std::size_t total=0U;
    for(std::size_t i=0;i<m_emitters.size();++i){
        const auto* owner=m_simulationOwnership.TryGet(i);
        if(owner&&owner->CanSimulateGpu())total+=m_emitters[i].gpuReservedCapacity;
    }
    return total;
}
std::size_t VfxInstance::GetBudgetHeadroom() const noexcept {
    const auto used=GetBudgetParticleCount();
    return used<m_budgetLimit?m_budgetLimit-used:0U;
}
bool VfxInstance::CanReserveGpuCapacity(std::size_t i,std::size_t capacity) const noexcept {
    const auto* owner=m_simulationOwnership.TryGet(i);
    if(!owner||!owner->CanSimulateCpu()||i>=m_emitters.size())return false;
    const auto other=GetBudgetParticleCount()-m_emitters[i].state.liveCount;
    return other<=m_budgetLimit&&capacity<=m_budgetLimit-other;
}

std::string_view VfxInstance::GetEmitterBackendStatus(std::size_t i) const noexcept {
    return i<m_emitters.size() ? std::string_view(m_emitters[i].backendStatus) : std::string_view{};
}
bool VfxInstance::NeedsEmitterBackendSelection(std::size_t i) const noexcept {
    return i<m_emitters.size() && m_emitters[i].backendSelectionPending;
}
void VfxInstance::SetEmitterBackendStatus(std::size_t i,std::string status) {
    if (i>=m_emitters.size()) return;
    m_emitters[i].backendSelectionPending=false;
    m_emitters[i].backendStatus=std::move(status);
}
void VfxInstance::FailGpuEmitter(std::size_t i,std::string status) {
    if (i>=m_emitters.size()) return;
    const auto* ownership=m_simulationOwnership.TryGet(i);
    if (!ownership || !ownership->CanSimulateGpu()) return;
    m_emitters[i].state.liveCount=0U;
    m_emitters[i].gpuReservedCapacity=0U;
    m_emitters[i].gpuFluidCells=0U;
    m_emitters[i].state.completed=true;
    (void)m_simulationOwnership.MarkUnavailable(i);
    SetEmitterBackendStatus(i,std::move(status));
}

bool VfxInstance::QueueGpuSubEmits(std::size_t source,std::span<const VfxSubEmitEvent> events){
    const auto* ownership=m_simulationOwnership.TryGet(source);
    if(!ownership||!ownership->CanSimulateGpu()||events.size()>1024U||
       m_gpuSubEmitScratch.size()+events.size()>4096U)return false;
    for(const auto& ev:events){
        if(ev.targetEmitterIndex>=m_emitters.size()||ev.targetEmitterIndex==source||
           !ev.count||!Math::IsFinite(ev.worldPosition))return false;
        const auto* target=m_simulationOwnership.TryGet(ev.targetEmitterIndex);
        if(!target||!target->CanSimulateCpu())return false;
    }
    m_gpuSubEmitScratch.insert(m_gpuSubEmitScratch.end(),events.begin(),events.end());return true;
}

bool VfxInstance::UpdateGpuEmitterLiveCount(const std::size_t emitterIndex,
                                            const std::uint32_t liveCount,
                                            const bool spawningComplete) noexcept {
    if (emitterIndex >= m_emitters.size()) {
        return false;
    }
    const VfxEmitterOwnership* const ownership = m_simulationOwnership.TryGet(emitterIndex);
    if (ownership == nullptr || !ownership->CanSimulateGpu() ||
        liveCount > m_emitters[emitterIndex].program.maxParticles) {
        return false;
    }
    EmitterRuntime& emitter = m_emitters[emitterIndex];
    emitter.state.liveCount = liveCount;
    emitter.state.completed = spawningComplete && liveCount == 0U;
    return true;
}

std::size_t VfxInstance::GetFluidEmitterCount() const noexcept {
    return static_cast<std::size_t>(std::count_if(m_emitters.begin(),m_emitters.end(),[](const auto& e){return e.program.enabled && e.hasFluidFlow && !e.state.completed;}));
}
std::size_t VfxInstance::GetFluidCellCount() const noexcept {
    std::size_t count=0; for(const auto& e:m_emitters) count+=e.fluidFlow.CellCount()+e.gpuFluidCells; return count;
}
void VfxInstance::AssignFluidFieldBudget(std::size_t budget) noexcept {
    budget=std::min<std::size_t>(budget,8U);
    for(auto& emitter:m_emitters) emitter.fluidGridAllowed=false;
    // Do not reserve shared fields for dormant emitters while live gas needs them.
    for(bool live : {true,false}) {
        for(auto& emitter:m_emitters) {
            if(budget == 0U) break;
            if(emitter.program.enabled && emitter.hasFluidFlow && !emitter.state.completed &&
               (emitter.state.liveCount>0U)==live) {emitter.fluidGridAllowed=true;--budget;}
        }
    }
    for(auto& emitter:m_emitters) if(!emitter.fluidGridAllowed){
        if(emitter.fluidFlow.CellCount()>0U)emitter.fluidFlow.Reset();
        emitter.gpuFluidCells=0U;
    }
}

bool VfxInstance::IsFluidFieldAllowed(std::size_t i) const noexcept {
    return i<m_emitters.size()&&m_emitters[i].fluidGridAllowed;
}
void VfxInstance::SetGpuFluidCells(std::size_t i,std::size_t cells) noexcept {
    if(i<m_emitters.size())m_emitters[i].gpuFluidCells=cells;
}
const ParticleProgram& VfxInstance::GetProgram(const std::size_t emitterIndex) const {
    if (emitterIndex >= m_emitters.size()) {
        throw std::out_of_range("VfxInstance emitter index out of range");
    }
    return m_emitters[emitterIndex].program;
}

const VfxEmitterState& VfxInstance::GetEmitterState(const std::size_t emitterIndex) const {
    if (emitterIndex >= m_emitters.size()) {
        throw std::out_of_range("VfxInstance emitter index out of range");
    }
    return m_emitters[emitterIndex].state;
}

Math::Aabb VfxInstance::GetLiveBounds() const noexcept {
    bool initialized = false;
    Math::Aabb combined{};
    for (const EmitterRuntime& emitter : m_emitters) {
        if (!emitter.state.hasLiveBounds) {
            continue;
        }
        combined = initialized ? combined.Union(emitter.state.liveBounds) : emitter.state.liveBounds;
        initialized = true;
    }
    return combined;
}

void VfxInstance::StepSingleSubstep(const float dt,
                                          const Math::Vector3& prevOwnerPos,
                                          const VfxOwner& owner,
                                          const float externalSpawnScale,
                                          const std::span<const VfxColliderVolume> sceneColliders) {
    m_subEmitScratch.clear();
    std::vector<VfxSubEmitEvent>& subEmits = m_subEmitScratch;
    for (std::size_t idx = 0U; idx < m_emitters.size(); ++idx) {
        const VfxEmitterOwnership* const ownership = m_simulationOwnership.TryGet(idx);
        if (ownership == nullptr || !ownership->CanSimulateCpu()) {
            continue;
        }
        if (m_profilingEnabled) {
            const auto begin = std::chrono::steady_clock::now();
            StepEmitter(idx, m_emitters[idx], dt, prevOwnerPos, owner, externalSpawnScale,
                        sceneColliders, subEmits);
            const auto end = std::chrono::steady_clock::now();
            const float startMs = static_cast<float>(
                std::chrono::duration<double, std::milli>(begin - m_profileTickStart).count());
            const float durationMs = static_cast<float>(
                std::chrono::duration<double, std::milli>(end - begin).count());
            if (m_emitters[idx].program.enabled) {
                m_profileSamples.push_back(VfxEmitterProfileSample{idx, startMs, durationMs});
            }
        } else {
            StepEmitter(idx, m_emitters[idx], dt, prevOwnerPos, owner, externalSpawnScale,
                        sceneColliders, subEmits);
        }
    }
    subEmits.insert(subEmits.end(),m_gpuSubEmitScratch.begin(),m_gpuSubEmitScratch.end());
    m_gpuSubEmitScratch.clear();
    const Math::Quaternion invOwnerRot = Math::Conjugate(owner.rotation);
    for (const VfxSubEmitEvent& ev : subEmits) {
        if (ev.targetEmitterIndex >= m_emitters.size() || ev.count == 0U) {
            continue;
        }
        EmitterRuntime& target = m_emitters[ev.targetEmitterIndex];
        const VfxEmitterOwnership* const targetOwnership =
            m_simulationOwnership.TryGet(ev.targetEmitterIndex);
        if (!target.program.enabled || targetOwnership == nullptr ||
            !targetOwnership->CanSimulateCpu()) {
            continue;
        }
        const std::uint8_t quality = std::min<std::uint8_t>(owner.qualityLevel, 2U);
        const Asset::ParticleScalability& tier = m_scalability[quality];
        std::uint32_t maxCapacity = target.program.maxParticles;
        if (tier.maxParticlesCap > 0U) {
            maxCapacity = std::min(maxCapacity, tier.maxParticlesCap);
        }
        maxCapacity = CollisionSpawnCapacity(target.program, quality, maxCapacity);
        const Math::Vector3 spawnOrigin =
            target.program.space == Asset::ParticleSimSpace::Local
                ? Math::RotateVector(invOwnerRot, ev.worldPosition - owner.position)
                : ev.worldPosition;
        const std::size_t room = target.state.liveCount < maxCapacity
                                     ? (maxCapacity - target.state.liveCount)
                                     : 0U;
        const std::size_t requested=std::min<std::size_t>(ev.count,room);
        const std::size_t toSpawn=std::min(requested,GetBudgetHeadroom());
        m_budgetDeniedBirths+=requested-toSpawn;
        for (std::size_t s = 0U; s < toSpawn; ++s) {
            PushSpawnedParticle(ev.targetEmitterIndex, target.program, target.state,
                                m_instanceSeed, spawnOrigin, owner, m_parameters);
        }
        if (toSpawn > 0U) {
            target.state.completed = false;
            UpdateLiveBounds(target.program, target.state, owner);
        }
    }
}

void VfxInstance::StepEmitter(const std::size_t emitterIndex,
                                    EmitterRuntime& runtime,
                                    const float dt,
                                    const Math::Vector3& prevOwnerPos,
                                    const VfxOwner& owner,
                                    const float externalSpawnScale,
                                    const std::span<const VfxColliderVolume> sceneColliders,
                                    std::vector<VfxSubEmitEvent>& outSubEmits) {
    const ParticleProgram& program = runtime.program;
    VfxEmitterState& state = runtime.state;
    if (!program.enabled) {
        return;
    }

    const Math::Vector3 prevPos = state.hasLastOwnerPos ? prevOwnerPos : owner.position;
    state.lastOwnerPos = owner.position;
    state.hasLastOwnerPos = true;

    const std::uint8_t quality = std::min<std::uint8_t>(owner.qualityLevel, 2U);
    const Asset::ParticleScalability& tier = m_scalability[quality];
    const float effectiveSpawnScale = std::max(0.0F, tier.spawnScale) * std::max(0.0F, externalSpawnScale);
    std::uint32_t maxCapacity = program.maxParticles;
    if (tier.maxParticlesCap > 0U) {
        maxCapacity = std::min(maxCapacity, tier.maxParticlesCap);
    }

    maxCapacity = CollisionSpawnCapacity(program, quality, maxCapacity);

    // ---- 1. Age & 2. Emitter Update ----
    std::uint64_t regularSpawnCount = 0ULL;
    std::uint64_t distanceSpawnCount = 0ULL;

    m_activeAgeSlicesScratch.clear();
    std::vector<AgeSlice>& activeSlices = m_activeAgeSlicesScratch;

    const float safeDuration = std::max(1e-4F, m_duration);
    if (!m_stopped) {
        if (m_looping) {
            float remaining = dt;
            float cursor = state.emitterAge;
            while (remaining > 1e-7F) {
                const float roomInLoop = safeDuration - cursor;
                const float advance = std::min(remaining, roomInLoop);
                if (advance > 0.0F) {
                    activeSlices.push_back(AgeSlice{cursor, cursor + advance});
                }
                remaining -= advance;
                cursor += advance;
                if (cursor >= safeDuration - 1e-7F) {
                    cursor = 0.0F;
                }
            }
            state.emitterAge = cursor;
        } else {
            const float prevAge = state.emitterAge;
            const float nextAge = prevAge + dt;
            if (prevAge < safeDuration) {
                const float clampedEnd = std::min(nextAge, safeDuration);
                if (clampedEnd > prevAge) {
                    activeSlices.push_back(AgeSlice{prevAge, clampedEnd});
                }
            }
            state.emitterAge = nextAge;
        }

        if (!activeSlices.empty()) {
            const float ownerStepDist = Math::Length(owner.position - prevPos);
            for (std::size_t opIdx = 0U; opIdx < program.emitterUpdateOps.size(); ++opIdx) {
                const VfxEmitterUpdateOp& op = program.emitterUpdateOps[opIdx];
                switch (op.type) {
                    case Asset::ParticleModuleType::SpawnRate: {
                        for (const AgeSlice& slice : activeSlices) {
                            const float midNormAge =
                                std::clamp((0.5F * (slice.start + slice.end)) / safeDuration, 0.0F, 1.0F);
                            const float rate = std::max(
                                0.0F, EvaluateCompiledFloatInput(op.rate, midNormAge, nullptr,
                                                                    program.curveTables, m_parameters));
                            const float sliceDt = slice.end - slice.start;
                            state.spawnCarry[opIdx] += static_cast<double>(rate) * static_cast<double>(sliceDt) *
                                                       static_cast<double>(effectiveSpawnScale);
                            const std::uint32_t whole = static_cast<std::uint32_t>(std::floor(state.spawnCarry[opIdx]));
                            state.spawnCarry[opIdx] -= static_cast<double>(whole);
                            regularSpawnCount += whole;
                        }
                        break;
                    }
                    case Asset::ParticleModuleType::SpawnBurst: {
                        for (const AgeSlice& slice : activeSlices) {
                            const float startNormAge = std::clamp(slice.start / safeDuration, 0.0F, 1.0F);
                            regularSpawnCount += EvaluateBurstCrossings(
                                op, program, m_parameters, slice.start, slice.end, startNormAge, effectiveSpawnScale);
                        }
                        break;
                    }
                    case Asset::ParticleModuleType::SpawnPerDistance: {
                        const float normAge = std::clamp(state.emitterAge / safeDuration, 0.0F, 1.0F);
                        const float perUnit = std::max(
                            0.0F, EvaluateCompiledFloatInput(op.perUnit, normAge, nullptr,
                                                                program.curveTables, m_parameters));
                        state.spawnCarry[opIdx] += static_cast<double>(perUnit) *
                                                   static_cast<double>(ownerStepDist) *
                                                   static_cast<double>(effectiveSpawnScale);
                        const std::uint32_t whole = static_cast<std::uint32_t>(std::floor(state.spawnCarry[opIdx]));
                        state.spawnCarry[opIdx] -= static_cast<double>(whole);
                        distanceSpawnCount += whole;
                        break;
                    }
                    default:
                        break;
                }
            }
        }
    } else {
        state.emitterAge += dt;
    }

    // ---- 3. Pre-spawn Kill (expired / zero-lifetime safety pass) ----
    RunKillPass(program, state, owner, m_parameters,
                 runtime.killBoundsOps, runtime.deathEventOps, outSubEmits);

    // ---- 4. Particle Spawn (clamped to emitter capacity) ----
    const std::size_t emitterHeadroom =
        state.liveCount < maxCapacity ? static_cast<std::size_t>(maxCapacity) - state.liveCount : 0U;
    const std::size_t headroom=std::min(emitterHeadroom,GetBudgetHeadroom());
    m_budgetDeniedBirths+=std::min<std::uint64_t>(distanceSpawnCount+regularSpawnCount,emitterHeadroom)-
                         std::min<std::uint64_t>(distanceSpawnCount+regularSpawnCount,headroom);
    const std::uint32_t actualDistanceSpawn = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(distanceSpawnCount, static_cast<std::uint64_t>(headroom)));
    const std::size_t remainingHeadroom = headroom - actualDistanceSpawn;
    const std::uint32_t actualRegularSpawn = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(regularSpawnCount, static_cast<std::uint64_t>(remainingHeadroom)));

    if (actualDistanceSpawn > 0U) {
        for (std::uint32_t i = 0U; i < actualDistanceSpawn; ++i) {
            const float t = (static_cast<float>(i) + 0.5F) / static_cast<float>(actualDistanceSpawn);
            const Math::Vector3 origin =
                program.space == Asset::ParticleSimSpace::World ? LerpVec3(prevPos, owner.position, t)
                                                                   : Math::Vector3{};
            PushSpawnedParticle(emitterIndex, program, state, m_instanceSeed, origin, owner, m_parameters);
        }
    }

    if (actualRegularSpawn > 0U) {
        const Math::Vector3 origin =
            program.space == Asset::ParticleSimSpace::World ? owner.position : Math::Vector3{};
        for (std::uint32_t i = 0U; i < actualRegularSpawn; ++i) {
            PushSpawnedParticle(emitterIndex, program, state, m_instanceSeed, origin, owner, m_parameters);
        }
    }

    // ---- 5. Particle Update & Integration ----
    const std::size_t count = state.liveCount;
    if (count > 0U) {
        const VfxAttributeMask mask = program.attributeMask;
        const bool hasPos = HasVfxAttribute(mask, VfxAttributeBit::Position);
        const bool hasVel = HasVfxAttribute(mask, VfxAttributeBit::Velocity);
        const bool hasColor = HasVfxAttribute(mask, VfxAttributeBit::Color);
        const bool hasSpawnColor = HasVfxAttribute(mask, VfxAttributeBit::SpawnColor);
        const bool hasSize = HasVfxAttribute(mask, VfxAttributeBit::Size);
        const bool hasSpawnSize = HasVfxAttribute(mask, VfxAttributeBit::SpawnSize);
        const bool hasRot = HasVfxAttribute(mask, VfxAttributeBit::Rotation);
        const bool hasSpin = HasVfxAttribute(mask, VfxAttributeBit::Spin);
        const bool hasFrame = HasVfxAttribute(mask, VfxAttributeBit::Frame);
        const bool hasPrev = HasVfxAttribute(mask, VfxAttributeBit::PrevPosition);

        state.normalizedAge.resize(count);
        for (std::size_t i = 0U; i < count; ++i) {
            state.normalizedAge[i] =
                state.lifetime[i] > 1e-6F ? std::clamp(state.age[i] / state.lifetime[i], 0.0F, 1.0F) : 1.0F;
        }

        if (hasPos && hasPrev) {
            std::copy(state.posX.begin(), state.posX.end(), state.prevX.begin());
            std::copy(state.posY.begin(), state.posY.end(), state.prevY.begin());
            std::copy(state.posZ.begin(), state.posZ.end(), state.prevZ.begin());
        }

        if (hasVel) {
            state.accX.assign(count, 0.0F);
            state.accY.assign(count, 0.0F);
            state.accZ.assign(count, 0.0F);
        }

        const std::uint32_t stepIdx = state.stepCounter++;
        bool wroteSizeThisStep = false;
        if (runtime.tracksCollisionEvents) {
            state.collidedThisStep.assign(count, 0U);
        } else {
            // Most effects do not use collision events; keep this scratch lane unallocated.
            state.collidedThisStep.clear();
        }

        for (const VfxParticleUpdateOp& op : program.particleUpdateOps) {
            switch (op.type) {
                case Asset::ParticleModuleType::Gravity: {
                    if (!hasVel) {
                        break;
                    }
                    if (op.vecA.kind == Asset::ParticleValueKind::RandomRange) {
                        for (std::size_t i = 0U; i < count; ++i) {
                            Math::Random rng(HashVfxSeed(state.seed[i], stepIdx ^ op.moduleId),
                                                static_cast<std::uint64_t>(emitterIndex));
                            const Math::Vector3 accel = EvaluateCompiledVectorInput(op.vecA, &rng, m_parameters);
                            state.accX[i] += accel.x;
                            state.accY[i] += accel.y;
                            state.accZ[i] += accel.z;
                        }
                    } else {
                        const Math::Vector3 accel = EvaluateCompiledVectorInput(op.vecA, nullptr, m_parameters);
                        for (std::size_t i = 0U; i < count; ++i) {
                            state.accX[i] += accel.x;
                            state.accY[i] += accel.y;
                            state.accZ[i] += accel.z;
                        }
                    }
                    break;
                }
                case Asset::ParticleModuleType::Drag: {
                    if (!hasVel) {
                        break;
                    }
                    for (std::size_t i = 0U; i < count; ++i) {
                        Math::Random rng(HashVfxSeed(state.seed[i], stepIdx ^ op.moduleId),
                                            static_cast<std::uint64_t>(emitterIndex));
                        const float c = EvaluateCompiledFloatInput(
                            op.floatA, state.normalizedAge[i], &rng, program.curveTables, m_parameters);
                        state.accX[i] -= state.velX[i] * c;
                        state.accY[i] -= state.velY[i] * c;
                        state.accZ[i] -= state.velZ[i] * c;
                    }
                    break;
                }
                case Asset::ParticleModuleType::AddVelocity: {
                    if (!hasVel) {
                        break;
                    }
                    if (op.vecA.kind == Asset::ParticleValueKind::RandomRange) {
                        for (std::size_t i = 0U; i < count; ++i) {
                            Math::Random rng(HashVfxSeed(state.seed[i], stepIdx ^ op.moduleId),
                                                static_cast<std::uint64_t>(emitterIndex));
                            const Math::Vector3 push = EvaluateCompiledVectorInput(op.vecA, &rng, m_parameters);
                            state.velX[i] += push.x * dt;
                            state.velY[i] += push.y * dt;
                            state.velZ[i] += push.z * dt;
                        }
                    } else {
                        const Math::Vector3 push = EvaluateCompiledVectorInput(op.vecA, nullptr, m_parameters);
                        for (std::size_t i = 0U; i < count; ++i) {
                            state.velX[i] += push.x * dt;
                            state.velY[i] += push.y * dt;
                            state.velZ[i] += push.z * dt;
                        }
                    }
                    break;
                }
                case Asset::ParticleModuleType::FluidFlow: {
                    if (!hasVel || !hasPos) break;
                    const float t=std::clamp(state.emitterAge/std::max(1e-4F,m_duration),0.0F,1.0F);
                    Math::Random rng(HashVfxSeed(EffectiveSeed(program,m_instanceSeed),stepIdx ^ op.moduleId),
                                     static_cast<std::uint64_t>(emitterIndex));
                    const auto eval=[&](const VfxCompiledFloatInput& input){return EvaluateCompiledFloatInput(input,t,&rng,program.curveTables,m_parameters);};
                    const float coupling=std::clamp(eval(op.floatA),0.0F,20.0F);
                    VfxFluidControls controls;
                    controls.wind=BoundedVector(EvaluateCompiledVectorInput(op.vecA,&rng,m_parameters),20.0F);
                    controls.buoyancy=std::clamp(eval(op.floatB),-10.0F,10.0F);
                    controls.turbulence=std::clamp(eval(op.floatC),0.0F,8.0F);
                    controls.wakeStrength=std::clamp(eval(op.floatD),0.0F,20.0F);
                    const bool local=program.space==Asset::ParticleSimSpace::Local;
                    const auto inverseRotation=Math::Conjugate(owner.rotation);
                    const auto worldPos=[&](std::size_t i){const Math::Vector3 p{state.posX[i],state.posY[i],state.posZ[i]};return local?owner.position+Math::RotateVector(owner.rotation,p):p;};
                    const auto worldVel=[&](std::size_t i){const Math::Vector3 v{state.velX[i],state.velY[i],state.velZ[i]};return local?Math::RotateVector(owner.rotation,v):v;};
                    if(runtime.fluidGridAllowed && quality>0U) {
                        std::array<VfxFluidSource,256U> sources{};
                        const std::size_t samples=std::min(count,sources.size());
                        for(std::size_t j=0;j<samples;++j) {
                            const auto i=j*count/samples;
                            sources[j]={worldPos(i),worldVel(i),1.0F-state.normalizedAge[i]};
                        }
                        const auto worldBounds=m_fixedBounds.Transform(Math::Matrix4x4::ComposeTrs(owner.position,owner.rotation,{1.0F,1.0F,1.0F}));
                        runtime.fluidFlow.Step(dt,worldBounds,quality,controls,std::span<const VfxFluidSource>{sources.data(),samples},sceneColliders);
                    }
                    for(std::size_t i=0;i<count;++i) {
                        const auto pos=worldPos(i),vel=worldVel(i);
                        const float heat=1.0F-state.normalizedAge[i];
                        const auto ambient=controls.wind+Math::Vector3{0.0F,controls.buoyancy*heat,0.0F};
                        Math::Vector3 acceleration{};
                        if(runtime.fluidFlow.CellCount()>0) {
                            acceleration=(runtime.fluidFlow.SampleVelocity(pos,ambient)-vel)*coupling;
                        } else {
                            acceleration=(ambient-vel)*coupling+CurlField(pos,1.0F,state.emitterAge,0U)*(controls.turbulence*coupling*0.25F);
                            for(const auto& col:sceneColliders) {
                                if(!IsVfxColliderMoving(col)) continue;
                                const float distance=ColliderSurfaceDistance(col,pos);
                                if(distance<1.0F) acceleration+=(VfxColliderSurfaceVelocity(col,pos)-vel)*((1.0F-distance)*(1.0F-distance)*controls.wakeStrength*coupling*0.25F);
                            }
                        }
                        acceleration=BoundedVector(acceleration,80.0F);
                        if(local) acceleration=Math::RotateVector(inverseRotation,acceleration);
                        state.accX[i]+=acceleration.x;state.accY[i]+=acceleration.y;state.accZ[i]+=acceleration.z;
                    }
                    break;
                }
                case Asset::ParticleModuleType::CurlNoise:
                case Asset::ParticleModuleType::Wind:
                case Asset::ParticleModuleType::Vortex:
                case Asset::ParticleModuleType::PointAttractor:
                case Asset::ParticleModuleType::ObjectWake: {
                    if (!hasVel || !hasPos) break;
                    if (op.type == Asset::ParticleModuleType::ObjectWake && sceneColliders.empty()) break;
                    const bool local = program.space == Asset::ParticleSimSpace::Local;
                    const auto inverseRotation = Math::Conjugate(owner.rotation);
                    for (std::size_t i = 0; i < count; ++i) {
                        Math::Random rng(HashVfxSeed(state.seed[i], stepIdx ^ op.moduleId),
                                         static_cast<std::uint64_t>(emitterIndex));
                        const float age = state.normalizedAge[i];
                        const Math::Vector3 pos{state.posX[i], state.posY[i], state.posZ[i]};
                        const Math::Vector3 vel{state.velX[i], state.velY[i], state.velZ[i]};
                        const auto f = [&](const VfxCompiledFloatInput& in) {
                            return EvaluateCompiledFloatInput(in, age, &rng, program.curveTables, m_parameters);
                        };
                        const auto v = [&](const VfxCompiledVectorInput& in) {
                            return EvaluateCompiledVectorInput(in, &rng, m_parameters);
                        };
                        Math::Vector3 acceleration{};
                        switch (op.type) {
                            case Asset::ParticleModuleType::CurlNoise: {
                                const float strength = f(op.floatA);
                                const float freq = f(op.floatB);
                                const float speed = f(op.floatC);
                                acceleration = CurlField(pos, freq, state.emitterAge * speed, owner.qualityLevel) * strength;
                                break;
                            }
                            case Asset::ParticleModuleType::Wind: {
                                const auto wind = v(op.vecA);
                                const float turbulence = f(op.floatA);
                                acceleration = wind - vel + CurlField(pos, 1.0F, state.emitterAge, owner.qualityLevel) * turbulence;
                                break;
                            }
                            case Asset::ParticleModuleType::Vortex: {
                                auto axis = v(op.vecA);
                                if (Math::LengthSquared(axis) <= 1.0e-8F) break;
                                axis = Math::Normalize(axis);
                                auto center = v(op.vecB);
                                if (!local) {
                                    axis = Math::RotateVector(owner.rotation, axis);
                                    center = owner.position + Math::RotateVector(owner.rotation, center);
                                }
                                const auto offset = pos - center;
                                const auto radial = offset - axis * Math::Dot(offset, axis);
                                const float r2 = Math::LengthSquared(radial);
                                if (r2 <= 1.0e-8F) break;
                                const float r = std::sqrt(r2);
                                const auto outward = radial * (1.0F / r);
                                const auto tangent = Math::Cross(axis, outward);
                                const float strength = std::clamp(f(op.floatA), -50.0F, 50.0F);
                                const float pull = std::clamp(f(op.floatB), 0.0F, 50.0F);
                                const float tangentialSpeed = Math::Dot(vel, tangent);
                                // Approach the authored swirl speed, with centripetal acceleration
                                // and mild radial damping so a ring does not simply fly apart.
                                acceleration = tangent * ((strength - tangentialSpeed) * 3.0F) -
                                    outward * (tangentialSpeed * tangentialSpeed / std::max(0.1F, r) +
                                               pull + Math::Dot(vel, outward) * 2.0F);
                                break;
                            }
                            case Asset::ParticleModuleType::PointAttractor: {
                                auto center = v(op.vecA);
                                if (!local) center = owner.position + Math::RotateVector(owner.rotation, center);
                                const float strength = f(op.floatA);
                                const float radius = std::max(0.0F, f(op.floatB));
                                const float kill = std::max(0.0F, f(op.floatC));
                                const auto delta = center - pos;
                                const float distance = std::sqrt(Math::LengthSquared(delta));
                                if (kill > 0.0F && distance <= kill) {
                                    state.age[i] = state.lifetime[i] + 1.0F;
                                } else if (distance > 1.0e-5F && radius > distance) {
                                    acceleration = delta * (strength * (1.0F - distance / radius) / distance);
                                }
                                break;
                            }
                            case Asset::ParticleModuleType::ObjectWake: {
                                const float radius = std::clamp(f(op.floatA), 0.0F, 20.0F);
                                const float strength = std::clamp(f(op.floatB), 0.0F, 20.0F);
                                const float cap = std::clamp(f(op.floatC), 0.0F, 100.0F);
                                if (radius <= 0.0F || strength <= 0.0F || cap <= 0.0F) break;
                                const auto worldPos = local ? owner.position + Math::RotateVector(owner.rotation, pos) : pos;
                                const auto worldVel = local ? Math::RotateVector(owner.rotation, vel) : vel;
                                Math::Vector3 wake{};
                                // Scene snapshot is already spatially bounded per effect. Only moving
                                // colliders produce airflow; stationary floors never add force.
                                for (const auto& col : sceneColliders) {
                                    if (!IsVfxColliderMoving(col)) continue;
                                    const float distance = ColliderSurfaceDistance(col, worldPos);
                                    if (!(distance < radius)) continue;
                                    const float weight = 1.0F - distance / radius;
                                    wake += (VfxColliderSurfaceVelocity(col,worldPos) - worldVel) * (weight * weight * strength);
                                }
                                wake = BoundedVector(wake, cap);
                                acceleration = local ? Math::RotateVector(inverseRotation, wake) : wake;
                                break;
                            }
                            default: break;
                        }
                        acceleration = BoundedVector(acceleration, 200.0F);
                        state.accX[i] += acceleration.x;
                        state.accY[i] += acceleration.y;
                        state.accZ[i] += acceleration.z;
                    }
                    break;
                }
                case Asset::ParticleModuleType::LimitSpeed: {
                    if (!hasVel) {
                        break;
                    }
                    for (std::size_t i = 0U; i < count; ++i) {
                        Math::Random rng(HashVfxSeed(state.seed[i], stepIdx ^ op.moduleId),
                                            static_cast<std::uint64_t>(emitterIndex));
                        const float maxSpeed = std::max(
                            0.0F, EvaluateCompiledFloatInput(op.floatA, state.normalizedAge[i], &rng,
                                                                program.curveTables, m_parameters));
                        const float damping = std::clamp(
                            EvaluateCompiledFloatInput(op.floatB, state.normalizedAge[i], &rng,
                                                          program.curveTables, m_parameters),
                            0.0F, 1.0F);
                        const float vx = state.velX[i];
                        const float vy = state.velY[i];
                        const float vz = state.velZ[i];
                        const float speedSq = vx * vx + vy * vy + vz * vz;
                        if (speedSq > maxSpeed * maxSpeed && speedSq > 1e-12F) {
                            const float speed = std::sqrt(speedSq);
                            const float targetRatio = maxSpeed / speed;
                            const float scale = Math::Lerp(1.0F, targetRatio, damping);
                            state.velX[i] = vx * scale;
                            state.velY[i] = vy * scale;
                            state.velZ[i] = vz * scale;
                        }
                    }
                    break;
                }
                case Asset::ParticleModuleType::ColorOverLife: {
                    if (!hasColor || !hasSpawnColor) {
                        break;
                    }
                    for (std::size_t i = 0U; i < count; ++i) {
                        const VfxLinearColorAlpha g = EvaluateCompiledColorInput(
                            op.colorA, state.normalizedAge[i], nullptr, program.gradientTables, m_parameters);
                        state.colR[i] = state.spawnColR[i] * g.color.r;
                        state.colG[i] = state.spawnColG[i] * g.color.g;
                        state.colB[i] = state.spawnColB[i] * g.color.b;
                        state.colA[i] = state.spawnColA[i] * g.alpha;
                    }
                    break;
                }
                case Asset::ParticleModuleType::SizeOverLife: {
                    if (!hasSize || !hasSpawnSize) {
                        break;
                    }
                    for (std::size_t i = 0U; i < count; ++i) {
                        const float scale = EvaluateCompiledFloatInput(
                            op.floatA, state.normalizedAge[i], nullptr, program.curveTables, m_parameters);
                        state.sizeX[i] = state.spawnSizeX[i] * scale;
                        state.sizeY[i] = state.spawnSizeY[i] * scale;
                    }
                    wroteSizeThisStep = true;
                    break;
                }
                case Asset::ParticleModuleType::RotationRate: {
                    if (!hasSpin) {
                        break;
                    }
                    for (std::size_t i = 0U; i < count; ++i) {
                        Math::Random rng(HashVfxSeed(state.seed[i], stepIdx ^ op.moduleId),
                                            static_cast<std::uint64_t>(emitterIndex));
                        state.spin[i] = EvaluateCompiledFloatInput(
                            op.floatA, state.normalizedAge[i], &rng, program.curveTables, m_parameters);
                    }
                    break;
                }
                case Asset::ParticleModuleType::SizeBySpeed: {
                    if (!hasSize || !hasSpawnSize || !hasVel) {
                        break;
                    }
                    for (std::size_t i = 0U; i < count; ++i) {
                        const float t = state.normalizedAge[i];
                        const float minS = EvaluateCompiledFloatInput(op.floatA, t, nullptr,
                                                                         program.curveTables, m_parameters);
                        const float maxS = EvaluateCompiledFloatInput(op.floatB, t, nullptr,
                                                                         program.curveTables, m_parameters);
                        const float minScale = EvaluateCompiledFloatInput(op.floatC, t, nullptr,
                                                                             program.curveTables, m_parameters);
                        const float maxScale = EvaluateCompiledFloatInput(op.floatD, t, nullptr,
                                                                             program.curveTables, m_parameters);
                        const float vx = state.velX[i];
                        const float vy = state.velY[i];
                        const float vz = state.velZ[i];
                        const float speed = std::sqrt(vx * vx + vy * vy + vz * vz);
                        const float u = (maxS > minS + 1e-6F) ? Math::SmoothStep(minS, maxS, speed)
                                                              : (speed >= maxS ? 1.0F : 0.0F);
                        const float factor = Math::Lerp(minScale, maxScale, u);
                        if (wroteSizeThisStep) {
                            state.sizeX[i] *= factor;
                            state.sizeY[i] *= factor;
                        } else {
                            state.sizeX[i] = state.spawnSizeX[i] * factor;
                            state.sizeY[i] = state.spawnSizeY[i] * factor;
                        }
                    }
                    wroteSizeThisStep = true;
                    break;
                }
                case Asset::ParticleModuleType::SpriteFlipbook: {
                    if (!hasFrame) {
                        break;
                    }
                    const std::int32_t totalFrames = std::max(1, op.intA * op.intB);
                    for (std::size_t i = 0U; i < count; ++i) {
                        if (op.intC == 1) {
                            const float fps = std::max(
                                0.0F, EvaluateCompiledFloatInput(op.floatA, state.normalizedAge[i], nullptr,
                                                                    program.curveTables, m_parameters));
                            const std::int32_t f = static_cast<std::int32_t>(std::floor(state.age[i] * fps));
                            state.frame[i] = static_cast<float>(f % totalFrames);
                        } else {
                            const std::int32_t f = static_cast<std::int32_t>(
                                std::floor(state.normalizedAge[i] * static_cast<float>(totalFrames)));
                            state.frame[i] = static_cast<float>(std::clamp(f, 0, totalFrames - 1));
                        }
                    }
                    break;
                }
                default:
                    break;
            }
        }

        const auto applyOrbit = [&]() {
        if (hasPos && state.spawnX.size() == count) {
            for (const auto& op : program.particleUpdateOps) {
                if (op.type != Asset::ParticleModuleType::Orbit) continue;
                for (std::size_t i = 0; i < count; ++i) {
                    Math::Random rng(HashVfxSeed(state.seed[i], op.moduleId), static_cast<std::uint64_t>(emitterIndex));
                    auto axis = EvaluateCompiledVectorInput(op.vecA, &rng, m_parameters);
                    if (Math::LengthSquared(axis) <= 1.0e-8F) continue;
                    axis = Math::Normalize(axis);
                    if (program.space == Asset::ParticleSimSpace::World) axis = Math::RotateVector(owner.rotation, axis);
                    const Math::Vector3 ref = std::abs(axis.y) < 0.9F ? Math::Vector3{0.0F,1.0F,0.0F} : Math::Vector3{1.0F,0.0F,0.0F};
                    const auto right = Math::Normalize(Math::Cross(ref, axis));
                    const auto up = Math::Cross(axis, right);
                    const float radius = std::clamp(EvaluateCompiledFloatInput(op.floatA, state.normalizedAge[i], &rng, program.curveTables, m_parameters), 0.0F, 100.0F);
                    const float speed = std::clamp(EvaluateCompiledFloatInput(op.floatB, state.normalizedAge[i], &rng, program.curveTables, m_parameters), -100.0F, 100.0F);
                    const float angle = std::remainder((state.age[i] + dt) * speed, 2.0F * Math::kPi);
                    if (!std::isfinite(angle)) continue;
                    // Zero displacement at spawn: circle center is offset by radius.
                    const auto displacement = (right * (std::cos(angle) - 1.0F) + up * std::sin(angle)) * radius;
                    state.posX[i] = state.spawnX[i] + displacement.x;
                    state.posY[i] = state.spawnY[i] + displacement.y;
                    state.posZ[i] = state.spawnZ[i] + displacement.z;
                    if (hasVel) {
                        const auto velocity = (right * -std::sin(angle) + up * std::cos(angle)) * (radius * speed);
                        state.velX[i] = velocity.x; state.velY[i] = velocity.y; state.velZ[i] = velocity.z;
                    }
                }
            }
        }
        };
        // Integrate velocities, positions, rotations and ages.
        if (hasVel) {
            for (std::size_t i = 0U; i < count; ++i) {
                state.velX[i] += state.accX[i] * dt;
                state.velY[i] += state.accY[i] * dt;
                state.velZ[i] += state.accZ[i] * dt;
            }
            if (hasPos) {
                for (std::size_t i = 0U; i < count; ++i) {
                    state.posX[i] += state.velX[i] * dt;
                    state.posY[i] += state.velY[i] * dt;
                    state.posZ[i] += state.velZ[i] * dt;
                }

                applyOrbit();
                // ---- Post-integration Collision Pass (CollisionPlane & real-time Collider3D CollisionPhysics) ----
                const bool hasSize = HasVfxAttribute(program.attributeMask, VfxAttributeBit::Size);
                for (const VfxParticleUpdateOp& op : program.particleUpdateOps) {
                    if (op.type != Asset::ParticleModuleType::CollisionPlane &&
                        op.type != Asset::ParticleModuleType::CollisionPhysics) {
                        continue;
                    }
                    if (op.type == Asset::ParticleModuleType::CollisionPhysics && sceneColliders.empty()) {
                        continue;
                    }

                    const bool killOnHit = op.intA != 0;
                    const bool isLocalSpace = program.space == Asset::ParticleSimSpace::Local;
                    const Math::Quaternion invOwnerRot = Math::Conjugate(owner.rotation);

                    if (op.type == Asset::ParticleModuleType::CollisionPlane) {
                        for (std::size_t i = 0U; i < count; ++i) {
                            const float normAge = state.normalizedAge[i];
                            const Math::Vector3 planePoint =
                                EvaluateCompiledVectorInput(op.vecA, nullptr, m_parameters);
                            Math::Vector3 planeNormal =
                                EvaluateCompiledVectorInput(op.vecB, nullptr, m_parameters);
                            const float nLenSq = Math::LengthSquared(planeNormal);
                            planeNormal = nLenSq > 1.0e-8F ? (planeNormal * (1.0F / std::sqrt(nLenSq)))
                                                           : Math::Vector3{0.0F, 1.0F, 0.0F};
                            const float bounce = std::clamp(
                                EvaluateCompiledFloatInput(op.floatA, normAge, nullptr, program.curveTables,
                                                              m_parameters),
                                0.0F, 1.0F);
                            const float friction = std::clamp(
                                EvaluateCompiledFloatInput(op.floatB, normAge, nullptr, program.curveTables,
                                                              m_parameters),
                                0.0F, 1.0F);
                            const float lifeLoss = std::max(
                                0.0F, EvaluateCompiledFloatInput(op.floatC, normAge, nullptr, program.curveTables,
                                                                    m_parameters));
                            const float radius = hasSize ? std::max(0.005F, state.sizeX[i] * 0.25F) : 0.01F;
                            Math::Vector3 pos{state.posX[i], state.posY[i], state.posZ[i]};
                            const float signedDist = Math::Dot(pos - planePoint, planeNormal) - radius;
                            if (signedDist < 0.0F) {
                                pos += planeNormal * (-signedDist);
                                state.posX[i] = pos.x;
                                state.posY[i] = pos.y;
                                state.posZ[i] = pos.z;
                                Math::Vector3 vel{state.velX[i], state.velY[i], state.velZ[i]};
                                const float vDotN = Math::Dot(vel, planeNormal);
                                if (vDotN < 0.0F) {
                                    const Math::Vector3 vNormal = planeNormal * vDotN;
                                    const Math::Vector3 vTangent = vel - vNormal;
                                    vel = vTangent * (1.0F - friction) - vNormal * bounce;
                                    state.velX[i] = vel.x;
                                    state.velY[i] = vel.y;
                                    state.velZ[i] = vel.z;
                                }
                                if (killOnHit) {
                                    state.age[i] = state.lifetime[i] + 1.0F;
                                } else if (lifeLoss > 0.0F) {
                                    state.age[i] += lifeLoss * state.lifetime[i];
                                }
                                if (state.collidedThisStep.size() == count) {
                                    state.collidedThisStep[i] = 1U;
                                }
                            }
                        }
                        continue;
                    }

                    // Real-time CollisionPhysics against active scene Collider3D volumes (Box, Sphere, Capsule).
                    // Spawn capacity, rather than skipping the tail, bounds collision work.
                    for (std::size_t i = 0U; i < count; ++i) {
                        const float normAge = state.normalizedAge[i];
                        const float bounce = std::clamp(
                            EvaluateCompiledFloatInput(op.floatA, normAge, nullptr, program.curveTables,
                                                          m_parameters),
                            0.0F, 1.0F);
                        const float friction = std::clamp(
                            EvaluateCompiledFloatInput(op.floatB, normAge, nullptr, program.curveTables,
                                                          m_parameters),
                            0.0F, 1.0F);
                        const float lifeLoss = std::max(
                            0.0F, EvaluateCompiledFloatInput(op.floatC, normAge, nullptr, program.curveTables,
                                                                m_parameters));
                        const float radiusScale = std::clamp(EvaluateCompiledFloatInput(op.floatD,normAge,nullptr,program.curveTables,m_parameters),0.05F,1.0F);
                        const float radius = hasSize ? std::max(0.005F, std::max(state.sizeX[i],state.sizeY[i]) * radiusScale) : 0.01F;

                        Math::Vector3 simPos{state.posX[i], state.posY[i], state.posZ[i]};
                        Math::Vector3 simVel{state.velX[i], state.velY[i], state.velZ[i]};
                        Math::Vector3 worldPos =
                            isLocalSpace ? (owner.position + Math::RotateVector(owner.rotation, simPos)) : simPos;
                        Math::Vector3 worldVel =
                            isLocalSpace ? Math::RotateVector(owner.rotation, simVel) : simVel;
                        const Math::Vector3 previousSimPos = hasPrev
                            ? Math::Vector3{state.prevX[i],state.prevY[i],state.prevZ[i]} : simPos-simVel*dt;
                        const Math::Vector3 worldStart = isLocalSpace
                            ? prevOwnerPos + Math::RotateVector(owner.rotation, previousSimPos) : previousSimPos;
                        auto respond = [&](const VfxColliderVolume& col,const Math::Vector3& hitNormal) {
                            const auto relativeVel=worldVel-col.velocity;
                            const float vDotN=Math::Dot(relativeVel,hitNormal);
                            if (vDotN<0.0F) {
                                const auto vNormal=hitNormal*vDotN;
                                worldVel=col.velocity+(relativeVel-vNormal)*(1.0F-friction)-vNormal*bounce;
                            }
                        };
                        bool collided = false;
                        const auto first=FindCollisionEntry(worldStart,worldPos,radius,dt,sceneColliders);
                        if (first.collider) {
                            worldPos=first.point; collided=true; respond(*first.collider,first.normal);
                        }
                        for (const VfxColliderVolume& col : sceneColliders) {
                            if (collided && killOnHit) break;
                            Math::Vector3 hitNormal{0.0F, 1.0F, 0.0F};
                            float penetration = 0.0F;
                            bool hit = false;

                            if (col.kind == VfxColliderShapeKind::Box) {
                                const Math::Vector3 ext{
                                    std::max(0.001F, col.halfExtents.x) + radius,
                                    std::max(0.001F, col.halfExtents.y) + radius,
                                    std::max(0.001F, col.halfExtents.z) + radius,
                                };
                                const Math::Vector3 centerDelta = worldPos - col.center;
                                const Math::Quaternion invColRot = Math::Conjugate(col.rotation);
                                const Math::Vector3 localP = Math::RotateVector(invColRot, centerDelta);
                                if (std::abs(localP.x) < ext.x && std::abs(localP.y) < ext.y &&
                                    std::abs(localP.z) < ext.z) {
                                    const float dx = ext.x - std::abs(localP.x);
                                    const float dy = ext.y - std::abs(localP.y);
                                    const float dz = ext.z - std::abs(localP.z);
                                    Math::Vector3 localNormal{0.0F, 1.0F, 0.0F};
                                    if (dy <= dx && dy <= dz) {
                                        penetration = dy;
                                        localNormal = {0.0F, localP.y >= 0.0F ? 1.0F : -1.0F, 0.0F};
                                    } else if (dx <= dz) {
                                        penetration = dx;
                                        localNormal = {localP.x >= 0.0F ? 1.0F : -1.0F, 0.0F, 0.0F};
                                    } else {
                                        penetration = dz;
                                        localNormal = {0.0F, 0.0F, localP.z >= 0.0F ? 1.0F : -1.0F};
                                    }
                                    hitNormal = Math::RotateVector(col.rotation, localNormal);
                                    hit = true;
                                }
                            } else if (col.kind == VfxColliderShapeKind::Sphere) {
                                const Math::Vector3 delta = worldPos - col.center;
                                const float minDist = std::max(0.001F, col.radius) + radius;
                                const float distSq = Math::LengthSquared(delta);
                                if (distSq < minDist * minDist) {
                                    const float dist = std::sqrt(distSq);
                                    hitNormal = dist > 1.0e-5F ? (delta * (1.0F / dist))
                                                               : Math::Vector3{0.0F, 1.0F, 0.0F};
                                    penetration = minDist - dist;
                                    hit = true;
                                }
                            } else if (col.kind == VfxColliderShapeKind::Capsule) {
                                const float halfSeg = std::max(0.0F, col.height * 0.5F - col.radius);
                                const float minDist = std::max(0.001F, col.radius) + radius;
                                const float boundRadius = halfSeg + minDist;
                                const Math::Vector3 centerDelta = worldPos - col.center;
                                if (Math::LengthSquared(centerDelta) > boundRadius * boundRadius) {
                                    continue;
                                }
                                const Math::Vector3 up =
                                    Math::RotateVector(col.rotation, Math::Vector3{0.0F, 1.0F, 0.0F});
                                const float t = std::clamp(Math::Dot(centerDelta, up), -halfSeg, halfSeg);
                                const Math::Vector3 closest = col.center + up * t;
                                const Math::Vector3 delta = worldPos - closest;
                                const float distSq = Math::LengthSquared(delta);
                                if (distSq < minDist * minDist) {
                                    const float dist = std::sqrt(distSq);
                                    hitNormal = dist > 1.0e-5F ? (delta * (1.0F / dist))
                                                               : Math::Vector3{0.0F, 1.0F, 0.0F};
                                    penetration = minDist - dist;
                                    hit = true;
                                }
                            }

                            if (hit) {
                                collided = true;
                                worldPos += hitNormal * penetration;
                                respond(col,hitNormal);
                                if (killOnHit) break;
                            }
                        }

                        if (collided) {
                            simPos = isLocalSpace ? Math::RotateVector(invOwnerRot, worldPos - owner.position)
                                                  : worldPos;
                            simVel = isLocalSpace ? Math::RotateVector(invOwnerRot, worldVel) : worldVel;
                            state.posX[i] = simPos.x;
                            state.posY[i] = simPos.y;
                            state.posZ[i] = simPos.z;
                            state.velX[i] = simVel.x;
                            state.velY[i] = simVel.y;
                            state.velZ[i] = simVel.z;
                            if (killOnHit) {
                                state.age[i] = state.lifetime[i] + 1.0F;
                            } else if (lifeLoss > 0.0F) {
                                state.age[i] += lifeLoss * state.lifetime[i];
                            }
                            if (state.collidedThisStep.size() == count) {
                                state.collidedThisStep[i] = 1U;
                            }
                        }
                    }
                }
            }
        } else if (hasPos) {
            applyOrbit();
        }
        for (const VfxParticleUpdateOp& op : program.particleUpdateOps) {
            if (op.type == Asset::ParticleModuleType::EventOnCollision && op.intA > 0 &&
                op.targetEmitterIndex != std::numeric_limits<std::uint32_t>::max() &&
                hasPos && state.collidedThisStep.size() == count) {
                const bool isLocalSpace = program.space == Asset::ParticleSimSpace::Local;
                for (std::size_t i = 0U; i < count; ++i) {
                    if (state.collidedThisStep[i] != 0U) {
                        const Math::Vector3 simPos{state.posX[i], state.posY[i], state.posZ[i]};
                        const Math::Vector3 worldPos = isLocalSpace
                            ? (owner.position + Math::RotateVector(owner.rotation, simPos))
                            : simPos;
                        outSubEmits.push_back(VfxSubEmitEvent{
                            op.targetEmitterIndex,
                            static_cast<std::uint32_t>(op.intA),
                            worldPos,
                        });
                    }
                }
            }
        }
        if (hasRot && hasSpin) {
            for (std::size_t i = 0U; i < count; ++i) {
                state.rotation[i] += state.spin[i] * dt;
            }
        }
        for (std::size_t i = 0U; i < count; ++i) {
            state.age[i] += dt;
        }
    }

    // ---- Post-step Kill & Bounds ----
    RunKillPass(program, state, owner, m_parameters,
                 runtime.killBoundsOps, runtime.deathEventOps, outSubEmits);
    if (!m_looping && state.emitterAge >= safeDuration && state.liveCount == 0U) {
        state.completed = true;
    }
    UpdateLiveBounds(program, state, owner);
}

} // namespace AE::VFX
