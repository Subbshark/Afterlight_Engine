// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "vector3.h"
#include "particle_runtime.h"
#include "vfx_draw_list.h"
#include "vfx_gpu_emitter_buffers.h"
#include "vfx_gpu_emitter_simulation.h"
#include "vfx_world.h"

namespace AE::Render {

inline constexpr std::size_t kMaximumParticleRenderItems = 1'000'000U;

struct ParticleRenderItem final {
    Scene::Entity entity;
    Math::Vector3 position{};
    float remainingLifetimeSeconds = 0.0F;
    float sortDepth = 0.0F;
    std::uint64_t sequence = 0U;

    [[nodiscard]] bool operator==(const ParticleRenderItem&) const = default;
};

struct ParticleRenderSnapshot final {
    std::size_t sourceParticleCount = 0U;
    bool truncated = false;
    std::vector<ParticleRenderItem> items;

    [[nodiscard]] bool operator==(const ParticleRenderSnapshot&) const = default;
};

/// Validates one copied particle render snapshot against bounded consistency and finite draw facts.
/// The predicate performs no GPU allocation, asset lookup, renderer registration, culling, or mutation.
[[nodiscard]] bool ValidateParticleRenderSnapshot(
    const ParticleRenderSnapshot& snapshot,
    std::size_t maximumItems = kMaximumParticleRenderItems) noexcept;

/// Copies enabled CPU particle state into the renderer-owned value path. It performs no GPU work,
/// asset lookup, renderer registration, culling against a camera, or mutation of ParticleRuntime.
class ParticleRenderBridge final {
public:
    [[nodiscard]] static ParticleRenderSnapshot Extract(
        const Scene::ParticleRuntime& runtime,
        std::size_t maximumItems = kMaximumParticleRenderItems);

    /// Builds a validated one-time CPU->GPU particle snapshot from an emitter's SoA state.
    /// Returns false without modifying outParticles when any required lane is incomplete or invalid.
    [[nodiscard]] static bool BuildGpuParticleSeed(
        const VFX::VfxEmitterState& state,
        std::vector<VfxGpuParticleState>& outParticles,
        std::string* outError = nullptr);

    /// Performs a transactional CPU->GPU handoff: pause, snapshot, upload, then commit ownership.
    /// The caller owns gpuBuffers for the full duration of GPU ownership.
    [[nodiscard]] static bool MigrateEmitterToGpu(
        VFX::VfxInstance& instance,
        std::size_t emitterIndex,
        std::uint64_t transferSerial,
        VfxGpuEmitterBuffers& gpuBuffers,
        std::string* outError = nullptr);

    /// Builds renderer metadata for a compatible GPU-owned sprite emitter. Renderer curves
    /// are sampled at normalized age zero until GPU-side curve evaluation is available.
    [[nodiscard]] static bool BuildGpuSpriteAppearance(
        const VFX::VfxInstance& instance, std::size_t emitterIndex,
        std::uint64_t attachEntityKey, VfxSpriteBatch& outAppearance,bool ribbon=false);

    /// Extracts active VFX sprite, ribbon, and mesh batches from `world` into `outDrawList`, transforming local-space
    /// emitters by their owner transform, computing signed view-space depth along `cameraForward`
    /// (or distance to `cameraPosition` when `cameraForward` is zero), and capping total extracted
    /// sprite instances at `maxInstances`.
    static void ExtractVfx(
        const VFX::VfxWorld& world,
        VfxDrawList& outDrawList,
        const Math::Vector3& cameraPosition = {},
        const Math::Vector3& cameraForward = {0.0F, 0.0F, -1.0F},
        std::size_t maxInstances = kMaximumVfxSpriteInstancesPerFrame);

};

/// Returns true only for the deliberately narrow GPU kernel subset. Unsupported module graphs
/// must remain CPU-owned until their exact GPU semantics are implemented.
[[nodiscard]] bool IsVfxGpuEmitterProgramCompatible(
    const VFX::ParticleProgram& program, std::string* outError = nullptr);

/// Builds immutable normalized-age lookup tables using the CPU's compiled samples.
[[nodiscard]] bool BuildVfxGpuLifetimeTables(const VFX::ParticleProgram& program, VfxGpuLifetimeTables& out);

/// Persistent CPU-side clock/carry state for the supported GPU Spawn Rate/Burst subset.
/// Scratch arrays retain capacity between frames and are not particle state.
/// Advances emitter clock, looping age slices, and fractional carries using CPU VFX semantics.
/// Supports SpawnRate and SpawnBurst with default point-spawn attributes only. Per Distance and
/// particle-spawn modules remain CPU-only. State/output are unchanged on failure.
[[nodiscard]] bool BuildVfxGpuSpawnSchedule(
    const VFX::ParticleProgram& program,
    const VFX::VfxEmitterState& cpuState,
    float deltaSeconds,
    float emitterDurationSeconds,
    bool looping,
    bool stopped,
    float effectiveSpawnScale,
    const std::vector<VFX::VfxParameterValue>& parameters,
    VfxGpuEmitterScheduleState& inOutState,
    std::uint32_t& outSpawnCount,
    std::string* outError = nullptr);

/// Converts supported literal Gravity/Drag modules into the GPU frame ABI.
/// Spawn counts are produced separately by BuildVfxGpuSpawnSchedule.
[[nodiscard]] bool BuildVfxGpuSimulationParams(
    const VFX::ParticleProgram& program,
    float deltaSeconds,
    VfxGpuSimulationParams& outParams,
    std::string* outError = nullptr,
    std::uint32_t instanceSeed = 1U,
    std::uint32_t spawnCount = 0U);

/// Owns one persistent GPU resource set for each generational VFX instance/emitter pair.
/// Retiring an entry releases the manager's lease; command buffers and draw batches that
/// retained the same lease keep the underlying RHI buffers alive until their work is discarded.
struct VfxGpuProfileSample final {
    float simulationMs = -1.F; // negative = no complete native timestamp result
    double eventReadbackMs = 0.0;
    std::size_t eventReadbacks = 0U;
    std::size_t eventRecords = 0U;
    std::size_t timedDispatches = 0U;
    std::uint64_t resolvedFrame = 0U;
    std::uint64_t observedFrame = 0U;
};

class VfxGpuEmitterResourceStore final {
public:
    explicit VfxGpuEmitterResourceStore(IRenderDevice& device)
        : m_device(device), m_ownedCompute(std::make_unique<ComputeSystem>(device)),
          m_computeSystem(*m_ownedCompute) {}
    VfxGpuEmitterResourceStore(IRenderDevice& device, IComputeSystem& computeSystem) noexcept
        : m_device(device), m_computeSystem(computeSystem) {}
    ~VfxGpuEmitterResourceStore();

    VfxGpuEmitterResourceStore(const VfxGpuEmitterResourceStore&) = delete;
    VfxGpuEmitterResourceStore& operator=(const VfxGpuEmitterResourceStore&) = delete;

    /// Creates and retains resources before committing GPU ownership. Failed migration removes
    /// the provisional entry and releases any partially allocated resource set.
    [[nodiscard]] bool MigrateEmitter(
        VFX::VfxWorld& world,
        VFX::VfxHandle handle,
        std::size_t emitterIndex,
        std::uint64_t transferSerial,
        std::string* outError = nullptr);

    [[nodiscard]] VfxGpuEmitterBuffers* TryGetBuffers(
        VFX::VfxHandle handle, std::size_t emitterIndex) noexcept;
    [[nodiscard]] const VfxGpuEmitterBuffers* TryGetBuffers(
        VFX::VfxHandle handle, std::size_t emitterIndex) const noexcept;
    [[nodiscard]] VfxGpuEmitterSimulation* TryGetSimulation(
        VFX::VfxHandle handle, std::size_t emitterIndex) noexcept;
    [[nodiscard]] const VfxGpuEmitterSimulation* TryGetSimulation(
        VFX::VfxHandle handle, std::size_t emitterIndex) const noexcept;

    /// Removes resources for one exact generational instance handle.
    std::size_t RetireInstance(VFX::VfxHandle handle) noexcept;

    /// Requests retirement for entries whose instance was retired/recycled or GPU ownership
    /// is no longer stable. If the device is unavailable, GPU-owned emitters are failed closed:
    /// their live count is cleared because this ABI cannot recover a complete CPU particle snapshot.
    /// Entries remain alive while command buffers/draw batches hold leases. Call on the render-owner thread.
    std::size_t RetireInvalid(VFX::VfxWorld& world) noexcept;

    /// Cold-path counter synchronization after spawning ends, throttled to one readback per eight frames.
    /// Must run after this frame's GPU compute submission; never reads active emitters every frame.
    std::size_t SynchronizeCompletedEmitters(VFX::VfxWorld& world,
                                             std::uint64_t frameNumber) noexcept;

    /// Opt-in instrumentation; unsupported devices retain CPU-only diagnostics.
    void SetProfilingEnabled(bool enabled) noexcept;
    [[nodiscard]] const VfxGpuProfileSample& GetProfileSample() const noexcept { return m_profile; }

    /// Drives a VFX world with exact CPU substep timing and backend selection.
    void TickWorld(VFX::VfxWorld& world,float deltaSeconds,const VFX::VfxFrameView& view = {});
    /// Appends resident draw batches after CPU extraction; never advances the world.
    void AppendWorldDrawBatches(const VFX::VfxWorld& world,VfxDrawList& drawList);
    [[nodiscard]] std::size_t GetEntryCount() const noexcept { return m_entries.size(); }

private:
    static constexpr std::size_t kProfileRingFrames = 3U;
    static constexpr std::size_t kProfileMaxDispatches = 32U;
    struct ProfilePair final { QueryHandle begin{}, end{}; };
    struct ProfileSlot final {
        std::array<ProfilePair,kProfileMaxDispatches> pairs{};
        std::size_t count = 0U;
        std::uint64_t frame = 0U;
        bool valid = true;
    };
    void ClearProfileSlot(ProfileSlot& slot) noexcept;
    void HarvestProfile() noexcept;
    bool m_profiling = false;
    VfxGpuProfileSample m_profile{};
    std::array<ProfileSlot,kProfileRingFrames> m_profileRing{};
    struct Entry final {
        VFX::VfxHandle handle{};
        std::size_t emitterIndex = 0U;
        std::unique_ptr<VfxGpuEmitterBuffers> buffers;
        std::unique_ptr<VfxGpuEmitterSimulation> simulation;
        std::uint64_t lastCompletionReadbackFrame = 0U;
        bool hasCompletionReadbackFrame = false;
        bool retireRequested = false;
    };

    [[nodiscard]] Entry* FindEntry(VFX::VfxHandle handle, std::size_t emitterIndex) noexcept;
    [[nodiscard]] const Entry* FindEntry(
        VFX::VfxHandle handle, std::size_t emitterIndex) const noexcept;

    IRenderDevice& m_device;
    std::unique_ptr<ComputeSystem> m_ownedCompute;
    IComputeSystem& m_computeSystem;
    std::vector<Entry> m_entries;
    std::uint64_t m_autoTransferSerial=1U;
    std::uint64_t m_worldFrame=0U;
};

} // namespace AE::Render

