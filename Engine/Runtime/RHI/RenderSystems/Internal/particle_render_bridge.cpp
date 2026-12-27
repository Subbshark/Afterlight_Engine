// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "particle_render_bridge.h"
#include "vfx_gpu_sprite_sort.h"
#include "vfx_gpu_sprite_lighting.h"
#include "vfx_gpu_ribbon.h"
#include "vfx_flipbook.h"
#include "vfx_arc_geometry.h"

#include <memory>

#include "matrix4x4.h"
#include "quaternion.h"
#include "logging_macros.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <string_view>
#include "math_random.h"
#include <cmath>
#include <iterator>
#include <utility>
#include <limits>
#include <string>
#include <tuple>
#include <unordered_set>

namespace AE::Render {

bool ValidateParticleRenderSnapshot(const ParticleRenderSnapshot& snapshot,
                                       const std::size_t maximumItems) noexcept {
    if (snapshot.items.size() > maximumItems || snapshot.sourceParticleCount < snapshot.items.size() ||
        (!snapshot.truncated && snapshot.sourceParticleCount != snapshot.items.size())) {
        return false;
    }
    for (const ParticleRenderItem& item : snapshot.items) {
        if (item.entity == Scene::kInvalidEntity || !std::isfinite(item.position.x) ||
            !std::isfinite(item.position.y) || !std::isfinite(item.position.z) ||
            !std::isfinite(item.remainingLifetimeSeconds) || item.remainingLifetimeSeconds < 0.0F ||
            !std::isfinite(item.sortDepth) || item.sequence == 0U) {
            return false;
        }
    }
    return true;
}

namespace {

constexpr VFX::VfxAttributeMask kFullGpuSeedAttributes =
    VFX::ToMask(VFX::VfxAttributeBit::Position) | VFX::ToMask(VFX::VfxAttributeBit::Velocity) |
    VFX::ToMask(VFX::VfxAttributeBit::Color) | VFX::ToMask(VFX::VfxAttributeBit::Size) |
    VFX::ToMask(VFX::VfxAttributeBit::Rotation) | VFX::ToMask(VFX::VfxAttributeBit::Spin);

bool BuildGpuParticleSeedForAttributes(
    const VFX::VfxEmitterState& state,
    const VFX::VfxAttributeMask attributes,
    std::vector<VfxGpuParticleState>& outParticles,
    std::string* const outError) {
    const auto reject = [outError](const char* const message) {
        if (outError != nullptr) {
            *outError = message;
        }
        return false;
    };
    if (outError != nullptr) {
        outError->clear();
    }
    if (state.liveCount > kVfxGpuMaximumParticleCapacity) {
        return reject("CPU VFX emitter exceeds the GPU particle capacity limit.");
    }

    const std::size_t count = state.liveCount;
    const auto hasCount = [count](const auto& lane) { return lane.size() >= count; };
    const bool hasPosition = VFX::HasVfxAttribute(attributes, VFX::VfxAttributeBit::Position);
    const bool hasVelocity = VFX::HasVfxAttribute(attributes, VFX::VfxAttributeBit::Velocity);
    const bool hasColor = VFX::HasVfxAttribute(attributes, VFX::VfxAttributeBit::Color);
    const bool hasSize = VFX::HasVfxAttribute(attributes, VFX::VfxAttributeBit::Size);
    const bool hasRotation = VFX::HasVfxAttribute(attributes, VFX::VfxAttributeBit::Rotation);
    const bool hasSpin = VFX::HasVfxAttribute(attributes, VFX::VfxAttributeBit::Spin);
    const bool hasSpawnColor = VFX::HasVfxAttribute(attributes, VFX::VfxAttributeBit::SpawnColor);
    const bool hasSpawnSize = VFX::HasVfxAttribute(attributes, VFX::VfxAttributeBit::SpawnSize);
    const bool hasFrame = VFX::HasVfxAttribute(attributes, VFX::VfxAttributeBit::Frame);
    // The CPU allocates only the lanes its compiled program asks for. Missing *unrequested*
    // lanes are valid and receive the same defaults as CPU spawning; a requested lane must
    // still be complete so corrupt snapshots cannot change ownership.
    const auto validLanes = [hasCount](const bool required, const auto&... lanes) {
        return required ? (hasCount(lanes) && ...) : (lanes.empty() && ...);
    };
    if (!validLanes(hasPosition, state.posX, state.posY, state.posZ) ||
        !validLanes(hasVelocity, state.velX, state.velY, state.velZ) ||
        !validLanes(hasColor, state.colR, state.colG, state.colB, state.colA) ||
        !validLanes(hasSize, state.sizeX, state.sizeY) ||
        !validLanes(hasRotation, state.rotation) || !validLanes(hasSpin, state.spin) ||
        !validLanes(hasSpawnColor, state.spawnColR, state.spawnColG, state.spawnColB, state.spawnColA) ||
        !validLanes(hasSpawnSize, state.spawnSizeX, state.spawnSizeY) ||
        !validLanes(hasFrame, state.frame) ||
        !hasCount(state.age) || !hasCount(state.lifetime) ||
        !hasCount(state.id) || !hasCount(state.seed)) {
        return reject("CPU VFX emitter has an incomplete SoA lane; GPU ownership was not transferred.");
    }

    std::vector<VfxGpuParticleState> candidate;
    candidate.reserve(count);
    std::unordered_set<std::uint32_t> uniqueIds;
    uniqueIds.reserve(count);
    for (std::size_t index = 0U; index < count; ++index) {
        VfxGpuParticleState particle;
        particle.positionX = hasPosition ? state.posX[index] : 0.0F;
        particle.positionY = hasPosition ? state.posY[index] : 0.0F;
        particle.positionZ = hasPosition ? state.posZ[index] : 0.0F;
        particle.ageSeconds = state.age[index];
        particle.velocityX = hasVelocity ? state.velX[index] : 0.0F;
        particle.velocityY = hasVelocity ? state.velY[index] : 0.0F;
        particle.velocityZ = hasVelocity ? state.velZ[index] : 0.0F;
        // CPU stores total lifetime; resident GPU ABI stores time remaining.
        particle.lifetimeSeconds = state.lifetime[index]-state.age[index];
        particle.colorR = hasColor ? state.colR[index] : 1.0F;
        particle.colorG = hasColor ? state.colG[index] : 1.0F;
        particle.colorB = hasColor ? state.colB[index] : 1.0F;
        particle.colorA = hasColor ? state.colA[index] : 1.0F;
        particle.sizeX = hasSize ? state.sizeX[index] : 1.0F;
        particle.sizeY = hasSize ? state.sizeY[index] : 1.0F;
        particle.spawnColorR = hasSpawnColor ? state.spawnColR[index] : particle.colorR;
        particle.spawnColorG = hasSpawnColor ? state.spawnColG[index] : particle.colorG;
        particle.spawnColorB = hasSpawnColor ? state.spawnColB[index] : particle.colorB;
        particle.spawnColorA = hasSpawnColor ? state.spawnColA[index] : particle.colorA;
        particle.spawnSizeX = hasSpawnSize ? state.spawnSizeX[index] : particle.sizeX;
        particle.spawnSizeY = hasSpawnSize ? state.spawnSizeY[index] : particle.sizeY;
        particle.frame = hasFrame ? state.frame[index] : 0.F;
        // The CPU VFX ABI stores rotation and spin in degrees (see VfxAttributeBit),
        // while the GPU particle ABI stores both values in radians.
        constexpr float kDegreesToRadians = 0.01745329251994329577F;
        particle.rotationRadians = hasRotation ? state.rotation[index] * kDegreesToRadians : 0.0F;
        particle.spinRadiansPerSecond = hasSpin ? state.spin[index] * kDegreesToRadians : 0.0F;
        particle.id = state.id[index];
        particle.seed = state.seed[index];
        particle.flags = kVfxGpuParticleAlive;

        const float values[] = {
            particle.positionX, particle.positionY, particle.positionZ, particle.ageSeconds,
            particle.velocityX, particle.velocityY, particle.velocityZ, particle.lifetimeSeconds,
            particle.colorR, particle.colorG, particle.colorB, particle.colorA,
            particle.sizeX, particle.sizeY, particle.rotationRadians, particle.spinRadiansPerSecond,
            particle.spawnColorR, particle.spawnColorG, particle.spawnColorB, particle.spawnColorA,
            particle.spawnSizeX, particle.spawnSizeY, particle.frame,
        };
        const bool finite = std::all_of(std::begin(values), std::end(values),
                                        [](const float value) { return std::isfinite(value); });
        if (!finite || particle.ageSeconds < 0.0F || particle.lifetimeSeconds <= 0.0F ||
            particle.sizeX < 0.0F || particle.sizeY < 0.0F || particle.spawnSizeX < 0.F || particle.spawnSizeY < 0.F || particle.frame < 0.F ||
            particle.id == std::numeric_limits<std::uint32_t>::max() ||
            !uniqueIds.insert(particle.id).second) {
            return reject("CPU VFX emitter contains invalid particle attributes or duplicate IDs.");
        }
        candidate.push_back(particle);
    }

    outParticles = std::move(candidate);
    return true;
}

} // namespace

bool ParticleRenderBridge::BuildGpuParticleSeed(
    const VFX::VfxEmitterState& state,
    std::vector<VfxGpuParticleState>& outParticles,
    std::string* const outError) {
    auto attributes=kFullGpuSeedAttributes;
    if (!state.spawnColR.empty()) attributes |= VFX::ToMask(VFX::VfxAttributeBit::SpawnColor);
    if (!state.spawnSizeX.empty()) attributes |= VFX::ToMask(VFX::VfxAttributeBit::SpawnSize);
    if (!state.frame.empty()) attributes |= VFX::ToMask(VFX::VfxAttributeBit::Frame);
    return BuildGpuParticleSeedForAttributes(state, attributes, outParticles, outError);
}

namespace {
[[nodiscard]] bool Literal(const VFX::VfxCompiledFloatInput& v) {
    return v.kind==Asset::ParticleValueKind::Constant && v.parameterIndex==VFX::kInvalidVfxParameterIndex &&
           v.wireNode==0U && std::isfinite(v.constant);
}
[[nodiscard]] bool Literal(const VFX::VfxCompiledVectorInput& v) {
    return v.kind==Asset::ParticleValueKind::Constant && v.parameterIndex==VFX::kInvalidVfxParameterIndex &&
           v.wireNode==0U && Math::IsFinite(v.constant);
}
[[nodiscard]] bool Literal(const VFX::VfxCompiledColorInput& v) {
    return v.kind==Asset::ParticleValueKind::Constant && v.parameterIndex==VFX::kInvalidVfxParameterIndex &&
           std::isfinite(v.constant.r) && std::isfinite(v.constant.g) && std::isfinite(v.constant.b) &&
           std::isfinite(v.alpha);
}
[[nodiscard]] bool AgeScalar(const VFX::ParticleProgram& p, const VFX::VfxCompiledFloatInput& v) {
    return Literal(v) || (v.kind == Asset::ParticleValueKind::Curve &&
        v.parameterIndex == VFX::kInvalidVfxParameterIndex && v.wireNode == 0U &&
        v.curveTableIndex < p.curveTables.size());
}
[[nodiscard]] bool AgeColor(const VFX::ParticleProgram& p, const VFX::VfxCompiledColorInput& v) {
    return Literal(v) || (v.kind == Asset::ParticleValueKind::Gradient &&
        v.parameterIndex == VFX::kInvalidVfxParameterIndex && v.gradientTableIndex < p.gradientTables.size());
}
[[nodiscard]] float ScalarSample(const VFX::ParticleProgram& p, const VFX::VfxCompiledFloatInput& v, std::size_t i) {
    return v.kind == Asset::ParticleValueKind::Curve ? p.curveTables[v.curveTableIndex].samples[i] : v.constant;
}
[[nodiscard]] VFX::VfxLinearColorAlpha ColorSample(const VFX::ParticleProgram& p,
    const VFX::VfxCompiledColorInput& v, std::size_t i) {
    return v.kind == Asset::ParticleValueKind::Gradient ? p.gradientTables[v.gradientTableIndex].samples[i]
        : VFX::VfxLinearColorAlpha{v.constant,v.alpha};
}
[[nodiscard]] bool ApplyConstantGpuSpawn(const VFX::ParticleProgram& program,VfxGpuSimulationParams& out) {
    constexpr float degreesToRadians=3.14159265358979323846F/180.0F;
    for (const auto& op:program.particleSpawnOps) {
        switch (op.type) {
            case Asset::ParticleModuleType::ShapePoint:
                if (!Literal(op.normalSpeed) || op.normalSpeed.constant!=0.0F) return false;
                break;
            case Asset::ParticleModuleType::InitialVelocity:
                if (!Literal(op.vecA)) return false;
                out.spawnVelocityX=op.vecA.constant.x; out.spawnVelocityY=op.vecA.constant.y;
                out.spawnVelocityZ=op.vecA.constant.z; break;
            case Asset::ParticleModuleType::InitialLifetime:
                if (!Literal(op.floatA) || op.floatA.constant<=0.0F) return false;
                out.spawnLifetimeSeconds=op.floatA.constant; break;
            case Asset::ParticleModuleType::InitialColor:
                if (!Literal(op.colorA)) return false;
                out.spawnColorR=op.colorA.constant.r; out.spawnColorG=op.colorA.constant.g;
                out.spawnColorB=op.colorA.constant.b; out.spawnColorA=op.colorA.alpha; break;
            case Asset::ParticleModuleType::InitialSize:
                if (!Literal(op.floatA) || !Literal(op.vecA)) return false;
                out.spawnSizeX=op.floatA.constant*op.vecA.constant.x;
                out.spawnSizeY=op.floatA.constant*op.vecA.constant.y;
                if (!std::isfinite(out.spawnSizeX) || !std::isfinite(out.spawnSizeY) ||
                    out.spawnSizeX<0.0F || out.spawnSizeY<0.0F) return false;
                break;
            case Asset::ParticleModuleType::InitialRotation:
                if (!Literal(op.floatA)) return false;
                out.spawnRotationRadians=op.floatA.constant*degreesToRadians; break;
            case Asset::ParticleModuleType::InitialSpin:
                if (!Literal(op.floatA)) return false;
                out.spawnSpinRadiansPerSecond=op.floatA.constant*degreesToRadians; break;
            default:return false;
        }
    }
    return true;
}
// Compile in source order: random calls must consume the same PCG stream as CPU birth.
[[nodiscard]] bool BuildGpuSpawnOps(const VFX::ParticleProgram& program,
    std::array<VfxGpuSpawnOp,kVfxGpuSpawnMaxOps>& out) {
    using Opcode=VfxGpuSpawnOpcode;
    using Module=Asset::ParticleModuleType;
    using Kind=Asset::ParticleValueKind;
    if (program.particleSpawnOps.size()>out.size()) return false;
    const auto scalar=[](const VFX::VfxCompiledFloatInput& v,float& lo,float& hi,
                         std::uint32_t& bits,std::uint32_t bit) {
        if (Literal(v)) {lo=hi=v.constant;return true;}
        if (v.kind!=Kind::RandomRange || v.parameterIndex!=VFX::kInvalidVfxParameterIndex ||
            v.wireNode!=0U || !std::isfinite(v.min)||!std::isfinite(v.max)||
            !std::isfinite(v.max-v.min)||v.min>v.max) return false;
        lo=v.min;hi=v.max;bits|=bit;return true;
    };
    const auto vector=[&](const VFX::VfxCompiledVectorInput& v,VfxGpuSpawnOp& op) {
        if (Literal(v)) {
            op.low[0]=op.high[0]=v.constant.x;op.low[1]=op.high[1]=v.constant.y;
            op.low[2]=op.high[2]=v.constant.z;return true;
        }
        if(v.kind!=Kind::RandomRange||v.parameterIndex!=VFX::kInvalidVfxParameterIndex||
           v.wireNode!=0U||!Math::IsFinite(v.min)||!Math::IsFinite(v.max)||
           !Math::IsFinite(v.max-v.min)||v.min.x>v.max.x||v.min.y>v.max.y||v.min.z>v.max.z)
            return false;
        op.low[0]=v.min.x;op.low[1]=v.min.y;op.low[2]=v.min.z;
        op.high[0]=v.max.x;op.high[1]=v.max.y;op.high[2]=v.max.z;op.meta[1]|=2U;
        return true;
    };
    const auto geometry=[](const VFX::VfxCompiledFloatInput& v) {
        return Literal(v) && v.constant>=0.F && v.constant<=10000.F;
    };
    for(std::size_t i=0;i<program.particleSpawnOps.size();++i) {
        const auto& src=program.particleSpawnOps[i];
        VfxGpuSpawnOp op;
        auto code=[&](Opcode value){op.meta[0]=static_cast<std::uint32_t>(value);};
        switch(src.type) {
            case Module::ShapePoint: code(Opcode::Point);break;
            case Module::ShapeSphere:
                code(Opcode::Sphere);
                if(!geometry(src.floatA))return false;
                op.low[0]=src.floatA.constant;break;
            case Module::ShapeBox:
                code(Opcode::Box);
                if(!Literal(src.vecA)||src.vecA.constant.x<0.F||src.vecA.constant.y<0.F||
                    src.vecA.constant.z<0.F||src.vecA.constant.x>10000.F||
                    src.vecA.constant.y>10000.F||src.vecA.constant.z>10000.F)return false;
                op.low[0]=src.vecA.constant.x;op.low[1]=src.vecA.constant.y;op.low[2]=src.vecA.constant.z;break;
            case Module::ShapeCone:
                code(Opcode::Cone);
                if(!geometry(src.floatA)||src.floatA.constant>89.F||
                    !geometry(src.floatB)||!geometry(src.floatC))return false;
                op.low[0]=src.floatA.constant;op.low[1]=src.floatB.constant;op.low[2]=src.floatC.constant;break;
            case Module::ShapeCylinder: case Module::ShapeTorus:
                code(src.type==Module::ShapeCylinder?Opcode::Cylinder:Opcode::Torus);
                if(!geometry(src.floatA)||!geometry(src.floatB))return false;
                op.low[0]=src.floatA.constant;op.low[1]=src.floatB.constant;break;
            case Module::InitialVelocity:
                code(Opcode::Velocity);if(!vector(src.vecA,op))return false;break;
            case Module::InitialLifetime:
                code(Opcode::Lifetime);
                if(!scalar(src.floatA,op.low[0],op.high[0],op.meta[1],1U)||op.low[0]<=0.F)return false;
                break;
            case Module::InitialColor:
                code(Opcode::Color);
                if(Literal(src.colorA)) {
                    op.low=op.high={src.colorA.constant.r,src.colorA.constant.g,src.colorA.constant.b,src.colorA.alpha};
                } else {
                    const auto& v=src.colorA;
                    if(v.kind!=Kind::RandomRange||v.parameterIndex!=VFX::kInvalidVfxParameterIndex)return false;
                    op.low={v.minColor.r,v.minColor.g,v.minColor.b,v.alpha};
                    op.high={v.maxColor.r,v.maxColor.g,v.maxColor.b,v.alpha};
                    for(std::size_t j=0;j<4;++j)
                        if(!std::isfinite(op.low[j])||!std::isfinite(op.high[j])||
                           !std::isfinite(op.high[j]-op.low[j]))return false;
                    op.meta[1]=1U;
                } break;
            case Module::InitialSize:
                code(Opcode::Size);
                if(!scalar(src.floatA,op.low[3],op.high[3],op.meta[1],1U)||!vector(src.vecA,op)||
                   op.low[3]<0.F||op.low[0]<0.F||op.low[1]<0.F||
                   !std::isfinite(op.high[3]*op.high[0])||!std::isfinite(op.high[3]*op.high[1]))return false;
                break;
            case Module::InheritOwnerVelocity:
                code(Opcode::InheritOwnerVelocity);
                if(!scalar(src.floatA,op.low[0],op.high[0],op.meta[1],1U))return false;
                break;
            case Module::InitialRotation: case Module::InitialSpin:
                code(src.type==Module::InitialRotation?Opcode::Rotation:Opcode::Spin);
                if(!scalar(src.floatA,op.low[0],op.high[0],op.meta[1],1U))return false;
                break;
            default:return false;
        }
        if(op.meta[0]<=static_cast<std::uint32_t>(Opcode::Torus)) {
            if(!Literal(src.normalSpeed))return false;
            op.low[3]=src.normalSpeed.constant;
            op.meta[2]=src.surface!=0;op.meta[3]=src.hemisphere!=0;
        }
        out[i]=op;
    }
    return true;
}
} // namespace

bool IsVfxGpuEmitterProgramCompatible(
    const VFX::ParticleProgram& program, std::string* const outError) {
    const auto reject = [outError](const char* const message) {
        if (outError != nullptr) {
            *outError = message;
        }
        return false;
    };
    if (outError != nullptr) {
        outError->clear();
    }

    if (!program.enabled || program.space != Asset::ParticleSimSpace::World) {
        return reject("GPU VFX requires an enabled world-space emitter.");
    }
    VfxGpuSimulationParams defaults;
    std::array<VfxGpuSpawnOp,kVfxGpuSpawnMaxOps> spawnOps{};
    if (!ApplyConstantGpuSpawn(program,defaults) && !BuildGpuSpawnOps(program,spawnOps)) {
        return reject("Unsupported particle-spawn module, input, or range; keep this emitter on CPU.");
    }
    for (const VFX::VfxEmitterUpdateOp& op : program.emitterUpdateOps) {
        if (op.type != Asset::ParticleModuleType::SpawnRate &&
            op.type != Asset::ParticleModuleType::SpawnBurst) {
            return reject("GPU VFX currently supports Spawn Rate and Spawn Burst only; Per Distance and other emitter-update modules must remain on CPU.");
        }
    }

    std::uint32_t seen=0U;
    bool flipbook=false;
    bool collision=false;
    // Restrict the kernel to exact supported semantics; duplicate force modules retain CPU ordering.
    for (const VFX::VfxParticleUpdateOp& op : program.particleUpdateOps) {
        if (op.type == Asset::ParticleModuleType::Gravity) {
            if (op.vecA.kind != Asset::ParticleValueKind::Constant ||
                op.vecA.parameterIndex != VFX::kInvalidVfxParameterIndex || op.vecA.wireNode != 0U ||
                !Math::IsFinite(op.vecA.constant)) {
                return reject("GPU VFX Gravity currently requires a literal constant vector; keep parameterized, wired, or random gravity on CPU.");
            }
            continue;
        }
        if (op.type == Asset::ParticleModuleType::Drag) {
            if (op.floatA.kind != Asset::ParticleValueKind::Constant ||
                op.floatA.parameterIndex != VFX::kInvalidVfxParameterIndex || op.floatA.wireNode != 0U ||
                !std::isfinite(op.floatA.constant) || op.floatA.constant < 0.0F) {
                return reject("GPU VFX Drag currently requires a finite non-negative literal constant; keep parameterized or varying drag on CPU.");
            }
            continue;
        }
        if(op.type==Asset::ParticleModuleType::EventOnCollision||op.type==Asset::ParticleModuleType::EventOnDeath)continue;
        std::uint32_t flag=0U;
        bool valid=false;
        switch(op.type) {
            case Asset::ParticleModuleType::ColorOverLife:
                flag=kVfxGpuColorOverLife; valid=AgeColor(program,op.colorA); break;
            case Asset::ParticleModuleType::SizeOverLife:
                flag=kVfxGpuSizeOverLife; valid=AgeScalar(program,op.floatA); break;
            case Asset::ParticleModuleType::RotationRate:
                flag=kVfxGpuRotationRate; valid=AgeScalar(program,op.floatA); break;
            case Asset::ParticleModuleType::CurlNoise:
                flag=kVfxGpuCurlNoise; valid=Literal(op.floatA)&&Literal(op.floatB)&&Literal(op.floatC); break;
            case Asset::ParticleModuleType::Wind:
                flag=kVfxGpuWind; valid=Literal(op.vecA)&&Literal(op.floatA); break;
            case Asset::ParticleModuleType::ObjectWake:
                flag=kVfxGpuObjectWake; valid=Literal(op.floatA)&&Literal(op.floatB)&&Literal(op.floatC); break;
            case Asset::ParticleModuleType::FluidFlow:
                flag=kVfxGpuFluidFlow;
                valid=Literal(op.vecA)&&Literal(op.floatA)&&Literal(op.floatB)&&Literal(op.floatC)&&Literal(op.floatD);
                break;
            case Asset::ParticleModuleType::CollisionPlane:
            case Asset::ParticleModuleType::CollisionPhysics:
                valid=!collision&&Literal(op.floatA)&&Literal(op.floatB)&&Literal(op.floatC)&&
                    (op.type==Asset::ParticleModuleType::CollisionPlane
                        ? Literal(op.vecA)&&Literal(op.vecB):Literal(op.floatD));
                collision=true;break;
            case Asset::ParticleModuleType::SpriteFlipbook:
                valid=!flipbook && op.intA>0 && op.intB>0 &&
                    static_cast<std::int64_t>(op.intA)*op.intB<=65536 &&
                    (op.intC!=1 || AgeScalar(program,op.floatA));
                flipbook=true; break;
            default: break;
        }
        if(!valid || (flag&seen)!=0U)
            return reject("GPU VFX update module or value is unsupported; keep the emitter on CPU.");
        seen |= flag;
    }

    VfxGpuEventRoutes eventRoutes;
    if(!BuildVfxGpuEventRoutes(program,eventRoutes)||(eventRoutes.collisionCount&&!collision))
        return reject("GPU event source requires bounded valid routes and a collision operation for impact events.");
    if((seen&kVfxGpuFluidFlow)!=0U&&
       (eventRoutes.Enabled()||program.maxParticles==0U||program.maxParticles>kVfxGpuFluidMaxParticles))
        return reject("GPU Fluid Flow requires at most 4096 particle slots and no event source routes.");
    const bool connectedRibbon=program.renderers.size()==1U&&program.renderers.front().type==Asset::ParticleModuleType::RibbonRenderer;
    const VFX::VfxAttributeMask unsupportedAttributes =
        VFX::ToMask(VFX::VfxAttributeBit::Mass) |
        ((collision||connectedRibbon)?0U:VFX::ToMask(VFX::VfxAttributeBit::PrevPosition)) |
        VFX::ToMask(VFX::VfxAttributeBit::SpawnOrigin) |
        VFX::ToMask(VFX::VfxAttributeBit::SpawnOrientation);
    if ((program.attributeMask & unsupportedAttributes) != 0U ||
        (VFX::HasVfxAttribute(program.attributeMask,VFX::VfxAttributeBit::Frame) && !flipbook)) {
        return reject("GPU VFX particle attributes include data not represented by the current GPU particle ABI; keep the emitter on CPU.");
    }

    if (program.renderers.size() != 1U ||
        (program.renderers.front().type != Asset::ParticleModuleType::SpriteRenderer&&
         program.renderers.front().type != Asset::ParticleModuleType::RibbonRenderer)) {
        return reject("GPU VFX requires one Sprite or Ribbon Renderer; other or multi-renderer programs remain on CPU.");
    }
    const auto& renderer=program.renderers.front();
    const bool ribbon=renderer.type==Asset::ParticleModuleType::RibbonRenderer;
    if(ribbon&&(program.maxParticles==0U||program.maxParticles>kVfxGpuRibbonMaxCapacity||
        !Literal(renderer.width)||!Literal(renderer.tileLength)||renderer.perParticle!=0||renderer.ribbonMode!=0))
        return reject("GPU ribbons require bounded capacity and literal width/tile length.");
    if (renderer.lighting<0 || renderer.lighting>3)
        return reject("Unknown sprite lighting mode.");
    if(renderer.lighting==3&&(!Literal(renderer.volumeDensity)||!Literal(renderer.volumeAnisotropy)||
        !Literal(renderer.volumeShadowStrength)))return reject("Varying local volume controls require CPU evaluation.");
    if (renderer.lighting!=0 && (program.maxParticles==0U || program.maxParticles>kVfxGpuLightingMaxCapacity))
        return reject("Smoke lighting exceeds the bounded GPU sprite capacity; keep this emitter on CPU.");
    if (!ribbon&&renderer.blend==1 && (program.maxParticles==0U || program.maxParticles>kVfxGpuAlphaSortMaxCapacity))
        return reject("Alpha sorting exceeds the bounded GPU sprite capacity; keep this emitter on CPU.");
    if (!Literal(renderer.stretchScale) || !Literal(renderer.alphaCutoff) ||
        !Literal(renderer.softDistance) || !Literal(renderer.cameraFadeNear) ||
        !Literal(renderer.cameraFadeFar) || !Literal(renderer.emissive) || !Literal(renderer.axis))
        return reject("Varying sprite appearance requires CPU evaluation.");
    return true;
}

bool BuildVfxGpuLifetimeTables(const VFX::ParticleProgram& program, VfxGpuLifetimeTables& out) {
    static_assert(kVfxGpuLifetimeSamples==VFX::kVfxLookupTableSize);
    if (!IsVfxGpuEmitterProgramCompatible(program)) return false;
    VfxGpuLifetimeTables candidate;
    VfxGpuSimulationParams constants;
    if(!ApplyConstantGpuSpawn(program,constants) && !BuildGpuSpawnOps(program,candidate.spawnOps)) return false;
    for (std::size_t i=0;i<kVfxGpuLifetimeSamples;++i) {
        candidate.color[i]={1.F,1.F,1.F,1.F};
        candidate.dynamics[i]={1.F,0.F,0.F,0.F};
        for(const auto& op:program.particleUpdateOps) {
            switch(op.type) {
                case Asset::ParticleModuleType::ColorOverLife: {
                    const auto g=ColorSample(program,op.colorA,i);
                    candidate.color[i]={g.color.r,g.color.g,g.color.b,g.alpha}; break;
                }
                case Asset::ParticleModuleType::SizeOverLife:
                    candidate.dynamics[i][0]=ScalarSample(program,op.floatA,i); break;
                case Asset::ParticleModuleType::RotationRate:
                    candidate.dynamics[i][1]=ScalarSample(program,op.floatA,i)*0.01745329251994329577F; break;
                case Asset::ParticleModuleType::SpriteFlipbook:
                    if(op.intC==1) candidate.dynamics[i][2]=ScalarSample(program,op.floatA,i);
                    break;
                default: break;
            }
        }
        for(float v:candidate.color[i]) if(!std::isfinite(v)) return false;
        for(float v:candidate.dynamics[i]) if(!std::isfinite(v)) return false;
        if(candidate.dynamics[i][0]<0.F) return false;
    }
    out=candidate; return true;
}

namespace {

[[nodiscard]] bool AddGpuSpawnCount(const std::uint64_t value, std::uint64_t& total) noexcept {
    if (value > std::numeric_limits<std::uint64_t>::max() - total) return false;
    total += value;
    return true;
}

[[nodiscard]] bool EvaluateGpuBurstCrossings(
    const VFX::VfxEmitterUpdateOp& op,
    const VFX::ParticleProgram& program,
    const std::vector<VFX::VfxParameterValue>& parameters,
    const float sliceStart, const float sliceEnd, const float sliceNormAge,
    const float effectiveSpawnScale, std::uint64_t& outCount) noexcept {
    outCount = 0ULL;
    if (op.count <= 0 || effectiveSpawnScale <= 0.0F || sliceEnd <= sliceStart) return true;

    const double scaled = effectiveSpawnScale == 1.0F
        ? static_cast<double>(op.count)
        : std::floor(static_cast<double>(op.count) * static_cast<double>(effectiveSpawnScale));
    if (!std::isfinite(scaled) || scaled < 0.0 ||
        scaled > static_cast<double>(std::numeric_limits<std::uint32_t>::max())) return false;
    const std::uint32_t scaledCount = static_cast<std::uint32_t>(scaled);
    if (scaledCount == 0U) return true;

    const float time = std::max(0.0F, VFX::EvaluateCompiledFloatInput(
        op.time, sliceNormAge, nullptr, program.curveTables, parameters));
    const float interval = std::max(0.0F, VFX::EvaluateCompiledFloatInput(
        op.interval, sliceNormAge, nullptr, program.curveTables, parameters));
    if (!std::isfinite(time) || !std::isfinite(interval)) return false;

    if (interval <= 1.0e-6F) {
        if (time >= sliceStart && time < sliceEnd) {
            const std::uint32_t repeats = op.cycles <= 1 ? 1U : static_cast<std::uint32_t>(op.cycles);
            outCount = static_cast<std::uint64_t>(scaledCount) * repeats;
        }
        return true;
    }

    const std::int64_t maxK = op.cycles > 0
        ? static_cast<std::int64_t>(op.cycles - 1) : 100000LL;
    const double dStart = std::floor(
        (static_cast<double>(sliceStart) - static_cast<double>(time)) /
        static_cast<double>(interval)) - 1.0;
    const double dEnd = std::ceil(
        (static_cast<double>(sliceEnd) - static_cast<double>(time)) /
        static_cast<double>(interval)) + 1.0;
    if (!std::isfinite(dStart) || !std::isfinite(dEnd) ||
        dStart > static_cast<double>(maxK) || dEnd < 0.0) return true;

    const std::int64_t kStart = dStart <= 0.0 ? 0LL : static_cast<std::int64_t>(dStart);
    const std::int64_t kEnd = dEnd >= static_cast<double>(maxK)
        ? maxK : static_cast<std::int64_t>(dEnd);
    std::uint64_t firings = 0ULL;
    for (std::int64_t k = kStart; k <= kEnd; ++k) {
        const float burstTime = time + static_cast<float>(k) * interval;
        if (burstTime >= sliceStart && burstTime < sliceEnd) ++firings;
    }
    outCount = firings * static_cast<std::uint64_t>(scaledCount);
    return true;
}

} // namespace

bool BuildVfxGpuSpawnSchedule(
    const VFX::ParticleProgram& program,
    const VFX::VfxEmitterState& cpuState,
    const float deltaSeconds,
    const float emitterDurationSeconds,
    const bool looping,
    const bool stopped,
    const float effectiveSpawnScale,
    const std::vector<VFX::VfxParameterValue>& parameters,
    VfxGpuEmitterScheduleState& inOutState,
    std::uint32_t& outSpawnCount,
    std::string* const outError) {
    const auto reject = [outError](const char* const message) {
        if (outError != nullptr) *outError = message;
        return false;
    };
    if (outError != nullptr) outError->clear();
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0F || deltaSeconds > 0.1F ||
        !std::isfinite(emitterDurationSeconds) ||
        !std::isfinite(cpuState.emitterAge) || cpuState.emitterAge < 0.0F) {
        return reject("GPU VFX scheduler requires finite frame delta, emitter duration, and CPU emitter age.");
    }
    if (program.maxParticles == 0U || program.maxParticles > kVfxGpuMaximumParticleCapacity) {
        return reject("GPU VFX scheduler emitter capacity is outside the supported particle limit.");
    }
    std::string compatibilityError;
    if (!IsVfxGpuEmitterProgramCompatible(program, &compatibilityError)) {
        if (outError != nullptr) *outError = std::move(compatibilityError);
        return false;
    }
    if (inOutState.initialized &&
        inOutState.spawnCarry.size() != program.emitterUpdateOps.size()) {
        return reject("GPU VFX scheduler state does not match the compiled emitter-update operation count.");
    }
    if (!inOutState.initialized &&
        cpuState.spawnCarry.size() != program.emitterUpdateOps.size()) {
        return reject("CPU emitter fractional spawn-carry state does not match the compiled emitter-update operation count.");
    }

    const float safeDuration = std::max(1.0e-4F, emitterDurationSeconds);
    const float spawnScale = std::isfinite(effectiveSpawnScale)
        ? std::max(0.0F, effectiveSpawnScale) : 0.0F;
    float candidateAge = inOutState.initialized
        ? inOutState.emitterAgeSeconds : cpuState.emitterAge;
    if (!std::isfinite(candidateAge) || candidateAge < 0.0F) {
        return reject("GPU VFX scheduler contains an invalid emitter clock.");
    }

    inOutState.pendingSpawnCarry.assign(
        inOutState.initialized ? inOutState.spawnCarry.begin() : cpuState.spawnCarry.begin(),
        inOutState.initialized ? inOutState.spawnCarry.end() : cpuState.spawnCarry.end());
    for (const double carry : inOutState.pendingSpawnCarry) {
        if (!std::isfinite(carry) || carry < 0.0 || carry >= 1.0) {
            return reject("GPU VFX scheduler contains an invalid fractional spawn carry.");
        }
    }

    inOutState.activeAgeSlices.clear();
    if (!stopped) {
        if (looping) {
            float remaining = deltaSeconds;
            float cursor = candidateAge >= safeDuration
                ? std::fmod(candidateAge, safeDuration) : candidateAge;
            while (remaining > 1.0e-7F) {
                const float advance = std::min(remaining, safeDuration - cursor);
                if (advance > 0.0F) {
                    inOutState.activeAgeSlices.push_back(
                        VfxGpuEmitterScheduleState::AgeSlice{cursor, cursor + advance});
                }
                remaining -= advance;
                cursor += advance;
                if (cursor >= safeDuration - 1.0e-7F) cursor = 0.0F;
            }
            candidateAge = cursor;
        } else {
            const float nextAge = candidateAge + deltaSeconds;
            if (!std::isfinite(nextAge)) return reject("GPU VFX scheduler emitter clock overflowed.");
            if (candidateAge < safeDuration) {
                const float clampedEnd = std::min(nextAge, safeDuration);
                if (clampedEnd > candidateAge) {
                    inOutState.activeAgeSlices.push_back(
                        VfxGpuEmitterScheduleState::AgeSlice{candidateAge, clampedEnd});
                }
            }
            candidateAge = nextAge;
        }
    } else {
        candidateAge += deltaSeconds;
        if (!std::isfinite(candidateAge)) return reject("Stopped GPU VFX emitter clock overflowed.");
    }

    std::uint64_t regularSpawnCount = 0ULL;
    if (!stopped && !inOutState.activeAgeSlices.empty()) {
        for (std::size_t opIndex = 0U; opIndex < program.emitterUpdateOps.size(); ++opIndex) {
            const VFX::VfxEmitterUpdateOp& op = program.emitterUpdateOps[opIndex];
            switch (op.type) {
                case Asset::ParticleModuleType::SpawnRate:
                    for (const auto& slice : inOutState.activeAgeSlices) {
                        const float midNormAge = std::clamp(
                            (0.5F * (slice.start + slice.end)) / safeDuration, 0.0F, 1.0F);
                        const float rate = std::max(0.0F, VFX::EvaluateCompiledFloatInput(
                            op.rate, midNormAge, nullptr, program.curveTables, parameters));
                        if (!std::isfinite(rate)) return reject("GPU Spawn Rate evaluated to a non-finite value.");
                        const double accumulated = inOutState.pendingSpawnCarry[opIndex] +
                            static_cast<double>(rate) * static_cast<double>(slice.end - slice.start) *
                            static_cast<double>(spawnScale);
                        if (!std::isfinite(accumulated) ||
                            accumulated > static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
                            return reject("GPU Spawn Rate accumulated beyond the supported per-frame spawn counter.");
                        }
                        const std::uint32_t whole = static_cast<std::uint32_t>(std::floor(accumulated));
                        inOutState.pendingSpawnCarry[opIndex] = accumulated - static_cast<double>(whole);
                        if (!AddGpuSpawnCount(whole, regularSpawnCount)) {
                            return reject("GPU Spawn Rate count overflowed the 64-bit scheduler accumulator.");
                        }
                    }
                    break;
                case Asset::ParticleModuleType::SpawnBurst:
                    for (const auto& slice : inOutState.activeAgeSlices) {
                        const float startNormAge = std::clamp(slice.start / safeDuration, 0.0F, 1.0F);
                        std::uint64_t burstCount = 0ULL;
                        if (!EvaluateGpuBurstCrossings(
                                op, program, parameters, slice.start, slice.end,
                                startNormAge, spawnScale, burstCount) ||
                            !AddGpuSpawnCount(burstCount, regularSpawnCount)) {
                            return reject("GPU Spawn Burst produced an invalid or overflowing spawn count.");
                        }
                    }
                    break;
                default:
                    return reject("GPU VFX scheduler encountered an unsupported emitter-update operation.");
            }
        }
    }

    const std::uint32_t candidateSpawnCount = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(regularSpawnCount, program.maxParticles));
    inOutState.spawnCarry.swap(inOutState.pendingSpawnCarry);
    inOutState.emitterAgeSeconds = candidateAge;
    inOutState.initialized = true;
    outSpawnCount = candidateSpawnCount;
    if (outError != nullptr) outError->clear();
    return true;
}

bool BuildVfxGpuSimulationParams(
    const VFX::ParticleProgram& program,
    const float deltaSeconds,
    VfxGpuSimulationParams& outParams,
    std::string* const outError,
    const std::uint32_t instanceSeed,
    const std::uint32_t spawnCount) {
    const auto reject = [outError](const char* const message) {
        if (outError != nullptr) {
            *outError = message;
        }
        return false;
    };
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0F) {
        return reject("GPU VFX frame delta must be finite and non-negative.");
    }
    if (program.maxParticles == 0U ||
        program.maxParticles > kVfxGpuMaximumParticleCapacity) {
        return reject("GPU VFX emitter capacity is outside the supported particle buffer limit.");
    }
    std::string compatibilityError;
    if (!IsVfxGpuEmitterProgramCompatible(program, &compatibilityError)) {
        if (outError != nullptr) {
            *outError = std::move(compatibilityError);
        }
        return false;
    }

    VfxGpuSimulationParams candidate{};
    candidate.deltaSeconds = deltaSeconds;
    candidate.maxParticles = program.maxParticles;
    candidate.randomSeed = program.seed != 0U ? program.seed : (instanceSeed != 0U ? instanceSeed : 1U);
    for (const VFX::VfxParticleUpdateOp& op : program.particleUpdateOps) {
        if (op.type == Asset::ParticleModuleType::Gravity) {
            candidate.accelerationX += op.vecA.constant.x;
            candidate.accelerationY += op.vecA.constant.y;
            candidate.accelerationZ += op.vecA.constant.z;
        } else if (op.type == Asset::ParticleModuleType::Drag) {
            candidate.dragCoefficient += op.floatA.constant;
        } else {
            switch(op.type) {
            case Asset::ParticleModuleType::ColorOverLife: candidate.updateFlags |= kVfxGpuColorOverLife; break;
            case Asset::ParticleModuleType::SizeOverLife: candidate.updateFlags |= kVfxGpuSizeOverLife; break;
            case Asset::ParticleModuleType::RotationRate: candidate.updateFlags |= kVfxGpuRotationRate; break;
            case Asset::ParticleModuleType::CurlNoise:
                candidate.updateFlags |= kVfxGpuCurlNoise; candidate.curlStrength=op.floatA.constant;
                candidate.curlFrequency=op.floatB.constant; candidate.curlSpeed=op.floatC.constant; break;
            case Asset::ParticleModuleType::Wind:
                candidate.updateFlags |= kVfxGpuWind; candidate.windX=op.vecA.constant.x;
                candidate.windY=op.vecA.constant.y; candidate.windZ=op.vecA.constant.z;
                candidate.windTurbulence=op.floatA.constant; break;
            case Asset::ParticleModuleType::ObjectWake:
                candidate.updateFlags |= kVfxGpuObjectWake;
                candidate.wakeControls={std::clamp(op.floatA.constant,0.F,20.F),
                    std::clamp(op.floatB.constant,0.F,20.F),std::clamp(op.floatC.constant,0.F,100.F),0.F};
                break;
            case Asset::ParticleModuleType::FluidFlow:{
                candidate.updateFlags|=kVfxGpuFluidFlow;
                auto wind=op.vecA.constant;const float speed2=Math::LengthSquared(wind);
                if(speed2>400.F)wind=wind*(20.F/std::sqrt(speed2));
                candidate.fluidWindCoupling={wind.x,wind.y,wind.z,std::clamp(op.floatA.constant,0.F,20.F)};
                candidate.fluidControls={std::clamp(op.floatB.constant,-10.F,10.F),
                    std::clamp(op.floatC.constant,0.F,8.F),std::clamp(op.floatD.constant,0.F,20.F),0.F};
                break;
            }
            case Asset::ParticleModuleType::CollisionPlane:
            case Asset::ParticleModuleType::CollisionPhysics: {
                candidate.collisionMode=op.type==Asset::ParticleModuleType::CollisionPlane?1U:2U;
                candidate.collisionKill=op.intA!=0?1U:0U;
                candidate.collisionHasSize=VFX::HasVfxAttribute(program.attributeMask,VFX::VfxAttributeBit::Size)?1U:0U;
                candidate.collisionCoefficients={std::clamp(op.floatA.constant,0.F,1.F),
                    std::clamp(op.floatB.constant,0.F,1.F),std::max(0.F,op.floatC.constant),
                    std::clamp(op.floatD.constant,0.05F,1.F)};
                if(candidate.collisionMode==1U) {
                    candidate.collisionPlanePoint={op.vecA.constant.x,op.vecA.constant.y,op.vecA.constant.z,0.F};
                    auto n=op.vecB.constant;const float len=Math::LengthSquared(n);
                    n=len>1e-8F?n*(1.F/std::sqrt(len)):Math::Vector3{0.F,1.F,0.F};
                    candidate.collisionPlaneNormal={n.x,n.y,n.z,0.F};
                }
                break;
            }
            case Asset::ParticleModuleType::SpriteFlipbook:
                candidate.flipbookMode=op.intC==1 ? 3U : 2U;
                candidate.flipbookFrames=static_cast<std::uint32_t>(op.intA*op.intB); break;
            default: break;
            }
        }
    }
    if(VFX::ParseBuiltinFlipbook(program.renderers.front().texturePath)!=VFX::BuiltinFlipbook::None) {
        candidate.flipbookMode=1U;
        candidate.flipbookFrames=VFX::kBuiltinFlipbookGrid*VFX::kBuiltinFlipbookGrid;
    }
    if (!std::isfinite(candidate.accelerationX) ||
        !std::isfinite(candidate.accelerationY) ||
        !std::isfinite(candidate.accelerationZ) ||
        !std::isfinite(candidate.dragCoefficient) ||
        candidate.dragCoefficient < 0.0F) {
        return reject("Combined GPU VFX Gravity/Drag values overflow the finite simulation parameter range.");
    }

    if (spawnCount > program.maxParticles) {
        return reject("GPU VFX scheduled spawn count exceeds the emitter's configured capacity.");
    }
    if (!ApplyConstantGpuSpawn(program,candidate)) {
        // A failed constant probe may have written a prefix. Restore safe direct defaults;
        // the ordered immutable program supplies all birth values in the shader.
        VfxGpuSimulationParams defaults;
        candidate.spawnLifetimeSeconds=defaults.spawnLifetimeSeconds;
        candidate.spawnSizeX=defaults.spawnSizeX;candidate.spawnSizeY=defaults.spawnSizeY;
        candidate.spawnRotationRadians=defaults.spawnRotationRadians;
        candidate.spawnVelocityX=0.F;candidate.spawnVelocityY=0.F;candidate.spawnVelocityZ=0.F;
        candidate.spawnSpinRadiansPerSecond=0.F;
        candidate.spawnColorR=1.F;candidate.spawnColorG=1.F;candidate.spawnColorB=1.F;candidate.spawnColorA=1.F;
        candidate.spawnOpCount=static_cast<std::uint32_t>(program.particleSpawnOps.size());
    }
    candidate.spawnCount = spawnCount;
    outParams = candidate;
    if (outError != nullptr) {
        outError->clear();
    }
    return true;
}

bool ParticleRenderBridge::MigrateEmitterToGpu(
    VFX::VfxInstance& instance,
    const std::size_t emitterIndex,
    const std::uint64_t transferSerial,
    VfxGpuEmitterBuffers& gpuBuffers,
    std::string* const outError) {
    const auto reject = [outError](const char* const message) {
        if (outError != nullptr) {
            *outError = message;
        }
        return false;
    };
    if (outError != nullptr) {
        outError->clear();
    }
    if (transferSerial == 0U || !instance.IsInitialized() ||
        emitterIndex >= instance.GetEmitterCount()) {
        return reject("GPU migration requires an initialized instance, valid emitter, and non-zero transfer serial.");
    }
    std::string compatibilityError;
    if (!IsVfxGpuEmitterProgramCompatible(instance.GetProgram(emitterIndex), &compatibilityError)) {
        if (outError != nullptr) {
            *outError = std::move(compatibilityError);
        }
        return false;
    }
    const VFX::ParticleProgram& program = instance.GetProgram(emitterIndex);
    VfxGpuEventRoutes routes;
    if(!BuildVfxGpuEventRoutes(program,routes)||(routes.Enabled()!=gpuBuffers.HasEvents())||routes!=gpuBuffers.GetEventRoutes())
        return reject("GPU event resources must be preflighted before migration.");
    const bool fluid=std::ranges::any_of(program.particleUpdateOps,[](const auto& op){
        return op.type==Asset::ParticleModuleType::FluidFlow;});
    if(fluid!=gpuBuffers.HasFluid())return reject("GPU Fluid Flow resources must be preflighted before migration.");
    if (gpuBuffers.HasSeedState()) {
        return reject("GPU migration requires an unseeded resource set; refusing to overwrite GPU-owned particle state.");
    }
    if (program.maxParticles == 0U || program.maxParticles > kVfxGpuMaximumParticleCapacity ||
        !gpuBuffers.EnsureCapacity(static_cast<std::size_t>(program.maxParticles))) {
        return reject("GPU migration could not reserve the emitter's full particle capacity; CPU ownership was retained.");
    }
    if(!instance.CanReserveGpuCapacity(emitterIndex,gpuBuffers.GetCapacity()))
        return reject("GPU reservation exceeds the instance particle budget.");
    const auto& renderer=program.renderers.front();
    if(renderer.type==Asset::ParticleModuleType::RibbonRenderer){
        if(!gpuBuffers.EnsureRibbon(outError))return false;
    }else{
        if(renderer.blend==1&&!gpuBuffers.EnsureAlphaSort(outError))return false;
        if(renderer.lighting!=0&&!gpuBuffers.EnsureLighting(outError))return false;
    }
    if(!gpuBuffers.HasLifetimeTables()) {
        VfxGpuLifetimeTables tables;
        if(!BuildVfxGpuLifetimeTables(program,tables)||!gpuBuffers.UploadLifetimeTables(tables))
            return reject("GPU lifetime tables are invalid or unavailable; CPU ownership retained.");
    }
    if (!instance.BeginEmitterSimulationTransfer(
            emitterIndex, VFX::VfxSimulationOwner::Gpu, transferSerial)) {
        return reject("GPU migration could not acquire the emitter ownership transfer.");
    }

    const VFX::VfxEmitterState& cpuState = instance.GetEmitterState(emitterIndex);
    std::vector<VfxGpuParticleState> seed;
    if (!BuildGpuParticleSeedForAttributes(cpuState, program.attributeMask, seed, outError)) {
        (void)instance.AbortEmitterSimulationTransfer(emitterIndex, transferSerial);
        return false;
    }
    if (!gpuBuffers.UploadInitialState(seed, cpuState.nextId)) {
        (void)instance.AbortEmitterSimulationTransfer(emitterIndex, transferSerial);
        return reject("GPU particle buffer allocation or initial-state upload failed; CPU ownership was retained.");
    }
    if (!instance.CompleteEmitterSimulationTransfer(emitterIndex, transferSerial, true,gpuBuffers.GetCapacity())) {
        (void)instance.AbortEmitterSimulationTransfer(emitterIndex, transferSerial);
        return reject("GPU upload completed, but ownership commit failed; the emitter was not switched to GPU simulation.");
    }
    return true;
}


VfxGpuEmitterResourceStore::~VfxGpuEmitterResourceStore() { SetProfilingEnabled(false); }

void VfxGpuEmitterResourceStore::ClearProfileSlot(ProfileSlot& slot) noexcept {
    // Native desktop GL deletes query names safely after submitted commands.
    for (auto& pair : slot.pairs) {
        if (pair.begin.value) (void)m_device.DestroyQuery(pair.begin);
        if (pair.end.value) (void)m_device.DestroyQuery(pair.end);
    }
    slot = {};
}

void VfxGpuEmitterResourceStore::SetProfilingEnabled(bool enabled) noexcept {
    if (m_profiling == enabled) return;
    m_profiling = enabled;
    m_profile = {};
    if (!enabled) for (auto& slot : m_profileRing) ClearProfileSlot(slot);
}

void VfxGpuEmitterResourceStore::HarvestProfile() noexcept {
    for (auto& slot : m_profileRing) {
        if (slot.count == 0U) continue;
        bool pending = false;
        bool complete = slot.valid;
        double nanoseconds = 0.0;
        for (std::size_t i=0; i<slot.count && complete; ++i) {
            RenderQueryResult begin{}, end{};
            const auto r0 = m_device.GetQueryResult(slot.pairs[i].begin,begin,false);
            const auto r1 = m_device.GetQueryResult(slot.pairs[i].end,end,false);
            if (r0 == RenderOperationResult::NotReady || r1 == RenderOperationResult::NotReady) {
                pending = true; break;
            }
            complete = r0 == RenderOperationResult::Success && r1 == RenderOperationResult::Success && end.value >= begin.value;
            if (complete) nanoseconds += static_cast<double>(end.value-begin.value);
        }
        if (pending) continue;
        if (slot.frame >= m_profile.resolvedFrame) {
            m_profile.resolvedFrame = slot.frame;
            m_profile.simulationMs = complete ? static_cast<float>(nanoseconds/1.e6) : -1.F;
            m_profile.timedDispatches = complete ? slot.count : 0U;
        }
        ClearProfileSlot(slot);
    }
}

VfxGpuEmitterResourceStore::Entry* VfxGpuEmitterResourceStore::FindEntry(
    const VFX::VfxHandle handle, const std::size_t emitterIndex) noexcept {
    const auto it = std::find_if(m_entries.begin(), m_entries.end(),
        [handle, emitterIndex](const Entry& entry) {
            return entry.handle == handle && entry.emitterIndex == emitterIndex;
        });
    return it != m_entries.end() ? &*it : nullptr;
}

const VfxGpuEmitterResourceStore::Entry* VfxGpuEmitterResourceStore::FindEntry(
    const VFX::VfxHandle handle, const std::size_t emitterIndex) const noexcept {
    const auto it = std::find_if(m_entries.begin(), m_entries.end(),
        [handle, emitterIndex](const Entry& entry) {
            return entry.handle == handle && entry.emitterIndex == emitterIndex;
        });
    return it != m_entries.end() ? &*it : nullptr;
}

bool VfxGpuEmitterResourceStore::MigrateEmitter(
    VFX::VfxWorld& world,
    const VFX::VfxHandle handle,
    const std::size_t emitterIndex,
    const std::uint64_t transferSerial,
    std::string* const outError) {
    if (outError != nullptr) {
        outError->clear();
    }
    if (!m_device.IsUsable()) {
        if (outError != nullptr) {
            *outError = "GPU VFX migration was rejected because the render device is unavailable; the emitter remains CPU-owned.";
        }
        return false;
    }
    VFX::VfxInstance* const instance = world.TryGetInstance(handle);
    if (!handle.IsValid() || instance == nullptr || emitterIndex >= instance->GetEmitterCount() ||
        transferSerial == 0U || FindEntry(handle, emitterIndex) != nullptr) {
        if (outError != nullptr) {
            *outError = "GPU resource ownership requires a live instance, valid emitter, non-zero serial, and no existing resource entry.";
        }
        return false;
    }

    std::string compatibilityError;
    if (!IsVfxGpuEmitterProgramCompatible(instance->GetProgram(emitterIndex), &compatibilityError)) {
        if (outError != nullptr) {
            *outError = std::move(compatibilityError);
        }
        return false;
    }

    Entry provisional;
    provisional.handle = handle;
    provisional.emitterIndex = emitterIndex;
    provisional.buffers = std::make_unique<VfxGpuEmitterBuffers>(m_device);
    provisional.simulation = std::make_unique<VfxGpuEmitterSimulation>(
        m_device, m_computeSystem, *provisional.buffers);
    const std::size_t requestedCapacity =
        static_cast<std::size_t>(instance->GetProgram(emitterIndex).maxParticles);
    if (requestedCapacity == 0U || requestedCapacity > kVfxGpuMaximumParticleCapacity) {
        if (outError != nullptr) {
            *outError = "Emitter particle capacity is outside the supported GPU buffer limit.";
        }
        return false;
    }
    const auto roundedCapacity=std::min(kVfxGpuMaximumParticleCapacity,std::bit_ceil(requestedCapacity));
    const auto totalCharge=world.GetBudgetParticleCount();
    const auto* sourceOwner=instance->GetSimulationOwnership().TryGet(emitterIndex);
    if(!sourceOwner||!sourceOwner->CanSimulateCpu())return false;
    const auto otherCharge=totalCharge-instance->GetEmitterState(emitterIndex).liveCount;
    const auto budget=world.GetEffectiveParticleBudget();
    std::size_t reserved=0U;
    for(const auto& entry:m_entries)if(entry.buffers)reserved+=entry.buffers->GetCapacity();
    if(otherCharge>budget||roundedCapacity>budget-otherCharge||
       reserved>budget||roundedCapacity>budget-reserved||
       !instance->CanReserveGpuCapacity(emitterIndex,roundedCapacity)){
        world.CountDeniedGpuReservation();
        if(outError)*outError="Combined CPU/GPU particle budget";
        return false;
    }
    const std::size_t initialCapacity = requestedCapacity;
    if (!provisional.simulation->Initialize(initialCapacity, outError)) {
        return false;
    }

    VfxGpuEventRoutes routes;
    if(!BuildVfxGpuEventRoutes(instance->GetProgram(emitterIndex),routes))return false;
    for(std::size_t i=0;i<instance->GetEmitterCount();++i)for(const auto& op:instance->GetProgram(i).particleUpdateOps)
        if((op.type==Asset::ParticleModuleType::EventOnCollision||op.type==Asset::ParticleModuleType::EventOnDeath)&&
           op.targetEmitterIndex==emitterIndex){
            if(outError)*outError="Event recipients remain CPU-owned.";return false;
        }
    if(routes.Enabled()){
        const auto validTarget=[&](std::uint32_t target,std::uint32_t count){
            if(!count)return true;
            const auto* state=instance->GetSimulationOwnership().TryGet(target);
            return target<instance->GetEmitterCount()&&target!=emitterIndex&&state&&state->CanSimulateCpu();};
        if(!validTarget(routes.collisionTarget,routes.collisionCount)||!validTarget(routes.deathTarget,routes.deathCount)){
            if(outError)*outError="GPU event route requires a valid CPU receiver.";return false;
        }
        const auto eventSources=std::ranges::count_if(m_entries,[](const auto& e){return e.buffers&&e.buffers->HasEvents();});
        if(eventSources>=kVfxGpuEventSourcesPerWorld){
            if(outError)*outError="GPU event bridge world budget reached.";return false;
        }
        if(!provisional.simulation->EnableEvents(routes,outError))return false;
    }

    if(std::ranges::any_of(instance->GetProgram(emitterIndex).particleUpdateOps,[](const auto& op){
        return op.type==Asset::ParticleModuleType::FluidFlow;})){
        const auto fields=std::ranges::count_if(m_entries,[](const auto& e){return e.buffers&&e.buffers->HasFluid();});
        if(fields>=kVfxGpuFluidMaxSourcesPerWorld){
            if(outError)*outError="Resident GPU fluid field allocation budget reached.";return false;
        }
        if(!provisional.simulation->EnableFluid(outError))return false;
    }

    // GPU compute programs and persistent buffers must both be ready before CPU ownership
    // is paused and the seed upload is attempted.
    m_entries.push_back(std::move(provisional));
    Entry& retained = m_entries.back();
    if (!ParticleRenderBridge::MigrateEmitterToGpu(
            *instance, emitterIndex, transferSerial, *retained.buffers, outError)) {
        m_entries.pop_back();
        return false;
    }
    instance->SetEmitterBackendStatus(emitterIndex,"GPU (resident)");
    return true;
}

void VfxGpuEmitterResourceStore::TickWorld(VFX::VfxWorld& world,float dt,const VFX::VfxFrameView& view) {
    static_cast<void>(RetireInvalid(world));
    ProfileSlot* profileSlot = nullptr;
    if (m_profiling) {
        m_profile.observedFrame = m_worldFrame + 1U;
        m_profile.eventReadbackMs = 0.0;
        m_profile.eventReadbacks = m_profile.eventRecords = 0U;
        if (m_device.IsUsable() && m_device.GetBackendName().starts_with("OpenGL") &&
            m_device.GetCapabilities().timestampQueries == RenderFeatureSupport::Native) {
            HarvestProfile();
            auto& slot = m_profileRing[m_worldFrame % kProfileRingFrames];
            if (slot.count == 0U) { slot.frame = m_worldFrame + 1U; profileSlot = &slot; }
        }
    }
    world.Tick(dt,view,[&](VFX::VfxHandle handle,VFX::VfxInstance& instance,float step,
                          const VFX::VfxOwner& owner,float scale,std::span<const VFX::VfxColliderVolume> colliders) {
        for (std::size_t i=0;i<instance.GetEmitterCount();++i) {
            const auto& program=instance.GetProgram(i);
            if (!program.enabled) continue;
            auto* ownership=instance.GetSimulationOwnership().TryGet(i);
            if (!ownership) continue;
            if (ownership->CanSimulateCpu() && instance.NeedsEmitterBackendSelection(i)) {
                std::string reason;
                bool eventTarget=false;
                for (std::size_t j=0;j<instance.GetEmitterCount();++j) {
                    for (const auto& op:instance.GetProgram(j).particleUpdateOps) {
                        if ((op.type==Asset::ParticleModuleType::EventOnCollision ||
                             op.type==Asset::ParticleModuleType::EventOnDeath) &&
                            op.targetEmitterIndex==i) eventTarget=true;
                    }
                }
                std::size_t reserved=0U;
                for (const auto& e:m_entries) if (e.buffers) reserved+=e.buffers->GetCapacity();
                const std::size_t budget=world.GetEffectiveParticleBudget();
                const auto roundedCapacity=std::min(kVfxGpuMaximumParticleCapacity,
                    std::bit_ceil(static_cast<std::size_t>(program.maxParticles)));
                if (owner.qualityLevel==0U) reason="Compatibility profile";
                else if (eventTarget) reason="receives CPU sub-emission events";
                else if (reserved>budget || roundedCapacity>budget-reserved) {reason="GPU capacity budget";world.CountDeniedGpuReservation();}
                else if (!IsVfxGpuEmitterProgramCompatible(program,&reason)) {}
                else if (m_computeSystem.GetQueuedDispatchCount()!=0U) reason="compute queue busy";
                else {
                    auto serial=m_autoTransferSerial++;
                    if (serial==0U) serial=m_autoTransferSerial++;
                    (void)MigrateEmitter(world,handle,i,serial,&reason);
                }
                ownership=instance.GetSimulationOwnership().TryGet(i);
                if (!ownership || !ownership->CanSimulateGpu()) {
                    instance.SetEmitterBackendStatus(i,"CPU fallback: "+(reason.empty()?std::string("GPU setup failed"):reason));
                    AE_INFO("VFX emitter {}: {}",program.emitterName,instance.GetEmitterBackendStatus(i));
                    continue;
                }
                AE_INFO("VFX emitter {}: GPU resident simulation",program.emitterName);
            }
            if (!ownership->CanSimulateGpu()) continue;
            auto* simulation=TryGetSimulation(handle,i);
            // Submit every real CPU-clock substep. Parameter ring and buffer roles must not
            // be reused across unsubmitted dispatches; never advance from render-only views.
            auto commands=m_device.CreateCommandBuffer();
            std::string error;
            ProfilePair* stamp = nullptr;
            if (commands && simulation && profileSlot && profileSlot->valid) {
                if (profileSlot->count == kProfileMaxDispatches) profileSlot->valid = false;
                else {
                    auto& pair = profileSlot->pairs[profileSlot->count++];
                    if (m_device.CreateQuery(RenderQueryKind::Timestamp,pair.begin) == RenderOperationResult::Success &&
                        m_device.CreateQuery(RenderQueryKind::Timestamp,pair.end) == RenderOperationResult::Success &&
                        commands->WriteTimestamp(pair.begin) == RenderOperationResult::Recorded) stamp = &pair;
                    else profileSlot->valid = false;
                }
            }
            if (!commands || !simulation || !simulation->StepScheduled(*commands,instance,i,step,scale,&error,&owner,colliders)) {
                if (profileSlot) profileSlot->valid = false;
                instance.FailGpuEmitter(i,"GPU unavailable: "+(error.empty()?std::string("dispatch failed"):error));
                AE_WARNING("VFX resident emitter {} failed closed: {}",program.emitterName,error);
                continue;
            }
            if (stamp && commands->WriteTimestamp(stamp->end) != RenderOperationResult::Recorded) profileSlot->valid = false;
            m_device.Submit(std::move(commands));
            instance.SetGpuFluidCells(i,simulation->GetActiveFluidCellCount());
            auto* buffers=TryGetBuffers(handle,i);
            if(buffers&&buffers->HasEvents()){
                std::vector<VFX::VfxSubEmitEvent> events;
                const auto started = m_profiling ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                const bool drained = buffers->DrainEvents(events);
                if (m_profiling) {
                    m_profile.eventReadbackMs += std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
                    ++m_profile.eventReadbacks;
                    m_profile.eventRecords += events.size();
                }
                if(!drained||!instance.QueueGpuSubEmits(i,events)){
                    instance.FailGpuEmitter(i,"GPU unavailable: event bridge failed");
                    AE_WARNING("VFX resident event source {} failed closed",program.emitterName);
                }
            }
        }
    });
    if (profileSlot && profileSlot->count == 0U && m_profile.resolvedFrame != 0U) {
        m_profile.simulationMs = -1.F; m_profile.timedDispatches = 0U;
        m_profile.resolvedFrame = m_worldFrame + 1U;
    }
    static_cast<void>(SynchronizeCompletedEmitters(world,++m_worldFrame));
    static_cast<void>(RetireInvalid(world));
}

void VfxGpuEmitterResourceStore::AppendWorldDrawBatches(const VFX::VfxWorld& world,VfxDrawList& drawList) {
    std::vector<VFX::VfxActiveInstanceRef> active;
    world.CollectActiveInstances(active);
    for (const auto& ref:active) {
        if (!ref.instance || !ref.instance->IsInitialized()) continue;
        for (std::size_t i=0;i<ref.instance->GetEmitterCount();++i) {
            const auto* ownership=ref.instance->GetSimulationOwnership().TryGet(i);
            if (!ownership || !ownership->CanSimulateGpu()) continue;
            auto* simulation=TryGetSimulation(ref.handle,i);
            if(!simulation)continue;
            const auto& program=ref.instance->GetProgram(i);
            if(program.renderers.size()!=1U)continue;
            const auto& desc=program.renderers.front();
            if(desc.type==Asset::ParticleModuleType::RibbonRenderer){
                VfxGpuRibbonBatch ribbon;
                if(!ParticleRenderBridge::BuildGpuSpriteAppearance(*ref.instance,i,ref.attachEntityKey,ribbon.appearance,true))continue;
                const auto& parameters=ref.instance->GetParameters();
                ribbon.width=VFX::EvaluateCompiledFloatInput(desc.width,0.F,nullptr,program.curveTables,parameters);
                ribbon.tileLength=VFX::EvaluateCompiledFloatInput(desc.tileLength,0.F,nullptr,program.curveTables,parameters);
                ribbon.trailLength=static_cast<std::uint32_t>(std::max(desc.trailLength,2));
                static_cast<void>(simulation->AppendRibbonBatch(drawList,std::move(ribbon)));
            }else{
                VfxSpriteBatch appearance;
                if(ParticleRenderBridge::BuildGpuSpriteAppearance(*ref.instance,i,ref.attachEntityKey,appearance))
                    static_cast<void>(simulation->AppendDrawBatch(drawList,std::move(appearance)));
            }
        }
    }
}

VfxGpuEmitterBuffers* VfxGpuEmitterResourceStore::TryGetBuffers(
    const VFX::VfxHandle handle, const std::size_t emitterIndex) noexcept {
    Entry* const entry = FindEntry(handle, emitterIndex);
    return entry != nullptr && !entry->retireRequested ? entry->buffers.get() : nullptr;
}

const VfxGpuEmitterBuffers* VfxGpuEmitterResourceStore::TryGetBuffers(
    const VFX::VfxHandle handle, const std::size_t emitterIndex) const noexcept {
    const Entry* const entry = FindEntry(handle, emitterIndex);
    return entry != nullptr && !entry->retireRequested ? entry->buffers.get() : nullptr;
}

VfxGpuEmitterSimulation* VfxGpuEmitterResourceStore::TryGetSimulation(
    const VFX::VfxHandle handle, const std::size_t emitterIndex) noexcept {
    Entry* const entry = FindEntry(handle, emitterIndex);
    return entry != nullptr && !entry->retireRequested ? entry->simulation.get() : nullptr;
}

const VfxGpuEmitterSimulation* VfxGpuEmitterResourceStore::TryGetSimulation(
    const VFX::VfxHandle handle, const std::size_t emitterIndex) const noexcept {
    const Entry* const entry = FindEntry(handle, emitterIndex);
    return entry != nullptr && !entry->retireRequested ? entry->simulation.get() : nullptr;
}

std::size_t VfxGpuEmitterResourceStore::RetireInstance(const VFX::VfxHandle handle) noexcept {
    for (Entry& entry : m_entries) {
        if (entry.handle == handle) {
            entry.retireRequested = true;
        }
    }
    const std::size_t previousSize = m_entries.size();
    std::erase_if(m_entries, [](const Entry& entry) {
        if (!entry.retireRequested) {
            return false;
        }
        // One lease is owned by VfxGpuEmitterBuffers and one temporary copy is made here.
        // Additional references belong to in-flight command buffers or frame draw lists.
        const std::shared_ptr<void> lease = entry.buffers->GetResourceLease();
        return !lease || lease.use_count() <= 2;
    });
    return previousSize - m_entries.size();
}

std::size_t VfxGpuEmitterResourceStore::SynchronizeCompletedEmitters(
    VFX::VfxWorld& world, const std::uint64_t frameNumber) noexcept {
    // A lost/unusable device cannot provide trustworthy counters. Never attempt a cold
    // readback against invalid backend state; RetireInvalid applies the explicit loss policy.
    if (!m_device.IsUsable()) {
        return 0U;
    }
    constexpr std::uint64_t kCompletionReadbackIntervalFrames = 8U;
    std::size_t synchronized = 0U;
    for (Entry& entry : m_entries) {
        if (entry.retireRequested || entry.simulation == nullptr || entry.buffers == nullptr) {
            continue;
        }
        VFX::VfxInstance* const instance = world.TryGetInstance(entry.handle);
        if (instance == nullptr || entry.emitterIndex >= instance->GetEmitterCount() ||
            !entry.simulation->NeedsCompletionReadback(*instance, entry.emitterIndex)) {
            continue;
        }
        if (entry.hasCompletionReadbackFrame && frameNumber >= entry.lastCompletionReadbackFrame &&
            frameNumber - entry.lastCompletionReadbackFrame < kCompletionReadbackIntervalFrames) {
            continue;
        }

        VfxGpuParticleCounters counters{};
        const BufferHandle counterBuffer = entry.simulation->GetCounterBuffer();
        if (counterBuffer == kInvalidBufferHandle ||
            !m_device.ReadbackBuffer(counterBuffer,
                std::span<std::byte>{reinterpret_cast<std::byte*>(&counters), sizeof(counters)}) ||
            counters.liveCount > entry.simulation->GetCapacity()) {
            continue;
        }
        if (instance->UpdateGpuEmitterLiveCount(
                entry.emitterIndex, counters.liveCount, true)) {
            entry.lastCompletionReadbackFrame = frameNumber;
            entry.hasCompletionReadbackFrame = true;
            ++synchronized;
        }
    }
    return synchronized;
}

std::size_t VfxGpuEmitterResourceStore::RetireInvalid(VFX::VfxWorld& world) noexcept {
    const bool deviceAvailable = m_device.IsUsable();
    for (Entry& entry : m_entries) {
        VFX::VfxInstance* const instance = world.TryGetInstance(entry.handle);
        if (instance == nullptr || entry.emitterIndex >= instance->GetEmitterCount()) {
            entry.retireRequested = true;
            continue;
        }
        const VFX::VfxEmitterOwnership* const ownership =
            instance->GetSimulationOwnership().TryGet(entry.emitterIndex);
        if (!deviceAvailable) {
            // The current GPU ABI has no complete GPU->CPU snapshot path. Continuing to expose
            // stale CPU arrays would be incorrect, while retaining GPU ownership would keep the
            // instance alive forever. Fail closed: retire this emitter's particles and resources.
            if (ownership != nullptr && ownership->CanSimulateGpu()) {
                instance->FailGpuEmitter(entry.emitterIndex,"GPU unavailable: device lost");
                AE_WARNING("VFX GPU emitter {} on instance {} was retired after render-device loss; live GPU particles could not be recovered.",
                           entry.emitterIndex, entry.handle.index);
            }
            entry.retireRequested = true;
            continue;
        }
        if (ownership == nullptr) {
            entry.retireRequested = true;
            continue;
        }
        // A pending transfer may still need the current resource set for rollback or
        // synchronization. Keep it until the transition reaches a stable state.
        if (ownership->phase == VFX::VfxOwnershipPhase::TransferPending) {
            continue;
        }
        if (!ownership->CanSimulateGpu()) {
            entry.retireRequested = true;
        }
    }

    const std::size_t previousSize = m_entries.size();
    std::erase_if(m_entries, [](const Entry& entry) {
        if (!entry.retireRequested) {
            return false;
        }
        const std::shared_ptr<void> lease = entry.buffers->GetResourceLease();
        return !lease || lease.use_count() <= 2;
    });
    return previousSize - m_entries.size();
}

bool ParticleRenderBridge::BuildGpuSpriteAppearance(
    const VFX::VfxInstance& instance,
    const std::size_t emitterIndex,
    const std::uint64_t attachEntityKey,
    VfxSpriteBatch& outAppearance,const bool ribbon) {
    if (!instance.IsInitialized() || emitterIndex >= instance.GetEmitterCount()) {
        return false;
    }
    const VFX::ParticleProgram& program = instance.GetProgram(emitterIndex);
    const auto renderer = std::find_if(program.renderers.begin(), program.renderers.end(),
        [ribbon](const VFX::VfxRendererDesc& desc) {
            return desc.type==(ribbon?Asset::ParticleModuleType::RibbonRenderer:Asset::ParticleModuleType::SpriteRenderer);
        });
    if (renderer == program.renderers.end()) {
        return false;
    }

    const VFX::VfxRendererDesc& desc = *renderer;
    const auto& parameters = instance.GetParameters();
    constexpr float sampleAge = 0.0F;
    VfxSpriteBatch candidate;
    candidate.facing = std::clamp(desc.facing, 0, 3);
    candidate.blend = std::clamp(desc.blend, 0, 2);
    candidate.rows = std::max(desc.rows, 1);
    candidate.cols = std::max(desc.cols, 1);
    candidate.frameBlend = desc.frameBlend != 0 ? 1 : 0;
    candidate.lighting = std::clamp(desc.lighting,0,3);
    const auto volumeValue=[&](const VFX::VfxCompiledFloatInput& input,float fallback,float lo,float hi){
        const auto value=VFX::EvaluateCompiledFloatInput(input,sampleAge,nullptr,program.curveTables,parameters);
        return std::isfinite(value)?std::clamp(value,lo,hi):fallback;
    };
    candidate.volumeDensity=volumeValue(desc.volumeDensity,1.6F,0.F,8.F);
    candidate.volumeAnisotropy=volumeValue(desc.volumeAnisotropy,0.25F,-0.8F,0.8F);
    candidate.volumeShadowStrength=volumeValue(desc.volumeShadowStrength,0.85F,0.F,1.F);
    candidate.stretchScale = std::max(0.0F, VFX::EvaluateCompiledFloatInput(
        desc.stretchScale, sampleAge, nullptr, program.curveTables, parameters));
    candidate.alphaCutoff = std::clamp(VFX::EvaluateCompiledFloatInput(
        desc.alphaCutoff, sampleAge, nullptr, program.curveTables, parameters), 0.0F, 1.0F);
    candidate.softDistance = std::max(0.0F, VFX::EvaluateCompiledFloatInput(
        desc.softDistance, sampleAge, nullptr, program.curveTables, parameters));
    candidate.cameraFadeNear = std::max(0.0F, VFX::EvaluateCompiledFloatInput(
        desc.cameraFadeNear, sampleAge, nullptr, program.curveTables, parameters));
    candidate.cameraFadeFar = std::max(0.0F, VFX::EvaluateCompiledFloatInput(
        desc.cameraFadeFar, sampleAge, nullptr, program.curveTables, parameters));
    candidate.emissive = std::max(0.0F, VFX::EvaluateCompiledFloatInput(
        desc.emissive, sampleAge, nullptr, program.curveTables, parameters));
    Math::Vector3 axis = VFX::EvaluateCompiledVectorInput(desc.axis, nullptr, parameters);
    if (!Math::IsFinite(axis) || Math::LengthSquared(axis) < 1.0e-8F) {
        axis = Math::Vector3{0.0F, 1.0F, 0.0F};
    } else {
        axis = Math::Normalize(axis);
    }
    candidate.axis = axis;
    candidate.texturePath = desc.texturePath;
    if(VFX::ParseBuiltinFlipbook(candidate.texturePath)!=VFX::BuiltinFlipbook::None) {
        candidate.rows=candidate.cols=VFX::kBuiltinFlipbookGrid;
    }
    candidate.materialPath = desc.materialPath;
    candidate.attachEntityKey = attachEntityKey;
    if(ribbon){candidate.facing=0;candidate.rows=candidate.cols=1;candidate.frameBlend=0;candidate.lighting=0;}
    outAppearance = std::move(candidate);
    return true;
}

ParticleRenderSnapshot ParticleRenderBridge::Extract(
    const Scene::ParticleRuntime& runtime, const std::size_t maximumItems) {
    ParticleRenderSnapshot snapshot;
    if (maximumItems == 0U) {
        snapshot.truncated = runtime.GetInstanceCount() != 0U;
        return snapshot;
    }

    const Scene::ParticleRuntimeSnapshot runtimeSnapshot = runtime.GetSnapshot();
    for (const Scene::ParticleRuntimeInstanceSnapshot& instance : runtimeSnapshot.instances) {
        if (!instance.enabled) {
            continue;
        }
        const std::optional<Scene::ParticleStateSnapshot> particleSnapshot =
            runtime.GetParticleSnapshot(instance.entity);
        if (!particleSnapshot.has_value()) {
            continue;
        }
        snapshot.sourceParticleCount += particleSnapshot->particles.size();
        for (const Scene::ParticleState& particle : particleSnapshot->particles) {
            if (snapshot.items.size() >= maximumItems) {
                snapshot.truncated = true;
                continue;
            }
            snapshot.items.push_back({instance.entity, particle.position, particle.remainingLifetimeSeconds,
                                      particle.position.z, particle.sequence});
        }
    }
    if (snapshot.sourceParticleCount > snapshot.items.size()) {
        snapshot.truncated = true;
    }
    return snapshot;
}

void ParticleRenderBridge::ExtractVfx(
    const VFX::VfxWorld& world,
    VfxDrawList& outDrawList,
    const Math::Vector3& cameraPosition,
    const Math::Vector3& cameraForward,
    const std::size_t maxInstances) {
    outDrawList.Clear();

    std::vector<VFX::VfxActiveInstanceRef> activeRefs;
    world.CollectActiveInstances(activeRefs);
    if (activeRefs.empty()) {
        return;
    }

    Math::Vector3 safeForward{0.0F, 0.0F, -1.0F};
    const bool hasValidForward = Math::IsFinite(cameraForward) &&
                                 Math::LengthSquared(cameraForward) > 1.0e-8F;
    if (hasValidForward) {
        safeForward = Math::Normalize(cameraForward);
    }
    const Math::Vector3 safeCameraPos =
        Math::IsFinite(cameraPosition) ? cameraPosition : Math::Vector3{};
    constexpr float kDegToRad = 3.14159265358979323846F / 180.0F;

    struct RankedHeat {
        VfxHeatInstance candidate;
        float angularDistance{};
        float distanceSquared{};
    };
    const auto heatLess = [](const RankedHeat& a, const RankedHeat& b) {
        const auto key=[](const RankedHeat& h) {
            const auto& c=h.candidate;
            return std::tuple{h.angularDistance,h.distanceSquared,c.position.x,c.position.y,c.position.z,
                              c.radius,c.intensity,c.turbulence,c.phase,c.opacity,c.softDistance};
        };
        return key(a)<key(b);
    };
    std::vector<RankedHeat> heatHeap;
    const auto retainHeat = [&](const VfxHeatInstance& candidate) {
        const auto relative=candidate.position-safeCameraPos;
        const float distanceSquared=Math::LengthSquared(relative);
        if (!std::isfinite(distanceSquared)) return;
        float angularDistance=0.0F;
        if (hasValidForward) {
            const float depth=Math::Dot(relative,safeForward);
            const float radial=std::sqrt(std::max(0.0F,distanceSquared-depth*depth));
            // A large radius near the axis can overlap the view even if its center does not.
            // Projection/aspect are unavailable here; final frustum rejection is in the renderer.
            const float reach=depth+candidate.radius;
            angularDistance=reach>0.0F
                ? std::max(0.0F,radial-candidate.radius)/std::max(0.02F,reach)
                : std::numeric_limits<float>::max();
        }
        const RankedHeat ranked{candidate,angularDistance,distanceSquared};
        if (heatHeap.size()<kMaximumVfxHeatCandidatesPerFrame) {
            heatHeap.push_back(ranked);
            std::push_heap(heatHeap.begin(),heatHeap.end(),heatLess);
        } else {
            ++outDrawList.stats.heatCandidatesTruncated;
            if (heatLess(ranked,heatHeap.front())) {
                std::pop_heap(heatHeap.begin(),heatHeap.end(),heatLess);
                heatHeap.back()=ranked;
                std::push_heap(heatHeap.begin(),heatHeap.end(),heatLess);
            }
        }
    };

    struct RankedArc {
        VfxArcGeometryDesc geometry;
        bool beam{};
        std::string_view texture,material;
        std::uint64_t attach{};
        std::int32_t blend{};
        float emissive{},softDistance{},rank{},distance{};
        std::uint64_t sequence{};
    };
    const auto quality=std::min<std::uint8_t>(world.GetQualityLevel(),2U);
    constexpr std::array<std::size_t,3> arcCaps{24U,40U,64U};
    constexpr std::array<int,3> segmentCaps{24,48,72};
    std::uint64_t arcSequence=0;
    std::vector<RankedArc> arcHeap;
    arcHeap.reserve(arcCaps[quality]);
    const auto arcLess=[](const RankedArc& a,const RankedArc& b){return std::tuple{a.rank,a.distance,a.sequence}<std::tuple{b.rank,b.distance,b.sequence};};
    const auto retainArc=[&](RankedArc arc) {
        const auto midpoint=arc.beam
            ? arc.geometry.center+Math::RotateVector(arc.geometry.frameRotation,Math::Normalize(arc.geometry.axis))*arc.geometry.radius*0.5F
            : arc.geometry.center;
        const auto delta=midpoint-safeCameraPos;
        arc.distance=Math::LengthSquared(delta);
        if(!std::isfinite(arc.distance))return;
        const float depth=Math::Dot(delta,safeForward),r=(arc.beam?arc.geometry.radius*0.5F:arc.geometry.radius)+arc.geometry.width;
        const float radial=std::sqrt(std::max(0.F,arc.distance-depth*depth));
        const float reach=depth+r;
        arc.rank=hasValidForward?(reach>0.F?std::max(0.F,radial-r)/std::max(0.02F,reach):std::numeric_limits<float>::max()):0.F;
        arc.sequence=arcSequence++;
        if(arcHeap.size()<arcCaps[quality]) {arcHeap.push_back(arc);std::push_heap(arcHeap.begin(),arcHeap.end(),arcLess);}
        else if(arcLess(arc,arcHeap.front())) {std::pop_heap(arcHeap.begin(),arcHeap.end(),arcLess);arcHeap.back()=arc;std::push_heap(arcHeap.begin(),arcHeap.end(),arcLess);}
    };

    for (const VFX::VfxActiveInstanceRef& activeRef : activeRefs) {
        if (activeRef.instance == nullptr || !activeRef.instance->IsInitialized()) {
            continue;
        }
        const VFX::VfxInstance& inst = *activeRef.instance;
        const VFX::VfxOwner owner = activeRef.owner != nullptr ? *activeRef.owner : VFX::VfxOwner{};
        Math::Quaternion ownerRotation{};
        if (!Math::TryNormalize(owner.rotation, ownerRotation)) {
            ownerRotation = Math::Quaternion{};
        }
        const Math::Vector3 ownerPosition =
            Math::IsFinite(owner.position) ? owner.position : Math::Vector3{};

        const std::vector<VFX::VfxParameterValue>& parameters = inst.GetParameters();
        const float duration = std::max(inst.GetDuration(), 1.0e-4F);
        const std::size_t emitterCount = inst.GetEmitterCount();

        for (std::size_t emitterIdx = 0U; emitterIdx < emitterCount; ++emitterIdx) {
            const VFX::ParticleProgram& program = inst.GetProgram(emitterIdx);
            const VFX::VfxEmitterOwnership* const ownership =
                inst.GetSimulationOwnership().TryGet(emitterIdx);
            // This bridge only extracts CPU-resident particle arrays. Pending transfers and GPU-owned
            // emitters must never leak stale CPU data into sprite, ribbon, mesh, or light batches.
            if (ownership == nullptr || !ownership->CanSimulateCpu()) {
                continue;
            }
            const VFX::VfxEmitterState& state = inst.GetEmitterState(emitterIdx);
            if (!program.enabled || state.liveCount == 0U || program.renderers.empty()) {
                continue;
            }

            const float emitterNormAge = std::clamp(state.emitterAge / duration, 0.0F, 1.0F);
            const VFX::VfxAttributeMask mask = program.attributeMask;
            const bool hasPos = VFX::HasVfxAttribute(mask, VFX::VfxAttributeBit::Position);
            const bool hasVel = VFX::HasVfxAttribute(mask, VFX::VfxAttributeBit::Velocity);
            const bool hasCol = VFX::HasVfxAttribute(mask, VFX::VfxAttributeBit::Color);
            const bool hasSize = VFX::HasVfxAttribute(mask, VFX::VfxAttributeBit::Size);
            const bool hasRot = VFX::HasVfxAttribute(mask, VFX::VfxAttributeBit::Rotation);
            const bool hasFrame = VFX::HasVfxAttribute(mask, VFX::VfxAttributeBit::Frame);
            const bool isLocalSpace = program.space == Asset::ParticleSimSpace::Local;

            for (const VFX::VfxRendererDesc& rendererDesc : program.renderers) {
                if (rendererDesc.type==Asset::ParticleModuleType::ArcRenderer ||
                    rendererDesc.type==Asset::ParticleModuleType::BeamRenderer) {
                    if(!hasPos) continue;
                    for(std::size_t i=0;i<state.liveCount;++i) {
                        const float age=state.lifetime[i]>1e-6F?std::clamp(state.age[i]/state.lifetime[i],0.F,1.F):1.F;
                        Math::Random rng(VFX::HashVfxSeed(state.seed[i],rendererDesc.moduleId),static_cast<std::uint64_t>(emitterIdx));
                        const auto f=[&](const VFX::VfxCompiledFloatInput& in){return VFX::EvaluateCompiledFloatInput(in,age,&rng,program.curveTables,parameters);};
                        RankedArc a;
                        a.beam=rendererDesc.type==Asset::ParticleModuleType::BeamRenderer;
                        a.geometry.center={state.posX[i],state.posY[i],state.posZ[i]};
                        a.geometry.axis=VFX::EvaluateCompiledVectorInput(rendererDesc.axis,&rng,parameters);
                        if(isLocalSpace){
                            a.geometry.center=ownerPosition+Math::RotateVector(ownerRotation,a.geometry.center);
                            if (rendererDesc.arcAxisSpace == 1) {
                                a.geometry.frameRotation = ownerRotation;
                            } else {
                                a.geometry.axis = Math::RotateVector(ownerRotation,a.geometry.axis);
                            }
                        } else if (rendererDesc.arcAxisSpace == 1 &&
                                   VFX::HasVfxAttribute(mask, VFX::VfxAttributeBit::SpawnOrientation) &&
                                   i < state.spawnOrientation.size()) {
                            a.geometry.frameRotation = state.spawnOrientation[i];
                        }
                        a.geometry.radius=f(rendererDesc.radius);a.geometry.width=f(rendererDesc.width);
                        a.geometry.arcDegrees=a.beam?360.F:f(rendererDesc.arcDegrees);a.geometry.noise=f(rendererDesc.arcNoise);
                        a.geometry.noisePhase=state.age[i]*f(rendererDesc.arcNoiseSpeed);
                        a.geometry.rotationDegrees=hasRot?state.rotation[i]:0.F;
                        a.geometry.tint=hasCol?Math::Vector3{state.colR[i],state.colG[i],state.colB[i]}:Math::Vector3{1,1,1};
                        a.geometry.alpha=hasCol?state.colA[i]:1.F;
                        a.geometry.coreTint=VFX::EvaluateCompiledVectorInput(rendererDesc.arcCoreTint,&rng,parameters);
                        // Three beam strips share the same tessellation budget as an arc.
                        a.geometry.segments=std::min(rendererDesc.arcSegments,a.beam?segmentCaps[quality]/3:segmentCaps[quality]);
                        a.texture=rendererDesc.texturePath;a.material=rendererDesc.materialPath;a.attach=activeRef.attachEntityKey;
                        a.blend=rendererDesc.blend;a.emissive=std::clamp(f(rendererDesc.emissive),0.F,12.F);a.softDistance=std::clamp(f(rendererDesc.softDistance),0.F,2.F);
                        if(!Math::IsFinite(a.geometry.center)||!Math::IsFinite(a.geometry.axis)||!std::isfinite(a.geometry.radius)||!std::isfinite(a.geometry.width)||!std::isfinite(a.geometry.alpha)||!std::isfinite(a.geometry.arcDegrees)||!std::isfinite(a.emissive)||!std::isfinite(a.softDistance)||a.geometry.radius<=0||a.geometry.width<=0||a.geometry.alpha<=0||a.geometry.arcDegrees==0)continue;
                        if(Math::LengthSquared(a.geometry.axis)<=1e-8F) continue;
                        a.geometry.radius=std::min(a.geometry.radius,30.F);a.geometry.width=std::min(a.geometry.width,6.F);
                        retainArc(a);
                    }
                    continue;
                }
                if (rendererDesc.type == Asset::ParticleModuleType::RibbonRenderer) {
                    if (state.liveCount < 2U || !hasPos) {
                        continue;
                    }
                    const float ribbonWidth = std::max(
                        0.01F, VFX::EvaluateCompiledFloatInput(
                                   rendererDesc.width, emitterNormAge, nullptr, program.curveTables, parameters));
                    const float tileLen = std::max(
                        0.05F, VFX::EvaluateCompiledFloatInput(
                                   rendererDesc.tileLength, emitterNormAge, nullptr, program.curveTables, parameters));
                    const std::size_t maxTrail =
                        static_cast<std::size_t>(std::max(rendererDesc.trailLength, 2));
                    std::vector<std::size_t> order(state.liveCount);
                    for (std::size_t k = 0U; k < state.liveCount; ++k) {
                        order[k] = k;
                    }
                    std::sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b) {
                        return state.id[a] < state.id[b];
                    });
                    if (order.size() > maxTrail) {
                        order.erase(order.begin(),
                                    order.begin() + static_cast<std::ptrdiff_t>(order.size() - maxTrail));
                    }

                    VfxRibbonBatch ribbon;
                    ribbon.connectedTrail=true;
                    ribbon.blend = std::clamp(rendererDesc.blend, 0, 2);
                    ribbon.alphaCutoff = std::clamp(
                        VFX::EvaluateCompiledFloatInput(
                            rendererDesc.alphaCutoff, emitterNormAge, nullptr, program.curveTables, parameters),
                        0.0F, 1.0F);
                    ribbon.softDistance = std::max(
                        0.0F, VFX::EvaluateCompiledFloatInput(
                                  rendererDesc.softDistance, emitterNormAge, nullptr, program.curveTables, parameters));
                    ribbon.cameraFadeNear = std::max(
                        0.0F, VFX::EvaluateCompiledFloatInput(
                                  rendererDesc.cameraFadeNear, emitterNormAge, nullptr, program.curveTables, parameters));
                    ribbon.cameraFadeFar = std::max(
                        0.0F, VFX::EvaluateCompiledFloatInput(
                                  rendererDesc.cameraFadeFar, emitterNormAge, nullptr, program.curveTables, parameters));
                    ribbon.emissive = std::max(
                        0.0F, VFX::EvaluateCompiledFloatInput(
                                  rendererDesc.emissive, emitterNormAge, nullptr, program.curveTables, parameters));
                    ribbon.texturePath = rendererDesc.texturePath;
                    ribbon.materialPath = rendererDesc.materialPath;
                    ribbon.attachEntityKey = activeRef.attachEntityKey;

                    const auto worldPosOf = [&](const std::size_t idx) {
                        Math::Vector3 p{state.posX[idx], state.posY[idx], state.posZ[idx]};
                        if (isLocalSpace) {
                            p = ownerPosition + Math::RotateVector(ownerRotation, p);
                        }
                        return p;
                    };
                    float accumDist = 0.0F;
                    for (std::size_t k = 0U; k + 1U < order.size(); ++k) {
                        const std::size_t i0 = order[k];
                        const std::size_t i1 = order[k + 1U];
                        const Math::Vector3 p0 = worldPosOf(i0);
                        const Math::Vector3 p1 = worldPosOf(i1);
                        if (!Math::IsFinite(p0) || !Math::IsFinite(p1)) {
                            continue;
                        }
                        const Math::Vector3 seg = p1 - p0;
                        const float segLen = Math::Length(seg);
                        if (segLen <= 1.0e-5F) {
                            continue;
                        }
                        const Math::Vector3 tangent = seg * (1.0F / segLen);
                        const Math::Vector3 toCam = safeCameraPos - ((p0 + p1) * 0.5F);
                        const Math::Vector3 viewDir =
                            Math::LengthSquared(toCam) > 1.0e-6F ? Math::Normalize(toCam) : -safeForward;
                        Math::Vector3 side = Math::Cross(tangent, viewDir);
                        side = Math::LengthSquared(side) > 1.0e-6F
                                   ? Math::Normalize(side)
                                   : Math::Vector3{1.0F, 0.0F, 0.0F};
                        const float halfW0 = (hasSize ? std::max(0.01F, state.sizeX[i0]) : 1.0F) *
                                             ribbonWidth * 0.5F;
                        const float halfW1 = (hasSize ? std::max(0.01F, state.sizeX[i1]) : 1.0F) *
                                             ribbonWidth * 0.5F;
                        const float u0 = accumDist / tileLen;
                        accumDist += segLen;
                        const float u1 = accumDist / tileLen;

                        const auto makeVtx = [&](const Math::Vector3& pos, const float u, const float v,
                                                 const std::size_t srcIdx) {
                            VfxSpriteFallbackVertex vtx{};
                            vtx.position = pos;
                            vtx.uv = Math::Vector2{u, v};
                            vtx.red = hasCol ? state.colR[srcIdx] : 1.0F;
                            vtx.green = hasCol ? state.colG[srcIdx] : 1.0F;
                            vtx.blue = hasCol ? state.colB[srcIdx] : 1.0F;
                            vtx.alpha = hasCol ? state.colA[srcIdx] : 1.0F;
                            vtx.frame = hasFrame ? state.frame[srcIdx] : 0.0F;
                            return vtx;
                        };
                        const VfxSpriteFallbackVertex a = makeVtx(p0 - side * halfW0, u0, 0.0F, i0);
                        const VfxSpriteFallbackVertex b = makeVtx(p0 + side * halfW0, u0, 1.0F, i0);
                        const VfxSpriteFallbackVertex c = makeVtx(p1 + side * halfW1, u1, 1.0F, i1);
                        const VfxSpriteFallbackVertex d = makeVtx(p1 - side * halfW1, u1, 0.0F, i1);
                        ribbon.vertices.push_back(a);
                        ribbon.vertices.push_back(b);
                        ribbon.vertices.push_back(c);
                        ribbon.vertices.push_back(a);
                        ribbon.vertices.push_back(c);
                        ribbon.vertices.push_back(d);
                    }
                    if (!ribbon.vertices.empty()) {
                        outDrawList.stats.ribbonVerticesExtracted += ribbon.vertices.size();
                        ++outDrawList.stats.ribbonBatchesExtracted;
                        outDrawList.ribbonBatches.push_back(std::move(ribbon));
                    }
                    continue;
                }
                if (rendererDesc.type == Asset::ParticleModuleType::HeatDistortionRenderer) {
                    if (!hasPos) continue;
                    const auto value=[&](const VFX::VfxCompiledFloatInput& input){
                        return VFX::EvaluateCompiledFloatInput(input,emitterNormAge,nullptr,program.curveTables,parameters);
                    };
                    const float radius=value(rendererDesc.radius), intensity=value(rendererDesc.intensity);
                    const float turbulence=value(rendererDesc.heatTurbulence), speed=value(rendererDesc.heatSpeed);
                    const float softDistance=value(rendererDesc.softDistance);
                    if (!std::isfinite(radius) || !(radius>0.0F) || !std::isfinite(intensity) || !(intensity>0.0F) ||
                        !std::isfinite(turbulence) || !std::isfinite(speed) || !std::isfinite(softDistance)) continue;
                    for (std::size_t i=0; i<state.liveCount; ++i) {
                        Math::Vector3 position{state.posX[i],state.posY[i],state.posZ[i]};
                        if (isLocalSpace) position=ownerPosition+Math::RotateVector(ownerRotation,position);
                        const float alpha=hasCol?state.colA[i]:1.0F;
                        if (!Math::IsFinite(position) || !std::isfinite(alpha) || alpha<=0.0F) continue;
                        const float age=i<state.age.size()?state.age[i]:0.0F;
                        if (!std::isfinite(age)) continue;
                        const float phase=age*std::clamp(speed,0.0F,10.0F);
                        retainHeat(VfxHeatInstance{
                            position,std::clamp(radius,0.02F,5.0F),std::clamp(intensity,0.0F,20.0F),
                            std::clamp(turbulence,0.05F,12.0F),phase,std::clamp(alpha,0.0F,1.0F),
                            std::clamp(softDistance,0.0F,3.0F)});
                    }
                    continue;
                }
                if (rendererDesc.type == Asset::ParticleModuleType::LightRenderer) {
                    if (!hasPos) {
                        continue;
                    }
                    const float lightRange = VFX::EvaluateCompiledFloatInput(
                        rendererDesc.radius, emitterNormAge, nullptr, program.curveTables, parameters);
                    const float lightIntensity = VFX::EvaluateCompiledFloatInput(
                        rendererDesc.intensity, emitterNormAge, nullptr, program.curveTables, parameters);
                    if (!std::isfinite(lightRange) || lightRange <= 0.0F ||
                        !std::isfinite(lightIntensity) || lightIntensity <= 0.0F) {
                        continue;
                    }

                    const std::size_t remainingBudget =
                        outDrawList.stats.lightCandidatesExtracted < kMaximumVfxLightCandidatesPerFrame
                            ? (kMaximumVfxLightCandidatesPerFrame -
                               outDrawList.stats.lightCandidatesExtracted)
                            : 0U;
                    const std::size_t countToExtract = std::min(state.liveCount, remainingBudget);
                    if (state.liveCount > countToExtract) {
                        outDrawList.stats.lightCandidatesTruncated += state.liveCount - countToExtract;
                    }
                    for (std::size_t particleIndex = 0U; particleIndex < countToExtract; ++particleIndex) {
                        Math::Vector3 position{state.posX[particleIndex], state.posY[particleIndex],
                                               state.posZ[particleIndex]};
                        if (isLocalSpace) {
                            position = ownerPosition + Math::RotateVector(ownerRotation, position);
                        }
                        if (!Math::IsFinite(position)) {
                            continue;
                        }

                        Math::Vector3 color{1.0F, 1.0F, 1.0F};
                        float alpha = 1.0F;
                        if (hasCol) {
                            const float red = state.colR[particleIndex];
                            const float green = state.colG[particleIndex];
                            const float blue = state.colB[particleIndex];
                            alpha = state.colA[particleIndex];
                            if (!std::isfinite(red) || !std::isfinite(green) || !std::isfinite(blue) ||
                                !std::isfinite(alpha)) {
                                continue;
                            }
                            color = Math::Vector3{std::max(0.0F, red), std::max(0.0F, green),
                                                  std::max(0.0F, blue)};
                            alpha = std::clamp(alpha, 0.0F, 1.0F);
                        }
                        const float effectiveIntensity = lightIntensity * alpha;
                        if (effectiveIntensity <= 0.0F || !std::isfinite(effectiveIntensity)) {
                            continue;
                        }
                        outDrawList.lightCandidates.push_back(
                            VfxLightInstance{position, color, effectiveIntensity, lightRange});
                        ++outDrawList.stats.lightCandidatesExtracted;
                    }
                    continue;
                }
                if (rendererDesc.type == Asset::ParticleModuleType::MeshRenderer) {
                    if (!hasPos || rendererDesc.meshPath.empty()) {
                        continue;
                    }
                    const std::size_t remainingBudget =
                        outDrawList.stats.meshInstancesExtracted < kMaximumVfxMeshInstancesPerFrame
                            ? (kMaximumVfxMeshInstancesPerFrame - outDrawList.stats.meshInstancesExtracted)
                            : 0U;
                    const std::size_t countToExtract = std::min(state.liveCount, remainingBudget);
                    if (state.liveCount > countToExtract) {
                        outDrawList.stats.meshInstancesTruncated += state.liveCount - countToExtract;
                    }
                    if (countToExtract == 0U) {
                        continue;
                    }

                    VfxMeshBatch batch;
                    batch.meshPath = rendererDesc.meshPath;
                    batch.materialPath = rendererDesc.materialPath;
                    batch.attachEntityKey = activeRef.attachEntityKey;
                    batch.instances.reserve(countToExtract);
                    Math::Vector3 localAxis =
                        VFX::EvaluateCompiledVectorInput(rendererDesc.axis, nullptr, parameters);
                    if (!Math::IsFinite(localAxis) || Math::LengthSquared(localAxis) <= 1.0e-8F) {
                        localAxis = Math::Vector3{0.0F, 1.0F, 0.0F};
                    } else {
                        localAxis = Math::Normalize(localAxis);
                    }
                    const Math::Vector3 worldAxis =
                        isLocalSpace ? Math::Normalize(Math::RotateVector(ownerRotation, localAxis)) : localAxis;

                    for (std::size_t particleIndex = 0U; particleIndex < countToExtract; ++particleIndex) {
                        Math::Vector3 position{state.posX[particleIndex], state.posY[particleIndex],
                                               state.posZ[particleIndex]};
                        Math::Vector3 velocity = hasVel
                            ? Math::Vector3{state.velX[particleIndex], state.velY[particleIndex],
                                            state.velZ[particleIndex]}
                            : Math::Vector3{};
                        if (isLocalSpace) {
                            position = ownerPosition + Math::RotateVector(ownerRotation, position);
                            velocity = Math::RotateVector(ownerRotation, velocity);
                        }
                        if (!Math::IsFinite(position)) {
                            continue;
                        }
                        if (!Math::IsFinite(velocity)) {
                            velocity = Math::Vector3{};
                        }

                        const float rotationDegrees =
                            hasRot && std::isfinite(state.rotation[particleIndex])
                                ? state.rotation[particleIndex] : 0.0F;
                        Math::Quaternion particleRotation{};
                        if (rendererDesc.orient == 1 && Math::LengthSquared(velocity) > 1.0e-8F) {
                            if (!Math::TryMakeLookAt(velocity, worldAxis, particleRotation) &&
                                !Math::TryMakeLookAt(velocity, Math::Vector3{0.0F, 0.0F, 1.0F},
                                                     particleRotation) &&
                                !Math::TryMakeLookAt(velocity, Math::Vector3{1.0F, 0.0F, 0.0F},
                                                     particleRotation)) {
                                particleRotation = Math::Quaternion{};
                            }
                        }
                        Math::Quaternion spinRotation{};
                        if (!Math::TryMakeAxisAngle(worldAxis, rotationDegrees * kDegToRad, spinRotation)) {
                            spinRotation = Math::Quaternion{};
                        }
                        particleRotation = Math::Multiply(particleRotation, spinRotation);
                        Math::Quaternion normalizedRotation{};
                        if (!Math::TryNormalize(particleRotation, normalizedRotation)) {
                            normalizedRotation = Math::Quaternion{};
                        }

                        const float sizeX = hasSize && std::isfinite(state.sizeX[particleIndex])
                            ? std::max(0.0F, state.sizeX[particleIndex]) : 1.0F;
                        const float sizeY = hasSize && std::isfinite(state.sizeY[particleIndex])
                            ? std::max(0.0F, state.sizeY[particleIndex]) : 1.0F;
                        const Math::Vector3 scale{sizeX, sizeY, sizeX};
                        const Math::Matrix4x4 worldMatrix =
                            Math::Matrix4x4::ComposeTrs(position, normalizedRotation, scale);
                        const Math::Vector3 relativePosition = position - safeCameraPos;
                        const float sortDepth = hasValidForward
                            ? Math::Dot(relativePosition, safeForward)
                            : Math::Length(relativePosition);
                        const float opacity = hasCol && std::isfinite(state.colA[particleIndex])
                            ? std::clamp(state.colA[particleIndex], 0.0F, 1.0F) : 1.0F;
                        batch.instances.push_back(VfxMeshInstance{
                            worldMatrix, std::isfinite(sortDepth) ? sortDepth : 0.0F, opacity});
                    }

                    if (!batch.instances.empty()) {
                        outDrawList.stats.meshInstancesExtracted += batch.instances.size();
                        ++outDrawList.stats.meshBatchesExtracted;
                        outDrawList.meshBatches.push_back(std::move(batch));
                    }
                    continue;
                }
                if (rendererDesc.type != Asset::ParticleModuleType::SpriteRenderer) {
                    continue;
                }

                VfxSpriteBatch batch;
                batch.facing = std::clamp(rendererDesc.facing, 0, 3);
                batch.blend = std::clamp(rendererDesc.blend, 0, 2);
                batch.rows = std::max(rendererDesc.rows, 1);
                batch.cols = std::max(rendererDesc.cols, 1);
                batch.frameBlend = rendererDesc.frameBlend != 0 ? 1 : 0;
                batch.lighting = rendererDesc.lighting;
                const auto volumeValue = [&](const VFX::VfxCompiledFloatInput& input,float fallback,float lo,float hi) {
                    const auto value=VFX::EvaluateCompiledFloatInput(input,emitterNormAge,nullptr,program.curveTables,parameters);
                    return std::isfinite(value)?std::clamp(value,lo,hi):fallback;
                };
                batch.volumeDensity=volumeValue(rendererDesc.volumeDensity,1.6F,0.F,8.F);
                batch.volumeAnisotropy=volumeValue(rendererDesc.volumeAnisotropy,0.25F,-0.8F,0.8F);
                batch.volumeShadowStrength=volumeValue(rendererDesc.volumeShadowStrength,0.85F,0.F,1.F);
                batch.stretchScale = std::max(
                    0.0F, VFX::EvaluateCompiledFloatInput(
                              rendererDesc.stretchScale, emitterNormAge, nullptr, program.curveTables, parameters));
                batch.alphaCutoff = std::clamp(
                    VFX::EvaluateCompiledFloatInput(
                        rendererDesc.alphaCutoff, emitterNormAge, nullptr, program.curveTables, parameters),
                    0.0F, 1.0F);
                batch.softDistance = std::max(
                    0.0F, VFX::EvaluateCompiledFloatInput(
                              rendererDesc.softDistance, emitterNormAge, nullptr, program.curveTables, parameters));
                batch.cameraFadeNear = std::max(
                    0.0F, VFX::EvaluateCompiledFloatInput(
                              rendererDesc.cameraFadeNear, emitterNormAge, nullptr, program.curveTables, parameters));
                batch.cameraFadeFar = std::max(
                    0.0F, VFX::EvaluateCompiledFloatInput(
                              rendererDesc.cameraFadeFar, emitterNormAge, nullptr, program.curveTables, parameters));
                batch.emissive = std::max(
                    0.0F, VFX::EvaluateCompiledFloatInput(
                              rendererDesc.emissive, emitterNormAge, nullptr, program.curveTables, parameters));
                Math::Vector3 axis =
                    VFX::EvaluateCompiledVectorInput(rendererDesc.axis, nullptr, parameters);
                if (!Math::IsFinite(axis) || Math::LengthSquared(axis) < 1.0e-8F) {
                    axis = Math::Vector3{0.0F, 1.0F, 0.0F};
                } else {
                    axis = Math::Normalize(axis);
                }
                batch.axis = axis;
                batch.texturePath = rendererDesc.texturePath;
                const auto builtinFlipbook = VFX::ParseBuiltinFlipbook(batch.texturePath);
                batch.materialPath = rendererDesc.materialPath;
                batch.attachEntityKey = activeRef.attachEntityKey;

                const std::size_t remainingBudget =
                    outDrawList.stats.instancesExtracted < maxInstances
                        ? (maxInstances - outDrawList.stats.instancesExtracted)
                        : 0U;
                const std::size_t countToExtract = std::min(state.liveCount, remainingBudget);
                if (state.liveCount > countToExtract) {
                    outDrawList.stats.instancesTruncated += (state.liveCount - countToExtract);
                }
                if (countToExtract == 0U) {
                    continue;
                }

                batch.instances.reserve(countToExtract);
                batch.sortDepths.reserve(countToExtract);

                for (std::size_t i = 0U; i < countToExtract; ++i) {
                    Math::Vector3 pos = hasPos
                        ? Math::Vector3{state.posX[i], state.posY[i], state.posZ[i]}
                        : Math::Vector3{};
                    Math::Vector3 vel = hasVel
                        ? Math::Vector3{state.velX[i], state.velY[i], state.velZ[i]}
                        : Math::Vector3{};
                    if (isLocalSpace) {
                        pos = ownerPosition + Math::RotateVector(ownerRotation, pos);
                        vel = Math::RotateVector(ownerRotation, vel);
                    }
                    if (!Math::IsFinite(pos)) {
                        continue;
                    }
                    if (!Math::IsFinite(vel)) {
                        vel = Math::Vector3{};
                    }

                    const float colR = hasCol ? state.colR[i] : 1.0F;
                    const float colG = hasCol ? state.colG[i] : 1.0F;
                    const float colB = hasCol ? state.colB[i] : 1.0F;
                    const float colA = hasCol ? state.colA[i] : 1.0F;
                    const Math::Vector2 size = hasSize
                        ? Math::Vector2{std::max(0.0F, state.sizeX[i]), std::max(0.0F, state.sizeY[i])}
                        : Math::Vector2{1.0F, 1.0F};
                    const float rotRad = (hasRot && std::isfinite(state.rotation[i]))
                        ? (state.rotation[i] * kDegToRad)
                        : 0.0F;
                    const float frame = builtinFlipbook != VFX::BuiltinFlipbook::None
                        ? VFX::BuiltinFlipbookFrame(state.normalizedAge[i])
                        : ((hasFrame && std::isfinite(state.frame[i])) ? state.frame[i] : 0.0F);

                    batch.instances.push_back(MakeVfxSpriteGpuInstance(
                        pos, rotRad, vel, frame, size, colR, colG, colB, colA));

                    const Math::Vector3 relToCam = pos - safeCameraPos;
                    const float depth = hasValidForward
                        ? Math::Dot(relToCam, safeForward)
                        : Math::Length(relToCam);
                    batch.sortDepths.push_back(std::isfinite(depth) ? depth : 0.0F);
                }

                if (!batch.instances.empty()) {
                    outDrawList.stats.instancesExtracted += batch.instances.size();
                    ++outDrawList.stats.batchesExtracted;
                    if (batch.blend == 2) {
                        ++outDrawList.stats.opaqueBatchesExtracted;
                    } else {
                        ++outDrawList.stats.translucentBatchesExtracted;
                    }
                    outDrawList.batches.push_back(std::move(batch));
                }
            }
        }
    }
    // Alpha arcs draw back-to-front, additive arcs are order-independent. Retention uses
    // view relevance first; the cap bounds vertex memory and draw count on every profile.
    std::sort(arcHeap.begin(),arcHeap.end(),[](const RankedArc& a,const RankedArc& b){return a.distance==b.distance?a.sequence<b.sequence:a.distance>b.distance;});
    for(const auto& arc:arcHeap) {
        VfxRibbonBatch batch;batch.blend=arc.blend;batch.emissive=arc.emissive;batch.softDistance=arc.softDistance;
        batch.texturePath=arc.texture;batch.materialPath=arc.material;batch.attachEntityKey=arc.attach;
        if (arc.beam) AppendVfxBeamGeometry(arc.geometry,batch.vertices);
        else AppendVfxArcGeometry(arc.geometry,batch.vertices);
        if(!batch.vertices.empty()) {outDrawList.stats.ribbonVerticesExtracted+=batch.vertices.size();++outDrawList.stats.ribbonBatchesExtracted;outDrawList.ribbonBatches.push_back(std::move(batch));}
    }
    std::sort_heap(heatHeap.begin(),heatHeap.end(),heatLess);
    outDrawList.heatCandidates.reserve(heatHeap.size());
    for (const auto& ranked : heatHeap) outDrawList.heatCandidates.push_back(ranked.candidate);
    outDrawList.stats.heatCandidatesExtracted=outDrawList.heatCandidates.size();
}

} // namespace AE::Render
