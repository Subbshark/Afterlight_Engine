// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <algorithm>
#include <array>
#include <limits>
#include <cstddef>
#include <cstdint>
#include <chrono>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "aabb.h"
#include "color.h"
#include "particle_system_asset.h"
#include "quaternion.h"
#include "vector3.h"
#include "vfx_program.h"
#include "vfx_fluid_flow.h"
#include "vfx_simulation_ownership.h"
#include "vfx_values.h"

namespace AE::VFX {

/// Frame owner state supplied by the level entity or preview when stepping a VFX instance.
struct VfxOwner final {
    Math::Vector3 position{};
    Math::Quaternion rotation{};
    Math::Vector3 velocity{};
    std::uint8_t qualityLevel = 2U; ///< 0 = Low, 1 = Medium, 2 = High.
    std::uint8_t fluidFieldBudget = 4U; ///< World can assign fewer persistent fields.
};

/// Primitive shape mirrored from scene Collider3D components for real-time particle collision.
enum class VfxColliderShapeKind : std::uint8_t {
    Box = 0U,
    Sphere = 1U,
    Capsule = 2U,
};

/// World-space collider snapshot supplied to VFX simulation for real-time particle collision.
struct VfxColliderVolume final {
    VfxColliderShapeKind kind = VfxColliderShapeKind::Box;
    Math::Vector3 center{};
    Math::Quaternion rotation{};
    Math::Vector3 halfExtents{0.5F, 0.5F, 0.5F};
    float radius = 0.5F;
    float height = 1.0F;
    Math::Vector3 velocity{}; ///< world-space surface translation
    Math::Vector3 angularVelocity{}; ///< world-space radians per second
};
[[nodiscard]] bool IsVfxColliderMoving(const VfxColliderVolume&) noexcept;
[[nodiscard]] Math::Vector3 VfxColliderSurfaceVelocity(const VfxColliderVolume&,const Math::Vector3&) noexcept;

/// Structure-of-arrays particle state owned by a single emitter inside a running instance.
/// Only attribute arrays included in the compiled program's `attributeMask` are populated.
struct VfxEmitterState final {
    std::size_t liveCount = 0U;
    std::uint32_t nextId = 0U;
    float emitterAge = 0.0F;
    bool completed = false;
    bool hasLastOwnerPos = false;
    Math::Vector3 lastOwnerPos{};
    std::vector<double> spawnCarry;
    std::uint32_t stepCounter = 0U;

    std::vector<float> posX;
    std::vector<float> posY;
    std::vector<float> posZ;
    std::vector<float> velX;
    std::vector<float> velY;
    std::vector<float> velZ;
    std::vector<float> age;
    std::vector<float> lifetime;
    std::vector<float> colR;
    std::vector<float> colG;
    std::vector<float> colB;
    std::vector<float> colA;
    std::vector<float> spawnColR;
    std::vector<float> spawnColG;
    std::vector<float> spawnColB;
    std::vector<float> spawnColA;
    std::vector<float> sizeX;
    std::vector<float> sizeY;
    std::vector<float> spawnSizeX;
    std::vector<float> spawnSizeY;
    std::vector<float> rotation;
    std::vector<float> spin;
    std::vector<float> frame;
    std::vector<float> mass;
    std::vector<float> prevX;
    std::vector<float> prevY;
    std::vector<float> prevZ;
    std::vector<float> spawnX;
    std::vector<float> spawnY;
    std::vector<float> spawnZ;
    /// Only world-space renderers opting into a captured cast orientation allocate this.
    std::vector<Math::Quaternion> spawnOrientation;
    std::vector<std::uint32_t> id;
    std::vector<std::uint32_t> seed;

    // Per-frame scratch arrays.
    std::vector<float> accX;
    std::vector<float> accY;
    std::vector<float> accZ;
    std::vector<float> normalizedAge;
    std::vector<std::uint8_t> collidedThisStep;

    Math::Aabb liveBounds{};
    bool hasLiveBounds = false;
};

/// One measured CPU slice spent updating a single emitter during the most recent Tick.
struct VfxEmitterProfileSample final {
    std::size_t emitterIndex = 0U;
    float startMs = 0.0F;
    float durationMs = 0.0F;
};

struct VfxSubEmitEvent final {
    std::uint32_t targetEmitterIndex = 0U;
    std::uint32_t count = 0U;
    Math::Vector3 worldPosition{};
};

/// CPU simulator instance for a single playing particle system.
class VfxInstance final {
public:
    VfxInstance() = default;

    /// Compiles `system` into runtime programs and initializes simulation state (including warm-up).
    [[nodiscard]] bool Initialize(const Asset::ParticleSystemAsset& system,
                                     const VfxOwner& initialOwner = {},
                                     std::uint32_t instanceSeed = 1U,
                                     const VfxCompileContext& compileContext = {},
                                     std::vector<ParticleCompileMessage>* outMessages = nullptr,
                                     std::span<const Asset::ParticleUserParameter> initialOverrides = {});

    /// Resets emitter ages, counters and live particles to initial state, then runs warm-up if configured.
    void Reset(const VfxOwner& initialOwner = {});

    /// Stops all emitters from spawning new particles while allowing live particles to finish aging.
    void Stop() noexcept;

    /// Immediately removes all live particles across all emitters and marks the instance stopped.
    void Kill() noexcept;

    /// Advances all enabled emitters by `dt` seconds (clamped to [0, 0.1] and split into <= 1/30s steps).
    /// Non-finite deltas or invalid owner transforms are ignored; non-finite spawn scales become zero.
    using SubstepHook = std::function<void(VfxInstance&,float,const VfxOwner&,float)>;
    void Tick(float dt,
                 const VfxOwner& owner,
                 float externalSpawnScale = 1.0F,
                 std::span<const VfxColliderVolume> sceneColliders = {},
                 const SubstepHook& beforeSubstep = {});

    /// Runtime user-parameter overrides (take precedence over asset defaults).
    bool SetParameterFloat(std::string_view name, float value) noexcept;
    bool SetParameterVector(std::string_view name, const Math::Vector3& value) noexcept;
    bool SetParameterColor(std::string_view name, const Math::Color& color, float alpha = 1.0F) noexcept;
    bool SetParameterBool(std::string_view name, bool value) noexcept;
    bool SetParameterInt(std::string_view name, std::int32_t value) noexcept;
    void ClearParameterOverrides() noexcept;
    /// Apply known matching typed values; unknown/stale entries are ignored.
    void ApplyParameterValues(std::span<const Asset::ParticleUserParameter> values) noexcept;

    /// Enables opt-in per-emitter CPU timing for subsequent Tick calls.
    void SetProfilingEnabled(bool enabled) noexcept;
    /// Starts/ends one outer world-frame sample; allows several bounded Tick calls to aggregate.
    void BeginProfilingFrame() noexcept;
    void EndProfilingFrame() noexcept;
    [[nodiscard]] bool IsProfilingEnabled() const noexcept { return m_profilingEnabled; }
    [[nodiscard]] float GetLastTickCpuMs() const noexcept { return m_lastTickCpuMs; }
    [[nodiscard]] const std::vector<VfxEmitterProfileSample>& GetEmitterProfileSamples() const noexcept {
        return m_profileSamples;
    }

    [[nodiscard]] bool IsInitialized() const noexcept { return m_initialized; }
    [[nodiscard]] bool IsStopped() const noexcept { return m_stopped; }
    [[nodiscard]] bool IsAlive() const noexcept;
    [[nodiscard]] std::size_t GetLiveCount() const noexcept;
    /// Conservative budgeting counts GPU-resident capacity, not fabricated live counts.
    [[nodiscard]] std::size_t GetBudgetParticleCount() const noexcept;
    [[nodiscard]] std::size_t GetGpuReservedSlots() const noexcept;
    void SetBudgetLimit(std::size_t limit) noexcept { m_budgetLimit=limit; }
    [[nodiscard]] std::size_t GetBudgetLimit() const noexcept { return m_budgetLimit; }
    [[nodiscard]] std::size_t GetBudgetHeadroom() const noexcept;
    [[nodiscard]] std::uint64_t GetBudgetDeniedBirths() const noexcept { return m_budgetDeniedBirths; }
    [[nodiscard]] bool CanReserveGpuCapacity(std::size_t emitterIndex,std::size_t capacity) const noexcept;
    [[nodiscard]] std::string_view GetEmitterBackendStatus(std::size_t emitterIndex) const noexcept;
    [[nodiscard]] bool NeedsEmitterBackendSelection(std::size_t emitterIndex) const noexcept;
    void SetEmitterBackendStatus(std::size_t emitterIndex, std::string status);
    void FailGpuEmitter(std::size_t emitterIndex, std::string status);
    [[nodiscard]] bool QueueGpuSubEmits(std::size_t source,std::span<const VfxSubEmitEvent> events);
    /// Applies a synchronized GPU counter readback to lifecycle metadata; particle arrays stay GPU-resident.
    [[nodiscard]] bool UpdateGpuEmitterLiveCount(std::size_t emitterIndex,
                                                 std::uint32_t liveCount,
                                                 bool spawningComplete) noexcept;
    [[nodiscard]] std::size_t GetEmitterCount() const noexcept { return m_emitters.size(); }
    [[nodiscard]] std::size_t GetFluidEmitterCount() const noexcept;
    [[nodiscard]] std::size_t GetFluidCellCount() const noexcept;
    void AssignFluidFieldBudget(std::size_t budget) noexcept;
    [[nodiscard]] bool IsFluidFieldAllowed(std::size_t i) const noexcept;
    void SetGpuFluidCells(std::size_t i,std::size_t cells) noexcept;
    [[nodiscard]] const ParticleProgram& GetProgram(std::size_t emitterIndex) const;
    [[nodiscard]] const VfxEmitterState& GetEmitterState(std::size_t emitterIndex) const;
    [[nodiscard]] const VfxSimulationOwnershipManager& GetSimulationOwnership() const noexcept {
        return m_simulationOwnership;
    }
    /// Begins a backend handoff. The emitter is paused on both simulators until completion.
    [[nodiscard]] bool BeginEmitterSimulationTransfer(std::size_t emitterIndex,
                                                       VfxSimulationOwner target,
                                                       std::uint64_t transferSerial) noexcept {
        return m_simulationOwnership.BeginTransfer(emitterIndex, target, transferSerial);
    }
    /// Commits a handoff only after the caller has synchronized the particle-state snapshot.
    [[nodiscard]] bool CompleteEmitterSimulationTransfer(std::size_t emitterIndex,
                                                          std::uint64_t transferSerial,
                                                          bool migrationSucceeded,
                                                          std::size_t gpuCapacity=0U) noexcept {
        if (!m_simulationOwnership.CompleteTransfer(
                emitterIndex, transferSerial, migrationSucceeded)) {
            return false;
        }
        const VfxEmitterOwnership* const ownership = m_simulationOwnership.TryGet(emitterIndex);
        if (ownership != nullptr && ownership->CanSimulateGpu()) {
            m_emitters[emitterIndex].gpuReservedCapacity=gpuCapacity?gpuCapacity:m_emitters[emitterIndex].program.maxParticles;
            m_emitters[emitterIndex].fluidFlow.Reset();
            m_emitters[emitterIndex].gpuFluidCells=0U;
            // CPU completion state cannot describe a newly seeded GPU emitter, especially when
            // the initial CPU snapshot contains no particles but GPU spawning starts next frame.
            m_emitters[emitterIndex].state.completed = false;
        } else {
            m_emitters[emitterIndex].gpuReservedCapacity=0U;
            m_emitters[emitterIndex].gpuFluidCells=0U;
        }
        return true;
    }
    [[nodiscard]] bool AbortEmitterSimulationTransfer(std::size_t emitterIndex,
                                                       std::uint64_t transferSerial) noexcept {
        return m_simulationOwnership.AbortTransfer(emitterIndex, transferSerial);
    }

    [[nodiscard]] std::uint32_t GetInstanceSeed() const noexcept { return m_instanceSeed; }
    [[nodiscard]] const std::vector<VfxParameterValue>& GetParameters() const noexcept { return m_parameters; }
    [[nodiscard]] float GetDuration() const noexcept { return m_duration; }
    [[nodiscard]] bool IsLooping() const noexcept { return m_looping; }
    [[nodiscard]] float GetWarmUpSeconds() const noexcept { return m_warmUpSeconds; }
    [[nodiscard]] const Math::Aabb& GetFixedBounds() const noexcept { return m_fixedBounds; }
    [[nodiscard]] Math::Aabb GetLiveBounds() const noexcept;
    [[nodiscard]] const Asset::ParticleScalability& GetScalability(std::uint8_t qualityLevel) const noexcept {
        return m_scalability[std::min<std::size_t>(qualityLevel, 2U)];
    }

private:
    struct AgeSlice final {
        float start = 0.0F;
        float end = 0.0F;
    };

    struct EmitterRuntime final {
        ParticleProgram program;
        VfxEmitterState state;
        // Cached pointers remain valid for the lifetime of the immutable compiled program.
        std::vector<const VfxParticleUpdateOp*> killBoundsOps;
        std::vector<const VfxParticleUpdateOp*> deathEventOps;
        VfxFluidFlow fluidFlow;
        bool hasFluidFlow = false;
        bool fluidGridAllowed = false;
        bool tracksCollisionEvents = false;
        bool backendSelectionPending = false;
        std::size_t gpuReservedCapacity = 0U;
        std::size_t gpuFluidCells = 0U;
        std::string backendStatus;
    };

    void StepSingleSubstep(float dt,
                              const Math::Vector3& prevOwnerPos,
                              const VfxOwner& owner,
                              float externalSpawnScale,
                              std::span<const VfxColliderVolume> sceneColliders);
    void StepEmitter(std::size_t emitterIndex,
                        EmitterRuntime& runtime,
                        float dt,
                        const Math::Vector3& prevOwnerPos,
                        const VfxOwner& owner,
                        float externalSpawnScale,
                        std::span<const VfxColliderVolume> sceneColliders,
                        std::vector<VfxSubEmitEvent>& outSubEmits);

    std::size_t m_budgetLimit = std::numeric_limits<std::size_t>::max();
    std::uint64_t m_budgetDeniedBirths = 0U;
    bool m_initialized = false;
    bool m_stopped = false;
    bool m_killed = false;
    std::uint32_t m_instanceSeed = 1U;
    float m_duration = 2.0F;
    bool m_looping = true;
    float m_warmUpSeconds = 0.0F;
    Math::Aabb m_fixedBounds{{-2.0F, -2.0F, -2.0F}, {2.0F, 2.0F, 2.0F}};
    Math::Vector3 m_lastOwnerPos{};
    std::array<Asset::ParticleScalability, 3> m_scalability{};
    std::vector<VfxParameterValue> m_defaultParameters;
    std::vector<VfxParameterValue> m_parameters;
    std::unordered_map<std::string, std::uint32_t> m_parameterIndices;
    std::vector<EmitterRuntime> m_emitters;
    VfxSimulationOwnershipManager m_simulationOwnership;
    // Reused sequentially by StepSingleSubstep/StepEmitter to avoid per-tick scratch allocations.
    std::vector<VfxSubEmitEvent> m_subEmitScratch;
    std::vector<VfxSubEmitEvent> m_gpuSubEmitScratch;
    std::vector<AgeSlice> m_activeAgeSlicesScratch;
    bool m_profilingEnabled = false;
    bool m_profileFrameActive = false;
    float m_lastTickCpuMs = 0.0F;
    std::chrono::steady_clock::time_point m_profileTickStart{};
    std::vector<VfxEmitterProfileSample> m_profileSamples;
};

} // namespace AE::VFX
