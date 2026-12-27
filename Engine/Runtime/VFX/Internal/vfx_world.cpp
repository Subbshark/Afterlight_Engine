// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "vfx_world.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <system_error>
#include <utility>

#include "logging_macros.h"
#include "matrix4x4.h"

namespace AE::VFX {
namespace {

constexpr float kMaxInstanceStepDt = 0.1F;
constexpr std::array<std::size_t, 3> kInteractionColliderCaps{8U, 16U, 32U};
constexpr std::array<std::size_t, 3> kQualityParticleBudgets{12'000U, 60'000U, kDefaultVfxGlobalBudget};

struct InteractionNeeds { bool collision{}, wake{}; };
[[nodiscard]] InteractionNeeds SceneInteractionNeeds(const VfxInstance& instance) noexcept {
    InteractionNeeds needs;
    for (std::size_t i = 0; i < instance.GetEmitterCount(); ++i) {
        for (const auto& op : instance.GetProgram(i).particleUpdateOps) {
            needs.collision |= op.type == Asset::ParticleModuleType::CollisionPhysics;
            needs.wake |= op.type == Asset::ParticleModuleType::ObjectWake || op.type == Asset::ParticleModuleType::FluidFlow;
            needs.collision |= op.type == Asset::ParticleModuleType::FluidFlow;
        }
    }
    return needs;
}
[[nodiscard]] bool UsesSceneInteraction(const VfxInstance& instance) noexcept {
    const auto needs = SceneInteractionNeeds(instance);
    return needs.collision || needs.wake;
}

[[nodiscard]] float DistanceToBoundsSq(const Math::Vector3& p, const Math::Aabb& b) noexcept {
    const Math::Vector3 delta{std::max({0.0F, b.min.x-p.x, p.x-b.max.x}),
                              std::max({0.0F, b.min.y-p.y, p.y-b.max.y}),
                              std::max({0.0F, b.min.z-p.z, p.z-b.max.z})};
    return Math::LengthSquared(delta);
}

[[nodiscard]] float ColliderBoundRadius(const VfxColliderVolume& col) noexcept {
    if (col.kind == VfxColliderShapeKind::Box) return std::sqrt(Math::LengthSquared(col.halfExtents));
    if (col.kind == VfxColliderShapeKind::Capsule) return std::max(col.height * 0.5F, col.radius);
    return col.radius;
}

struct ColliderSelection {
    std::array<VfxColliderVolume, 32> volumes{};
    std::array<float, 32> distances{};
    std::array<std::size_t, 32> indices{};
    std::size_t count{};
};

void InsertCollider(ColliderSelection& result, const VfxColliderVolume& col,
                    const float separation, const std::size_t index, const std::size_t cap) noexcept {
    std::size_t insert = result.count;
    while (insert > 0U && (result.distances[insert-1U] > separation ||
           (result.distances[insert-1U] == separation && result.indices[insert-1U] > index))) --insert;
    if (insert >= cap) return;
    if (result.count < cap) ++result.count;
    for (std::size_t j = result.count-1U; j > insert; --j) {
        result.volumes[j] = result.volumes[j-1U];
        result.distances[j] = result.distances[j-1U];
        result.indices[j] = result.indices[j-1U];
    }
    result.volumes[insert] = col;
    result.distances[insert] = separation;
    result.indices[insert] = index;
}

[[nodiscard]] ColliderSelection SelectNearbyColliders(const VfxInstance& instance,
    const VfxOwner& owner, std::span<const VfxColliderVolume> colliders) noexcept {
    ColliderSelection result;
    const auto needs = SceneInteractionNeeds(instance);
    if (colliders.empty() || (!needs.collision && !needs.wake)) return result;
    const auto ownerWorld = Math::Matrix4x4::ComposeTrs(owner.position, owner.rotation, {1.0F,1.0F,1.0F});
    auto bounds = instance.GetFixedBounds().Transform(ownerWorld);
    if (instance.GetLiveCount() > 0U) bounds = bounds.Union(instance.GetLiveBounds());
    // Wake range is bounded to 20 m. Reserve a small fraction for moving surfaces so static
    // geometry cannot crowd all movers out of the Low list. Keep the total work cap unchanged.
    const auto cap = kInteractionColliderCaps[std::min<std::size_t>(2U, owner.qualityLevel)];
    ColliderSelection moving;
    for (std::size_t index = 0; index < colliders.size(); ++index) {
        const auto& col = colliders[index];
        if (!Math::IsFinite(col.center)) continue;
        const bool isMoving = IsVfxColliderMoving(col);
        if (!needs.collision && !isMoving) continue;
        const float outer = ColliderBoundRadius(col);
        const float distance = std::sqrt(DistanceToBoundsSq(col.center, bounds));
        const float separation = std::max(0.0F, distance - outer);
        if (!(separation <= 20.0F)) continue;
        InsertCollider(result, col, separation, index, cap);
        if (needs.collision && needs.wake && isMoving) InsertCollider(moving, col, separation, index, cap / 4U);
    }
    if (moving.count == 0U) return result;
    // Keep the chosen movers, then fill remaining slots with the nearest candidates, without duplicates.
    ColliderSelection merged;
    for (std::size_t i = 0; i < moving.count; ++i)
        InsertCollider(merged, moving.volumes[i], moving.distances[i], moving.indices[i], cap);
    for (std::size_t i = 0; i < result.count && merged.count < cap; ++i) {
        if (std::find(moving.indices.begin(), moving.indices.begin() + moving.count, result.indices[i]) !=
            moving.indices.begin() + moving.count) continue;
        InsertCollider(merged, result.volumes[i], result.distances[i], result.indices[i], cap);
    }
    return merged;
}

[[nodiscard]] bool IsSafeAssetQueryPath(const std::string_view assetPath) noexcept {
    if (assetPath.empty() || assetPath.find('\0') != std::string_view::npos) {
        return false;
    }
    return true;
}

[[nodiscard]] std::string NormalizeCacheKey(const std::filesystem::path& resolvedPath) {
    std::error_code ec;
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(resolvedPath, ec);
    if (!ec && !canonical.empty()) {
        return canonical.generic_string();
    }
    return resolvedPath.lexically_normal().generic_string();
}

void AdvanceInstanceByTotalDt(VfxInstance& instance,
                                 float totalDt,
                                 const VfxOwner& owner,
                                 const float externalSpawnScale,
                                 const std::span<const VfxColliderVolume> sceneColliders,
                                 const VfxInstance::SubstepHook& beforeSubstep) {
    while (totalDt > 1e-6F) {
        const float stepDt = std::min(totalDt, kMaxInstanceStepDt);
        instance.Tick(stepDt, owner, externalSpawnScale, sceneColliders,beforeSubstep);
        totalDt -= stepDt;
    }
}

[[nodiscard]] bool ValidateAndPrecompileAsset(const Asset::ParticleSystemAsset& asset,
                                                 const VfxCompileContext& compileContext) {
    if (!Asset::IsParticleSystemAssetValid(asset)) {
        return false;
    }
    std::vector<ParticleCompileMessage> messages;
    for (std::size_t idx = 0U; idx < asset.emitters.size(); ++idx) {
        ParticleProgram program;
        if (!CompileParticleEmitter(asset, idx, compileContext, program, messages)) {
            return false;
        }
    }
    return true;
}

} // namespace

VfxWorld::VfxWorld() {
#if defined(__ANDROID__)
    m_qualityLevel = 0U;
#else
    m_qualityLevel = 2U;
#endif
    m_stats.globalBudget = m_globalBudget;
    m_stats.effectiveBudget = GetEffectiveParticleBudget();
}

void VfxWorld::SetProjectRoot(const std::filesystem::path& projectRoot) {
    m_projectRoot = projectRoot;
}

void VfxWorld::SetContentRoot(const std::filesystem::path& contentRoot) {
    m_contentRoot = contentRoot;
}

void VfxWorld::SetGlobalParticleBudget(const std::size_t maxLiveParticles) noexcept {
    m_globalBudget = maxLiveParticles;
    m_stats.globalBudget = maxLiveParticles;
    m_stats.effectiveBudget = GetEffectiveParticleBudget();
}

void VfxWorld::SetQualityLevel(const std::uint8_t level) noexcept {
    const auto next=std::min<std::uint8_t>(level, 2U);
    if (next != m_qualityLevel) {
        for (auto& slot:m_slots) if (slot.active) slot.instance.AssignFluidFieldBudget(0U);
    }
    m_qualityLevel = next;
    m_stats.effectiveBudget = GetEffectiveParticleBudget();
}

void VfxWorld::ClearCache() {
    m_assetCache.clear();
    UpdateSummaryStats();
}

std::filesystem::path VfxWorld::ResolveAssetPath(const std::string_view assetPath) const {
    if (!IsSafeAssetQueryPath(assetPath)) {
        return {};
    }
    const std::filesystem::path rel(assetPath);
    const auto checkRegular = [](const std::filesystem::path& candidate) -> bool {
        std::error_code ec;
        return std::filesystem::is_regular_file(candidate, ec) && !ec;
    };

    if (rel.is_absolute()) {
        return checkRegular(rel) ? rel : std::filesystem::path{};
    }

    if (!m_contentRoot.empty() && checkRegular(m_contentRoot / rel)) {
        return m_contentRoot / rel;
    }

    if (!m_projectRoot.empty()) {
        for (const std::filesystem::path& candidate : {
                 m_projectRoot / rel,
                 m_projectRoot / "content" / rel,
                 m_projectRoot / "assets" / rel,
             }) {
            if (checkRegular(candidate)) {
                return candidate;
            }
        }
    }

    for (const std::filesystem::path& candidate : {
             rel,
             std::filesystem::path("content") / rel,
             std::filesystem::path("assets") / rel,
         }) {
        if (checkRegular(candidate)) {
            return candidate;
        }
    }

    return {};
}

VfxHandle VfxWorld::Spawn(const std::string_view assetPath,
                                   const VfxOwner& owner,
                                   const std::uint64_t attachEntityKey,
                                   const std::uint32_t instanceSeed,
                                   const std::span<const Asset::ParticleUserParameter> initialOverrides) {
    const std::filesystem::path resolved = ResolveAssetPath(assetPath);
    if (resolved.empty()) {
        AE_WARNING("VfxWorld: could not resolve particle system asset path \"{}\"", assetPath);
        return kInvalidVfxHandle;
    }

    const std::string cacheKey = NormalizeCacheKey(resolved);
    auto cacheIt = m_assetCache.find(cacheKey);
    if (cacheIt == m_assetCache.end()) {
        Asset::ParticleSystemAsset loadedAsset;
        if (!Asset::LoadParticleSystemAsset(resolved, loadedAsset)) {
            AE_WARNING("VfxWorld: failed to load particle system asset \"{}\"", resolved.string());
            return kInvalidVfxHandle;
        }
        const VfxCompileContext compileContext{m_projectRoot, m_contentRoot};
        if (!ValidateAndPrecompileAsset(loadedAsset, compileContext)) {
            AE_WARNING("VfxWorld: failed to compile particle system asset \"{}\"", resolved.string());
            return kInvalidVfxHandle;
        }

        std::error_code ec;
        CachedAssetEntry entry;
        entry.resolvedDiskPath = resolved;
        entry.isDiskAsset = true;
        entry.lastWriteTime = std::filesystem::last_write_time(resolved, ec);
        entry.fileSize = ec ? 0U : std::filesystem::file_size(resolved, ec);
        entry.asset = std::move(loadedAsset);
        cacheIt = m_assetCache.emplace(cacheKey, std::move(entry)).first;
    }

    return AllocateAndInitializeSlot(cacheKey, cacheIt->second.asset, owner, attachEntityKey, instanceSeed, initialOverrides);
}

VfxHandle VfxWorld::SpawnFromAsset(const std::string_view cacheKey,
                                            const Asset::ParticleSystemAsset& system,
                                            const VfxOwner& owner,
                                            const std::uint64_t attachEntityKey,
                                            const std::uint32_t instanceSeed,
                                   const std::span<const Asset::ParticleUserParameter> initialOverrides) {
    std::string normalizedKey;
    if (!cacheKey.empty()) {
        normalizedKey.assign(cacheKey);
        auto it = m_assetCache.find(normalizedKey);
        if (it == m_assetCache.end()) {
            const VfxCompileContext compileContext{m_projectRoot, m_contentRoot};
            if (!ValidateAndPrecompileAsset(system, compileContext)) {
                return kInvalidVfxHandle;
            }
            CachedAssetEntry entry;
            entry.isDiskAsset = false;
            entry.asset = system;
            m_assetCache.emplace(normalizedKey, std::move(entry));
        }
    }
    return AllocateAndInitializeSlot(normalizedKey, system, owner, attachEntityKey, instanceSeed, initialOverrides);
}

bool VfxWorld::Stop(const VfxHandle handle) noexcept {
    InstanceSlot* const slot = ResolveSlot(handle);
    if (slot == nullptr) {
        return false;
    }
    slot->instance.Stop();
    if (!slot->instance.IsAlive()) {
        RetireSlot(handle.index, *slot);
        UpdateSummaryStats();
    }
    return true;
}

bool VfxWorld::Kill(const VfxHandle handle) noexcept {
    InstanceSlot* const slot = ResolveSlot(handle);
    if (slot == nullptr) {
        return false;
    }
    slot->instance.Kill();
    RetireSlot(handle.index, *slot);
    UpdateSummaryStats();
    return true;
}

void VfxWorld::ClearAllInstances() noexcept {
    for (std::uint32_t idx = 0U; idx < static_cast<std::uint32_t>(m_slots.size()); ++idx) {
        if (m_slots[idx].active) {
            m_slots[idx].instance.Kill();
            RetireSlot(idx, m_slots[idx]);
        }
    }
    UpdateSummaryStats();
}

bool VfxWorld::IsAlive(const VfxHandle handle) const noexcept {
    const InstanceSlot* const slot = ResolveSlot(handle);
    return slot != nullptr && slot->instance.IsAlive();
}

bool VfxWorld::SetProfilingEnabled(const VfxHandle handle, const bool enabled) noexcept {
    InstanceSlot* const slot = ResolveSlot(handle);
    if (slot == nullptr) {
        return false;
    }
    slot->instance.SetProfilingEnabled(enabled);
    return true;
}

bool VfxWorld::SetOwner(const VfxHandle handle, const VfxOwner& owner) noexcept {
    InstanceSlot* const slot = ResolveSlot(handle);
    if (slot == nullptr) {
        return false;
    }
    slot->owner = owner;
    slot->owner.qualityLevel = m_qualityLevel;
    return true;
}

bool VfxWorld::SetAuthoredParameters(const VfxHandle handle,
    const std::span<const Asset::ParticleUserParameter> values) {
    auto* slot=ResolveSlot(handle);
    if(!slot)return false;
    if(std::equal(values.begin(),values.end(),slot->authoredOverrides.begin(),slot->authoredOverrides.end()))return true;
    if(!Asset::IsParticleParameterOverrideListValid(values))return false;
    slot->authoredOverrides.assign(values.begin(),values.end());
    slot->instance.ClearParameterOverrides();
    slot->instance.ApplyParameterValues(slot->authoredOverrides);
    ApplyParameterOverrides(slot->instance,slot->parameterOverrides);
    return true;
}

bool VfxWorld::SetParameterFloat(const VfxHandle handle,
                                       const std::string_view name,
                                       const float value) {
    InstanceSlot* const slot = ResolveSlot(handle);
    if (slot == nullptr || !slot->instance.SetParameterFloat(name, value)) {
        return false;
    }
    ParameterOverride overrideEntry;
    overrideEntry.type = Asset::ParticleUserParameterType::Float;
    overrideEntry.vector.x = value;
    slot->parameterOverrides[std::string(name)] = overrideEntry;
    return true;
}

bool VfxWorld::SetParameterVector(const VfxHandle handle,
                                        const std::string_view name,
                                        const Math::Vector3& value) {
    InstanceSlot* const slot = ResolveSlot(handle);
    if (slot == nullptr || !slot->instance.SetParameterVector(name, value)) {
        return false;
    }
    ParameterOverride overrideEntry;
    overrideEntry.type = Asset::ParticleUserParameterType::Vector;
    overrideEntry.vector = value;
    slot->parameterOverrides[std::string(name)] = overrideEntry;
    return true;
}

bool VfxWorld::SetParameterColor(const VfxHandle handle,
                                       const std::string_view name,
                                       const Math::Color& color,
                                       const float alpha) {
    InstanceSlot* const slot = ResolveSlot(handle);
    if (slot == nullptr || !slot->instance.SetParameterColor(name, color, alpha)) {
        return false;
    }
    ParameterOverride overrideEntry;
    overrideEntry.type = Asset::ParticleUserParameterType::Color;
    overrideEntry.vector = Math::Vector3{color.r, color.g, color.b};
    overrideEntry.alpha = alpha;
    slot->parameterOverrides[std::string(name)] = overrideEntry;
    return true;
}

bool VfxWorld::SetParameterBool(const VfxHandle handle,
                                      const std::string_view name,
                                      const bool value) {
    InstanceSlot* const slot = ResolveSlot(handle);
    if (slot == nullptr || !slot->instance.SetParameterBool(name, value)) {
        return false;
    }
    ParameterOverride overrideEntry;
    overrideEntry.type = Asset::ParticleUserParameterType::Bool;
    overrideEntry.vector.x = value ? 1.0F : 0.0F;
    slot->parameterOverrides[std::string(name)] = overrideEntry;
    return true;
}

bool VfxWorld::SetParameterInt(const VfxHandle handle,
                                     const std::string_view name,
                                     const std::int32_t value) {
    InstanceSlot* const slot = ResolveSlot(handle);
    if (slot == nullptr || !slot->instance.SetParameterInt(name, value)) {
        return false;
    }
    ParameterOverride overrideEntry;
    overrideEntry.type = Asset::ParticleUserParameterType::Int;
    overrideEntry.vector.x = static_cast<float>(value);
    slot->parameterOverrides[std::string(name)] = overrideEntry;
    return true;
}

std::size_t VfxWorld::PollHotReload() {
    std::size_t reloadedCount = 0U;
    const VfxCompileContext compileContext{m_projectRoot, m_contentRoot};

    for (auto& [key, entry] : m_assetCache) {
        if (!entry.isDiskAsset || entry.resolvedDiskPath.empty()) {
            continue;
        }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(entry.resolvedDiskPath, ec) || ec) {
            continue;
        }
        const auto currentWriteTime = std::filesystem::last_write_time(entry.resolvedDiskPath, ec);
        if (ec) {
            continue;
        }
        const auto currentFileSize = std::filesystem::file_size(entry.resolvedDiskPath, ec);
        if (ec) {
            continue;
        }
        if (currentWriteTime == entry.lastWriteTime && currentFileSize == entry.fileSize) {
            continue;
        }

        Asset::ParticleSystemAsset newAsset;
        if (!Asset::LoadParticleSystemAsset(entry.resolvedDiskPath, newAsset) ||
            !ValidateAndPrecompileAsset(newAsset, compileContext)) {
            AE_WARNING("VfxWorld: hot reload of \"{}\" failed validation/compile; keeping previous version",
                        entry.resolvedDiskPath.string());
            continue;
        }

        entry.asset = std::move(newAsset);
        entry.lastWriteTime = currentWriteTime;
        entry.fileSize = currentFileSize;
        ++reloadedCount;
        ++m_stats.hotReloadCount;

        for (InstanceSlot& slot : m_slots) {
            if (!slot.active || slot.cacheKey != key) {
                continue;
            }
            VfxOwner effectiveOwner = slot.owner;
            effectiveOwner.qualityLevel = m_qualityLevel;
            VfxInstance rebuilt;
            const auto other=GetBudgetParticleCount()-slot.instance.GetBudgetParticleCount();
            const auto budget=GetEffectiveParticleBudget();
            rebuilt.SetBudgetLimit(other<budget?budget-other:0U);
            effectiveOwner.fluidFieldBudget=0U;
            // Both placement values and script values must be present before warm-up.
            std::vector<Asset::ParticleUserParameter> initial=slot.authoredOverrides;
            for(const auto& [name,value]:slot.parameterOverrides)
                initial.push_back({name,value.type,value.vector,value.alpha});
            if (rebuilt.Initialize(entry.asset, effectiveOwner, slot.instanceSeed, compileContext,nullptr,initial)) {
                m_stats.budgetDeniedBirths+=rebuilt.GetBudgetDeniedBirths();
                slot.instance = std::move(rebuilt);
                slot.outOfFrustumFrameCounter = 0U;
                slot.accumulatedOutOfFrustumDt = 0.0F;
            }
        }
    }

    if (reloadedCount > 0U) {
        UpdateSummaryStats();
    }
    return reloadedCount;
}

void VfxWorld::SetSceneColliders(std::vector<VfxColliderVolume> colliders) {
    m_sceneColliders = std::move(colliders);
}

bool VfxWorld::RequiresSceneInteraction() const noexcept {
    for (const auto& slot : m_slots) {
        if (slot.active && slot.instance.IsAlive() && UsesSceneInteraction(slot.instance)) return true;
    }
    return false;
}

void VfxWorld::ClearSceneColliders() noexcept {
    m_sceneColliders.clear();
}

std::size_t VfxWorld::GetEffectiveParticleBudget() const noexcept {
    return std::min(m_globalBudget,kQualityParticleBudgets[m_qualityLevel]);
}
std::size_t VfxWorld::GetBudgetParticleCount() const noexcept {
    std::size_t count=0U;
    for(const auto& slot:m_slots)if(slot.active)count+=slot.instance.GetBudgetParticleCount();
    return count;
}

void VfxWorld::Tick(const float dt, const VfxFrameView& frameView, const SubstepHook& beforeSubstep) {
    if (!std::isfinite(dt) || dt < 0.0F) {
        return;
    }
    if (!m_assetCache.empty()) {
        constexpr float kHotReloadPollIntervalSeconds = 0.5F;
        m_hotReloadPollAccumulator += dt;
        if (m_hotReloadPollAccumulator >= kHotReloadPollIntervalSeconds) {
            m_hotReloadPollAccumulator = 0.0F;
            (void)PollHotReload();
        }
    }

    std::size_t liveParticlesBeforeTick = 0U;
    m_activeSlotIndicesScratch.clear();
    m_activeSlotIndicesScratch.reserve(m_slots.size());
    for (std::uint32_t idx = 0U; idx < static_cast<std::uint32_t>(m_slots.size()); ++idx) {
        InstanceSlot& slot = m_slots[idx];
        if (!slot.active) {
            continue;
        }
        if (!slot.instance.IsAlive()) {
            RetireSlot(idx, slot);
            continue;
        }
        liveParticlesBeforeTick += slot.instance.GetBudgetParticleCount();
        m_activeSlotIndicesScratch.push_back(idx);
    }

    const std::size_t qualityBudget = GetEffectiveParticleBudget();
    float budgetScale = 1.0F;
    if (qualityBudget == 0U) {
        budgetScale = 0.0F;
    } else if (liveParticlesBeforeTick > qualityBudget) {
        budgetScale = static_cast<float>(qualityBudget) / static_cast<float>(liveParticlesBeforeTick);
    }
    m_stats.lastBudgetScale = budgetScale;

    // Retain only the best bounded candidates, not an unbounded sorted per-frame allocation.
    // Visibility and active gas win over dormant/offscreen slots. Existing fields have a
    // stable tie preference so small camera movements do not continuously reallocate flow.
    struct FlowCandidate { std::uint32_t index{}; std::size_t requested{}; int relevance{}; bool resident{}; float distance{}; };
    std::array<FlowCandidate,8U> flowCandidates{};
    std::size_t flowCount=0U;
    const std::size_t maxFields=m_qualityLevel==0U?0U:(m_qualityLevel==1U?4U:8U);
    const auto better=[](const FlowCandidate& a,const FlowCandidate& b) {
        if(a.relevance!=b.relevance) return a.relevance<b.relevance;
        if(a.resident!=b.resident) return a.resident;
        if(a.distance!=b.distance) return a.distance<b.distance;
        return a.index<b.index;
    };
    for(const auto idx:m_activeSlotIndicesScratch) {
        auto& slot=m_slots[idx];slot.owner.fluidFieldBudget=0U;
        const auto requested=slot.instance.GetFluidEmitterCount();
        if(maxFields==0U||requested==0U) continue;
        int relevance=slot.instance.GetLiveCount()>0U?0:1;
        float distance=0.0F;
        if(frameView.hasCamera) {
            const auto world= Math::Matrix4x4::ComposeTrs(slot.owner.position,slot.owner.rotation,{1,1,1});
            const auto bounds=slot.instance.GetFixedBounds().Transform(world);
            distance=Math::LengthSquared(slot.owner.position-frameView.cameraPosition);
            if(!std::isfinite(distance)) distance=std::numeric_limits<float>::max();
            const float cull=slot.instance.GetScalability(m_qualityLevel).cullDistance;
            if(cull>0.0F&&distance>cull*cull) relevance+=4;
            else if(!frameView.frustum.Intersects(bounds)) relevance+=2;
        }
        const FlowCandidate candidate{idx,requested,relevance,slot.instance.GetFluidCellCount()>0U,distance};
        std::size_t pos=flowCount;
        while(pos>0U&&better(candidate,flowCandidates[pos-1U])) --pos;
        if(pos>=maxFields) continue;
        if(flowCount<maxFields) ++flowCount;
        for(std::size_t j=flowCount-1U;j>pos;--j) flowCandidates[j]=flowCandidates[j-1U];
        flowCandidates[pos]=candidate;
    }
    auto fluidBudget=maxFields;
    // Within one relevance class, offer one field per instance before extra emitters.
    for(std::size_t first=0U;first<flowCount&&fluidBudget>0U;) {
        std::size_t end=first+1U;while(end<flowCount&&flowCandidates[end].relevance==flowCandidates[first].relevance)++end;
        bool allocated=true;
        while(allocated&&fluidBudget>0U) {
            allocated=false;
            for(std::size_t i=first;i<end&&fluidBudget>0U;++i) {
                auto& budget=m_slots[flowCandidates[i].index].owner.fluidFieldBudget;
                if(budget<flowCandidates[i].requested) {++budget;--fluidBudget;allocated=true;}
            }
        }
        first=end;
    }
    // Revoke every non-admitted field before any new field can allocate, even when culled.
    for(const auto idx:m_activeSlotIndicesScratch) {
        auto& slot=m_slots[idx];slot.instance.AssignFluidFieldBudget(slot.owner.fluidFieldBudget);
    }
    // Four relevance buckets. Retain stable round-robin order within each
    // bucket and reuse scratch storage rather than sorting/allocating per slot.
    for(const auto idx:m_activeSlotIndicesScratch){
        auto& slot=m_slots[idx];slot.budgetRelevance=0U;
        if(!frameView.hasCamera)continue;
        const auto matrix=Math::Matrix4x4::ComposeTrs(slot.owner.position,slot.owner.rotation,{1,1,1});
        if(!frameView.frustum.Intersects(slot.instance.GetFixedBounds().Transform(matrix)))slot.budgetRelevance+=2U;
        const float cull=slot.instance.GetScalability(m_qualityLevel).cullDistance;
        const float distanceSq=Math::LengthSquared(slot.owner.position-frameView.cameraPosition);
        if(cull>0.F&&distanceSq>0.36F*cull*cull)++slot.budgetRelevance;
    }
    m_budgetOrderScratch.clear();
    m_budgetOrderScratch.reserve(m_activeSlotIndicesScratch.size());
    if(!m_activeSlotIndicesScratch.empty()){
        const auto count=m_activeSlotIndicesScratch.size();
        const auto start=m_budgetCursor++%count;
        for(unsigned bucket=0;bucket<4U;++bucket)for(std::size_t j=0;j<count;++j){
            const auto idx=m_activeSlotIndicesScratch[(start+j)%count];
            if(m_slots[idx].budgetRelevance==bucket)m_budgetOrderScratch.push_back(idx);
        }
    }
    std::size_t worldCharge=liveParticlesBeforeTick;
    for (const std::uint32_t idx : m_budgetOrderScratch) {
        InstanceSlot& slot = m_slots[idx];
        const auto chargeBefore=slot.instance.GetBudgetParticleCount();
        const auto otherCharge=worldCharge-chargeBefore;
        slot.instance.SetBudgetLimit(otherCharge<qualityBudget?qualityBudget-otherCharge:0U);
        const auto deniedBefore=slot.instance.GetBudgetDeniedBirths();
        VfxOwner effectiveOwner = slot.owner;
        effectiveOwner.qualityLevel = m_qualityLevel;

        float instanceSpawnScale = budgetScale;
        const Asset::ParticleScalability& scalability = slot.instance.GetScalability(m_qualityLevel);
        const auto nearby = SelectNearbyColliders(slot.instance, effectiveOwner, m_sceneColliders);
        const auto advanceInstance = [&](const float totalDt) {
            const bool profiling = slot.instance.IsProfilingEnabled();
            if (profiling) {
                slot.instance.BeginProfilingFrame();
            }
            VfxInstance::SubstepHook hook;
            if (beforeSubstep) {
                hook=[&](VfxInstance& instance,float stepDt,const VfxOwner& owner,float scale) {
                    beforeSubstep(VfxHandle{idx,slot.generation},instance,stepDt,owner,scale,
                        {nearby.volumes.data(),nearby.count});
                };
            }
            AdvanceInstanceByTotalDt(slot.instance, totalDt, effectiveOwner, instanceSpawnScale,
                                     std::span<const VfxColliderVolume>{nearby.volumes.data(), nearby.count},hook);
            if (profiling) {
                slot.instance.EndProfilingFrame();
            }
        };
        if (frameView.hasCamera && scalability.cullDistance > 0.0F) {
            const float distSq = Math::LengthSquared(effectiveOwner.position - frameView.cameraPosition);
            const float cullDistSq = scalability.cullDistance * scalability.cullDistance;
            if (distSq >= cullDistSq) {
                instanceSpawnScale = 0.0F;
                ++m_stats.distanceCulledSpawns;
            } else if(distSq>0.36F*cullDistSq) {
                const float fraction=std::clamp((scalability.cullDistance-std::sqrt(distSq))/
                    (0.4F*scalability.cullDistance),0.F,1.F);
                instanceSpawnScale*=fraction*fraction*(3.F-2.F*fraction);
            }
        }

        bool inFrustum = true;
        if (frameView.hasCamera) {
            const Math::Matrix4x4 ownerWorld = Math::Matrix4x4::ComposeTrs(
                effectiveOwner.position, effectiveOwner.rotation, Math::Vector3{1.0F, 1.0F, 1.0F});
            const Math::Aabb worldBounds = slot.instance.GetFixedBounds().Transform(ownerWorld);
            inFrustum = frameView.frustum.Intersects(worldBounds);
        }

        if (inFrustum) {
            const float stepDt = dt + slot.accumulatedOutOfFrustumDt;
            slot.accumulatedOutOfFrustumDt = 0.0F;
            slot.outOfFrustumFrameCounter = 0U;
            if (stepDt > 0.0F) {
                advanceInstance(stepDt);
            }
        } else {
            slot.accumulatedOutOfFrustumDt += dt;
            ++slot.outOfFrustumFrameCounter;
            if (slot.outOfFrustumFrameCounter >= 4U) {
                const float stepDt = slot.accumulatedOutOfFrustumDt;
                slot.accumulatedOutOfFrustumDt = 0.0F;
                slot.outOfFrustumFrameCounter = 0U;
                if (stepDt > 0.0F) {
                    advanceInstance(stepDt);
                }
            } else {
                ++m_stats.quarterRateSkippedTicks;
            }
        }

        m_stats.budgetDeniedBirths+=slot.instance.GetBudgetDeniedBirths()-deniedBefore;
        if (!slot.instance.IsAlive()) {
            RetireSlot(idx, slot);worldCharge=otherCharge;
        } else worldCharge=otherCharge+slot.instance.GetBudgetParticleCount();
    }

    UpdateSummaryStats();
}

VfxInstance* VfxWorld::TryGetInstance(const VfxHandle handle) noexcept {
    InstanceSlot* const slot = ResolveSlot(handle);
    return slot != nullptr ? &slot->instance : nullptr;
}

const VfxInstance* VfxWorld::TryGetInstance(const VfxHandle handle) const noexcept {
    const InstanceSlot* const slot = ResolveSlot(handle);
    return slot != nullptr ? &slot->instance : nullptr;
}

const VfxOwner* VfxWorld::TryGetOwner(const VfxHandle handle) const noexcept {
    const InstanceSlot* const slot = ResolveSlot(handle);
    return slot != nullptr ? &slot->owner : nullptr;
}

void VfxWorld::CollectActiveInstances(std::vector<VfxActiveInstanceRef>& out) const {
    out.clear();
    out.reserve(m_stats.activeInstanceCount);
    for (std::uint32_t idx = 0U; idx < static_cast<std::uint32_t>(m_slots.size()); ++idx) {
        const InstanceSlot& slot = m_slots[idx];
        if (!slot.active || !slot.instance.IsAlive()) {
            continue;
        }
        out.push_back(VfxActiveInstanceRef{
            VfxHandle{idx, slot.generation},
            &slot.instance,
            &slot.owner,
            slot.attachEntityKey,
        });
    }
}

VfxWorld::InstanceSlot* VfxWorld::ResolveSlot(const VfxHandle handle) noexcept {
    if (!handle.IsValid() || handle.index >= m_slots.size()) {
        return nullptr;
    }
    InstanceSlot& slot = m_slots[handle.index];
    if (!slot.active || slot.generation != handle.generation) {
        return nullptr;
    }
    return &slot;
}

const VfxWorld::InstanceSlot* VfxWorld::ResolveSlot(const VfxHandle handle) const noexcept {
    if (!handle.IsValid() || handle.index >= m_slots.size()) {
        return nullptr;
    }
    const InstanceSlot& slot = m_slots[handle.index];
    if (!slot.active || slot.generation != handle.generation) {
        return nullptr;
    }
    return &slot;
}

void VfxWorld::RetireSlot(const std::uint32_t slotIndex, InstanceSlot& slot) noexcept {
    if (!slot.active) {
        return;
    }
    slot.active = false;
    slot.cacheKey.clear();
    slot.attachEntityKey = 0ULL;
    slot.outOfFrustumFrameCounter = 0U;
    slot.accumulatedOutOfFrustumDt = 0.0F;
    slot.authoredOverrides.clear();
    slot.parameterOverrides.clear();
    ++slot.generation;
    if (slot.generation == 0U) {
        slot.generation = 1U;
    }
    m_freeSlotIndices.push_back(slotIndex);
}

VfxHandle VfxWorld::AllocateAndInitializeSlot(const std::string& cacheKey,
                                                       const Asset::ParticleSystemAsset& asset,
                                                       const VfxOwner& owner,
                                                       const std::uint64_t attachEntityKey,
                                                       const std::uint32_t instanceSeed,
                                                       const std::span<const Asset::ParticleUserParameter> initialOverrides) {
    VfxOwner effectiveOwner = owner;
    effectiveOwner.qualityLevel = m_qualityLevel;

    std::uint32_t seedToUse = instanceSeed;
    if (seedToUse == 0U) {
        seedToUse = m_nextAutoSeed++;
        if (m_nextAutoSeed == 0U) {
            m_nextAutoSeed = 1U;
        }
    }

    VfxInstance newInstance;
    const auto used=GetBudgetParticleCount(),budget=GetEffectiveParticleBudget();
    newInstance.SetBudgetLimit(used<budget?budget-used:0U);
    const VfxCompileContext compileContext{m_projectRoot, m_contentRoot};
    effectiveOwner.fluidFieldBudget=0U;
    if (!Asset::IsParticleParameterOverrideListValid(initialOverrides) ||
        !newInstance.Initialize(asset, effectiveOwner, seedToUse, compileContext,nullptr,initialOverrides)) {
        return kInvalidVfxHandle;
    }

    std::uint32_t slotIndex = 0U;
    if (!m_freeSlotIndices.empty()) {
        slotIndex = m_freeSlotIndices.back();
        m_freeSlotIndices.pop_back();
    } else {
        slotIndex = static_cast<std::uint32_t>(m_slots.size());
        m_slots.emplace_back();
    }

    InstanceSlot& slot = m_slots[slotIndex];
    if (slot.generation == 0U) {
        slot.generation = 1U;
    }
    slot.active = true;
    slot.cacheKey = cacheKey;
    slot.owner = effectiveOwner;
    slot.attachEntityKey = attachEntityKey;
    slot.instanceSeed = seedToUse;
    slot.outOfFrustumFrameCounter = 0U;
    slot.accumulatedOutOfFrustumDt = 0.0F;
    slot.authoredOverrides.assign(initialOverrides.begin(),initialOverrides.end());
    slot.parameterOverrides.clear();
    m_stats.budgetDeniedBirths+=newInstance.GetBudgetDeniedBirths();
    slot.instance = std::move(newInstance);

    UpdateSummaryStats();
    return VfxHandle{slotIndex, slot.generation};
}

void VfxWorld::ApplyParameterOverrides(
    VfxInstance& instance,
    const std::map<std::string, ParameterOverride, std::less<>>& overrides) noexcept {
    for (const auto& [name, entry] : overrides) {
        const Asset::ParticleUserParameter value{name,entry.type,entry.vector,entry.alpha};
        instance.ApplyParameterValues(std::span<const Asset::ParticleUserParameter>(&value,1U));
    }
}

void VfxWorld::UpdateSummaryStats() noexcept {
    std::size_t activeCount = 0U;
    std::size_t totalLive = 0U,charged=0U,gpuReserved=0U;
    for (const InstanceSlot& slot : m_slots) {
        if (!slot.active) {
            continue;
        }
        ++activeCount;
        totalLive += slot.instance.GetLiveCount();
        charged+=slot.instance.GetBudgetParticleCount();
        gpuReserved+=slot.instance.GetGpuReservedSlots();
    }
    m_stats.activeInstanceCount = activeCount;
    m_stats.cachedAssetCount = m_assetCache.size();
    m_stats.totalLiveParticles = totalLive;
    m_stats.globalBudget = m_globalBudget;
    m_stats.effectiveBudget=GetEffectiveParticleBudget();
    m_stats.chargedParticles=charged;
    m_stats.gpuReservedSlots=gpuReserved;
}

} // namespace AE::VFX
