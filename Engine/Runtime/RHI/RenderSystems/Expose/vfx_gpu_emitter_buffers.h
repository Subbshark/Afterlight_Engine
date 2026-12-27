// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include "compute_system.h"
#include "vfx_draw_list.h"
#include "vfx_gpu_events.h"
#include "i_render_device.h"

namespace AE::Render {

inline constexpr std::uint32_t kVfxGpuParticleAlive = 1U;
inline constexpr std::uint32_t kVfxGpuParticleWorkgroupSize = 64U;
inline constexpr std::size_t kVfxGpuMaximumParticleCapacity = 1'000'000U;

/// Version-2 resident VFX simulation ABI. Seven std430 vec4/uvec4 lanes (112 bytes):
/// position+age, velocity+lifetime, color, size+rotation+spin, identity, spawn color, spawn size/frame.
/// Do not replace scalar lanes with C++ Vector3/Color types; their alignment is not this ABI.
struct alignas(16) VfxGpuParticleState final {
    float positionX = 0.0F;
    float positionY = 0.0F;
    float positionZ = 0.0F;
    float ageSeconds = 0.0F;

    float velocityX = 0.0F;
    float velocityY = 0.0F;
    float velocityZ = 0.0F;
    float lifetimeSeconds = 1.0F;

    float colorR = 1.0F;
    float colorG = 1.0F;
    float colorB = 1.0F;
    float colorA = 1.0F;

    float sizeX = 1.0F;
    float sizeY = 1.0F;
    float rotationRadians = 0.0F;
    float spinRadiansPerSecond = 0.0F;

    std::uint32_t id = 0U;
    std::uint32_t seed = 0U;
    std::uint32_t flags = kVfxGpuParticleAlive;
    std::uint32_t reserved = 0U;
    float spawnColorR = 1.F;
    float spawnColorG = 1.F;
    float spawnColorB = 1.F;
    float spawnColorA = 1.F;
    float spawnSizeX = 1.F;
    float spawnSizeY = 1.F;
    float frame = 0.F;
    float padding = 0.F;

    [[nodiscard]] bool operator==(const VfxGpuParticleState&) const = default;
};

static_assert(sizeof(VfxGpuParticleState) == 112U);
static_assert(alignof(VfxGpuParticleState) == 16U);
static_assert(offsetof(VfxGpuParticleState, velocityX) == 16U);
static_assert(offsetof(VfxGpuParticleState, colorR) == 32U);
static_assert(offsetof(VfxGpuParticleState, sizeX) == 48U);
static_assert(offsetof(VfxGpuParticleState, id) == 64U);
static_assert(offsetof(VfxGpuParticleState, spawnColorR) == 80U);
static_assert(offsetof(VfxGpuParticleState, spawnSizeX) == 96U);

/// std430 uvec4 counter block. liveCount is GPU-owned after the first recorded step.
struct alignas(16) VfxGpuParticleCounters final {
    std::uint32_t liveCount = 0U;
    std::uint32_t nextParticleId = 0U;
    std::uint32_t spawnOverflowCount = 0U;
    std::uint32_t reserved = 0U;
};

static_assert(sizeof(VfxGpuParticleCounters) == 16U);
static_assert(alignof(VfxGpuParticleCounters) == 16U);

inline constexpr std::uint32_t kVfxGpuColorOverLife=1U;
inline constexpr std::uint32_t kVfxGpuSizeOverLife=2U;
inline constexpr std::uint32_t kVfxGpuRotationRate=4U;
inline constexpr std::uint32_t kVfxGpuCurlNoise=8U;
inline constexpr std::uint32_t kVfxGpuWind=16U;
inline constexpr std::uint32_t kVfxGpuObjectWake=32U;
inline constexpr std::uint32_t kVfxGpuFluidFlow=64U;
inline constexpr std::size_t kVfxGpuFluidMaxCells=1728U;
inline constexpr std::size_t kVfxGpuFluidMaxParticles=4096U;
inline constexpr std::size_t kVfxGpuFluidMaxSourcesPerWorld=4U;
struct alignas(16) VfxGpuFluidCell final {
    std::array<float,4> velocityHeat{};
    std::array<float,4> solid{};
};
struct alignas(16) VfxGpuFluidAccum final {
    std::array<std::int32_t,4> velocityHeat{};
    std::array<std::uint32_t,4> count{};
};
struct alignas(16) VfxGpuFluidPayload final {
    std::array<VfxGpuFluidCell,2U*kVfxGpuFluidMaxCells> cells{};
    std::array<VfxGpuFluidAccum,kVfxGpuFluidMaxCells> accum{};
    std::array<float,kVfxGpuFluidMaxCells> pressureA{},pressureB{},divergence{};
};
static_assert(sizeof(VfxGpuFluidCell)==32U&&sizeof(VfxGpuFluidAccum)==32U);
static_assert(sizeof(VfxGpuFluidPayload)==186624U);
inline constexpr std::uint32_t kVfxGpuSupportedUpdateFlags=127U;
inline constexpr std::size_t kVfxGpuLifetimeSamples=256U;
inline constexpr std::size_t kVfxGpuSpawnMaxOps=32U;
/// Stable shader opcodes, independent of serialized module enum values.
enum class VfxGpuSpawnOpcode : std::uint32_t {
    Point=1, Sphere, Box, Cone, Cylinder, Torus, Velocity, Lifetime, Color, Size, Rotation, Spin, InheritOwnerVelocity
};
struct alignas(16) VfxGpuSpawnOp final {
    std::array<std::uint32_t,4> meta{}; // opcode, random bits, surface, hemisphere
    std::array<float,4> low{}; // geometry or scalar/vector minimum
    std::array<float,4> high{};
};
static_assert(sizeof(VfxGpuSpawnOp)==48U);
/// Immutable std430 V2 lookup buffer; age inputs plus ordered birth instructions.
struct alignas(16) VfxGpuLifetimeTables final {
    std::array<std::array<float,4>,kVfxGpuLifetimeSamples> color{};
    std::array<std::array<float,4>,kVfxGpuLifetimeSamples> dynamics{}; // size, spin, FPS, reserved
    std::array<VfxGpuSpawnOp,kVfxGpuSpawnMaxOps> spawnOps{};
};
static_assert(sizeof(VfxGpuLifetimeTables)==9728U);
static_assert(offsetof(VfxGpuLifetimeTables,dynamics)==4096U);
static_assert(offsetof(VfxGpuLifetimeTables,spawnOps)==8192U);
inline constexpr std::size_t kVfxGpuMaxColliders = 32U;
/// Five std430 vec4 lanes. Shape is represented by a stable small numeric code.
struct alignas(16) VfxGpuCollider final {
    std::array<float,4> centerKind{}; // center xyz; 0 box / 1 sphere / 2 capsule
    std::array<float,4> rotation{0.F,0.F,0.F,1.F};
    std::array<float,4> extentsRadius{}; // box half extents, sphere/capsule radius
    std::array<float,4> velocityHeight{}; // surface translation, capsule height
    std::array<float,4> angularVelocity{}; // world radians/sec xyz
};
static_assert(sizeof(VfxGpuCollider)==80U);
/// Version-8 std430 dispatch block: 352-byte header and bounded collider records.
struct alignas(16) VfxGpuSimulationParams final {
    float deltaSeconds = 0.0F;
    float accelerationX = 0.0F;
    float accelerationY = 0.0F;
    float accelerationZ = 0.0F;

    float dragCoefficient = 0.0F;
    float spawnLifetimeSeconds = 1.0F;
    float spawnSizeX = 1.0F;
    float spawnSizeY = 1.0F;

    float spawnPositionX = 0.0F;
    float spawnPositionY = 0.0F;
    float spawnPositionZ = 0.0F;
    float spawnRotationRadians = 0.0F;

    float spawnVelocityX = 0.0F;
    float spawnVelocityY = 0.0F;
    float spawnVelocityZ = 0.0F;
    float spawnSpinRadiansPerSecond = 0.0F;

    float spawnColorR = 1.0F;
    float spawnColorG = 1.0F;
    float spawnColorB = 1.0F;
    float spawnColorA = 1.0F;

    std::uint32_t spawnCount = 0U;
    std::uint32_t maxParticles = 0U;
    std::uint32_t randomSeed = 1U;
    std::uint32_t spawnCapacity = 0U; ///< 0 uses maxParticles; lower tier caps affect births only.
    std::uint32_t updateFlags = 0U;
    std::uint32_t flipbookMode = 0U; ///< 0 none, 1 smooth baked, 2 normalized, 3 FPS loop.
    std::uint32_t flipbookFrames = 1U;
    std::uint32_t qualityLevel = 2U;
    float curlStrength = 0.F;
    float curlFrequency = 1.F;
    float curlSpeed = 1.F;
    float updatePhaseSeconds = 0.F;
    float windX = 0.F;
    float windY = 0.F;
    float windZ = 0.F;
    float windTurbulence = 0.F;
    std::uint32_t spawnOpCount = 0U;
    std::uint32_t emitterStream = 0U;
    std::uint32_t spawnReserved0 = 0U;
    std::uint32_t spawnReserved1 = 0U;
    float ownerRotationX = 0.F;
    float ownerRotationY = 0.F;
    float ownerRotationZ = 0.F;
    float ownerRotationW = 1.F;
    std::uint32_t collisionMode = 0U; // 0 none, 1 plane, 2 physics
    std::uint32_t colliderCount = 0U;
    std::uint32_t collisionKill = 0U;
    std::uint32_t collisionHasSize = 0U;
    std::array<float,4> collisionCoefficients{}; // bounce, friction, life loss, radius scale
    std::array<float,4> collisionPlanePoint{};
    std::array<float,4> collisionPlaneNormal{0.F,1.F,0.F,0.F};
    std::array<float,4> ownerVelocity{}; // world translation velocity xyz
    std::array<float,4> wakeControls{}; // radius, strength, maximum acceleration
    std::array<float,4> fluidOriginDx{},fluidPreviousOriginDx{};
    std::array<float,4> fluidWindCoupling{}; // wind xyz, coupling
    std::array<float,4> fluidControls{}; // buoyancy, turbulence, wake, phase
    std::array<std::uint32_t,4> fluidMeta{}; // current size, previous size, destination parity, version
    std::array<VfxGpuCollider,kVfxGpuMaxColliders> colliders{};
};

static_assert(sizeof(VfxGpuSimulationParams) == 2912U);
static_assert(alignof(VfxGpuSimulationParams) == 16U);
static_assert(offsetof(VfxGpuSimulationParams, spawnCount) == 80U);
static_assert(offsetof(VfxGpuSimulationParams, updateFlags) == 96U);
static_assert(offsetof(VfxGpuSimulationParams, curlStrength) == 112U);
static_assert(offsetof(VfxGpuSimulationParams, spawnOpCount) == 144U);
static_assert(offsetof(VfxGpuSimulationParams, ownerRotationX) == 160U);
static_assert(offsetof(VfxGpuSimulationParams,collisionMode)==176U);
static_assert(offsetof(VfxGpuSimulationParams,ownerVelocity)==240U);
static_assert(offsetof(VfxGpuSimulationParams,wakeControls)==256U);
static_assert(offsetof(VfxGpuSimulationParams,colliders)==352U);

struct VfxGpuEmitterBufferDiagnostics final {
    std::uint32_t bufferSetAllocations = 0U;
    std::uint32_t seedUploads = 0U;
    std::uint32_t parameterUploads = 0U;
    std::uint32_t dispatchesRecorded = 0U;
    std::uint32_t rejectedOperations = 0U;
    std::uint32_t lifetimeTableUploads = 0U;
};

/// Persistent GPU resource set for one VFX emitter.
///
/// Binding contract for the first GPU simulation kernel:
///   0 source particle states (readonly Storage)
///   1 destination particle states (writeonly Storage)
///   2 source counters (readonly Storage)
///   3 destination counters (read/write Storage)
///   4 indexed-indirect sprite draw command (IndirectStorage)
///   5 simulation parameters (readonly Storage)
///   6 compacted VfxSpriteGpuInstance output (writeonly Storage)
///   7 immutable lifetime lookup table (readonly Storage)
/// The clear program binds source counters at slot 0, destination counters at slot 1, and the indirect draw command at slot 2.
///
/// This class owns resource lifetime and dispatch recording, not the simulation policy or shader.
/// The caller must compile/validate a real kernel for this ABI and must call RetainIn() on every
/// command buffer that references the resources. No per-frame particle readback is performed.
class VfxGpuEmitterBuffers final {
public:
    explicit VfxGpuEmitterBuffers(IRenderDevice& device) noexcept;
    ~VfxGpuEmitterBuffers() = default;

    VfxGpuEmitterBuffers(const VfxGpuEmitterBuffers&) = delete;
    VfxGpuEmitterBuffers& operator=(const VfxGpuEmitterBuffers&) = delete;
    VfxGpuEmitterBuffers(VfxGpuEmitterBuffers&&) = delete;
    VfxGpuEmitterBuffers& operator=(VfxGpuEmitterBuffers&&) = delete;

    /// Allocates both particle ping-pong buffers, both counter buffers, a three-slot parameter
    /// upload ring, and the indirect draw command. Requires storage buffers and retained buffer leases.
    [[nodiscard]] bool Initialize(std::size_t initialCapacity);
    /// Grows only before initial GPU ownership transfer. Growth after seeding is refused rather
    /// than silently dropping GPU-owned particles; callers must perform an explicit migration.
    [[nodiscard]] bool EnsureCapacity(std::size_t requiredCapacity);
    /// Preflight required alpha view resources before handing off CPU ownership.
    [[nodiscard]] bool EnsureAlphaSort(std::string* outError = nullptr);
    [[nodiscard]] std::shared_ptr<VfxGpuSpriteSort> GetAlphaSort() const noexcept { return m_alphaSort; }
    [[nodiscard]] bool EnsureEventTable(const VfxGpuEventRoutes& routes,std::string* outError=nullptr);
    [[nodiscard]] bool HasEvents()const noexcept{return static_cast<bool>(m_eventLease);}
    [[nodiscard]] const VfxGpuEventRoutes& GetEventRoutes() const noexcept { return m_eventRoutes; }
    [[nodiscard]] bool DrainEvents(std::vector<VFX::VfxSubEmitEvent>& events);
    [[nodiscard]] bool EnsureFluidTable(std::string* outError=nullptr);
    [[nodiscard]] bool HasFluid() const noexcept { return static_cast<bool>(m_fluidLease); }
    [[nodiscard]] BufferHandle GetFluidTable() const noexcept { return m_fluidTable; }
    [[nodiscard]] bool EnsureRibbon(std::string* outError=nullptr);
    [[nodiscard]] std::shared_ptr<VfxGpuRibbon> GetRibbon()const noexcept{return m_ribbon;}
    [[nodiscard]] bool EnsureLighting(std::string* outError=nullptr);
    [[nodiscard]] std::shared_ptr<VfxGpuSpriteLighting> GetLighting() const noexcept {return m_lighting;}

    /// One-time CPU->GPU ownership handoff. Uploads the initial particle snapshot and counters;
    /// subsequent simulation frames must use RecordStep(), not upload particle arrays again.
    [[nodiscard]] bool UploadInitialState(std::span<const VfxGpuParticleState> particles);
    /// Variant used by CPU migration to preserve the emitter's monotonic particle-ID cursor.
    [[nodiscard]] bool UploadInitialState(std::span<const VfxGpuParticleState> particles,
                                          std::uint32_t nextParticleId);
    [[nodiscard]] bool UploadParameters(const VfxGpuSimulationParams& params);
    [[nodiscard]] bool UploadLifetimeTables(const VfxGpuLifetimeTables& tables);
    [[nodiscard]] bool HasLifetimeTables() const noexcept { return m_lifetimeTablesUploaded; }

    /// Records one compute step into the caller's existing command buffer. The compute program
    /// must implement the binding contract above and write the destination counter/draw command.
    /// The ping-pong roles advance only after the dispatch was successfully recorded.
    [[nodiscard]] bool RecordStep(ICommandBuffer& commands,
                                  IComputeSystem& computeSystem,
                                  PipelineHandle clearProgram, PipelineHandle simulationProgram,
                                  PipelineHandle fluidProgram=kInvalidPipelineHandle);

    /// Keeps the current resource generation alive until this command buffer is completed/discarded.
    [[nodiscard]] bool RetainIn(ICommandBuffer& commands) const;

    [[nodiscard]] bool IsInitialized() const noexcept { return m_resourceLease != nullptr; }
    [[nodiscard]] bool HasSeedState() const noexcept { return m_seeded; }
    [[nodiscard]] std::size_t GetCapacity() const noexcept { return m_capacity; }
    [[nodiscard]] BufferHandle GetCurrentParticleBuffer() const noexcept;
    [[nodiscard]] BufferHandle GetNextParticleBuffer() const noexcept;
    [[nodiscard]] BufferHandle GetCurrentCounterBuffer() const noexcept;
    [[nodiscard]] BufferHandle GetNextCounterBuffer() const noexcept;
    [[nodiscard]] BufferHandle GetIndirectDrawCommandBuffer() const noexcept { return m_drawCommand; }
    [[nodiscard]] BufferHandle GetSpriteInstanceBuffer() const noexcept { return m_spriteInstances; }
    [[nodiscard]] std::shared_ptr<void> GetResourceLease() const noexcept { return m_resourceLease; }
    [[nodiscard]] BufferHandle GetParameterBuffer() const noexcept { return m_parameters[m_parameterIndex]; }
    [[nodiscard]] const VfxGpuEmitterBufferDiagnostics& GetDiagnostics() const noexcept {
        return m_diagnostics;
    }

private:
    struct ResourceSet final {
        BufferHandle particles[2]{kInvalidBufferHandle, kInvalidBufferHandle};
        BufferHandle counters[2]{kInvalidBufferHandle, kInvalidBufferHandle};
        BufferHandle drawCommand = kInvalidBufferHandle;
        BufferHandle spriteInstances = kInvalidBufferHandle;
        BufferHandle parameters[3]{kInvalidBufferHandle, kInvalidBufferHandle, kInvalidBufferHandle};
        BufferHandle lifetimeTables = kInvalidBufferHandle;
        std::shared_ptr<void> lease;
    };

    [[nodiscard]] bool AllocateResourceSet(std::size_t capacity, ResourceSet& outSet);
    static void DestroyUnadopted(IRenderDevice& device, ResourceSet& set) noexcept;
    [[nodiscard]] bool ValidateParticle(const VfxGpuParticleState& particle) const noexcept;

    IRenderDevice& m_device;
    BufferHandle m_particles[2]{kInvalidBufferHandle, kInvalidBufferHandle};
    BufferHandle m_counters[2]{kInvalidBufferHandle, kInvalidBufferHandle};
    BufferHandle m_drawCommand = kInvalidBufferHandle;
    BufferHandle m_spriteInstances = kInvalidBufferHandle;
    BufferHandle m_parameters[3]{kInvalidBufferHandle, kInvalidBufferHandle, kInvalidBufferHandle};
    BufferHandle m_lifetimeTables = kInvalidBufferHandle;
    bool m_lifetimeTablesUploaded = false;
    std::uint32_t m_spawnOpCount = 0U;
    std::uint32_t m_parameterIndex = 0U;
    std::shared_ptr<void> m_resourceLease;
    std::shared_ptr<VfxGpuSpriteSort> m_alphaSort;
    std::shared_ptr<VfxGpuSpriteLighting> m_lighting;
    std::shared_ptr<VfxGpuRibbon> m_ribbon;
    BufferHandle m_eventTable=kInvalidBufferHandle;
    std::shared_ptr<void> m_eventLease;
    VfxGpuEventRoutes m_eventRoutes;
    bool m_eventPending=false;
    BufferHandle m_fluidTable=kInvalidBufferHandle;
    std::shared_ptr<void> m_fluidLease;
    bool m_fluidPendingActive=false;
    std::size_t m_capacity = 0U;
    std::uint32_t m_currentIndex = 0U;
    bool m_seeded = false;
    bool m_parametersUploaded = false;
    std::uint32_t m_nextParticleId = 0U;
    std::uint32_t m_pendingSpawnCount = 0U;
    VfxGpuEmitterBufferDiagnostics m_diagnostics{};
};

} // namespace AE::Render
