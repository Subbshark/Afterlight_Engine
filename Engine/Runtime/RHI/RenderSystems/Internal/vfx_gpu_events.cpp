// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_gpu_events.h"
#include <algorithm>
#include <limits>
namespace AE::Render {
bool BuildVfxGpuEventRoutes(const VFX::ParticleProgram& program,VfxGpuEventRoutes& out) noexcept {
    VfxGpuEventRoutes candidate;
    for(const auto& op:program.particleUpdateOps){
        const bool collision=op.type==Asset::ParticleModuleType::EventOnCollision;
        if(!collision&&op.type!=Asset::ParticleModuleType::EventOnDeath)continue;
        if(op.intA<=0||op.targetEmitterIndex==std::numeric_limits<std::uint32_t>::max())return false;
        auto& target=collision?candidate.collisionTarget:candidate.deathTarget;
        auto& count=collision?candidate.collisionCount:candidate.deathCount;
        if(count)return false;
        target=op.targetEmitterIndex;count=static_cast<std::uint32_t>(op.intA);
    }
    if(candidate.Enabled()&&(!program.maxParticles||program.maxParticles>kVfxGpuEventSourceCapacity))return false;
    out=candidate;return true;
}
bool DecodeVfxGpuEvents(std::span<const VfxGpuEventRecord> source,const VfxGpuEventRoutes& routes,
    std::vector<VFX::VfxSubEmitEvent>& out){
    if(source.size()>2U*kVfxGpuEventSourceCapacity)return false;
    std::vector<VfxGpuEventRecord> sorted(source.begin(),source.end());
    std::sort(sorted.begin(),sorted.end(),[](const auto& a,const auto& b){
        return a.meta[1]!=b.meta[1]?a.meta[1]<b.meta[1]:a.meta[0]<b.meta[0];});
    std::vector<VFX::VfxSubEmitEvent> decoded;decoded.reserve(sorted.size());
    std::uint32_t lastId=0U,lastKind=0U;
    bool haveLast=false;
    for(const auto& r:sorted){
        const auto kind=r.meta[0],id=r.meta[1];
        // IDs start at zero in the existing CPU emitter and must survive GPU migration.
        if((kind!=1U&&kind!=2U)||(haveLast&&lastId==id&&lastKind==kind))return false;
        const auto target=kind==1U?routes.collisionTarget:routes.deathTarget;
        const auto count=kind==1U?routes.collisionCount:routes.deathCount;
        const Math::Vector3 pos{r.position[0],r.position[1],r.position[2]};
        if(!count||r.meta[2]!=target||r.meta[3]!=count||!Math::IsFinite(pos))return false;
        decoded.push_back({target,count,pos});lastId=id;lastKind=kind;haveLast=true;
    }
    out=std::move(decoded);return true;
}
}
