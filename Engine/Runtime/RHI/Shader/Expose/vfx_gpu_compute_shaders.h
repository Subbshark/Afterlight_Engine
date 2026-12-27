// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <string_view>

namespace AE::Render::Shader::VfxGpu {

/// Desktop OpenGL 4.3 first implementation. Vulkan remains on CPU fallback until matching baked
/// SPIR-V is generated and portability tests cover this exact source.
inline constexpr std::string_view kClearCounters = R"GLSL(#version 430 core
layout(local_size_x = 1) in;

layout(std430, binding = 0) readonly buffer SourceCounterBlock {
    uint sourceLiveCount;
    uint sourceNextParticleId;
    uint sourceSpawnOverflowCount;
    uint sourceReserved;
} sourceCounters;

layout(std430, binding = 1) buffer DestinationCounterBlock {
    uint liveCount;
    uint nextParticleId;
    uint spawnOverflowCount;
    uint reserved;
} destinationCounters;

layout(std430, binding = 2) buffer DrawCommandBlock {
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
} drawCommand;

void main() {
    destinationCounters.liveCount = 0u;
    destinationCounters.nextParticleId = sourceCounters.sourceNextParticleId;
    destinationCounters.spawnOverflowCount = 0u;
    destinationCounters.reserved = 0u;
    drawCommand.instanceCount = 0u;
}
)GLSL";

/// One invocation updates one source particle OR creates one requested spawn. Survivors are
/// compacted with an atomic slot allocator into the destination buffer; the same accepted count
/// feeds DrawIndexedIndirect. Ordering is intentionally unspecified, identity is stable.
inline constexpr std::string_view kSimulate = R"GLSL(#version 430 core
layout(local_size_x = 64) in;

struct VfxGpuParticleState {
    vec4 positionAge;
    vec4 velocityLifetime;
    vec4 color;
    vec4 sizeRotationSpin;
    uvec4 identityFlags;
    vec4 spawnColor;
    vec4 spawnSizeFrame;
};

struct VfxSpriteInstanceData {
    vec4 positionAndRotation;
    vec4 velocityAndFrame;
    vec4 sizeAndColor;
};

layout(std430, binding = 0) readonly buffer SourceParticleBlock {
    VfxGpuParticleState sourceParticles[];
};

layout(std430, binding = 1) writeonly buffer DestinationParticleBlock {
    VfxGpuParticleState destinationParticles[];
};

layout(std430, binding = 2) readonly buffer SourceCounterBlock {
    uint sourceLiveCount;
    uint sourceNextParticleId;
    uint sourceSpawnOverflowCount;
    uint sourceReserved;
} sourceCounters;

layout(std430, binding = 3) buffer DestinationCounterBlock {
    uint liveCount;
    uint nextParticleId;
    uint spawnOverflowCount;
    uint reserved;
} destinationCounters;

layout(std430, binding = 4) buffer DrawCommandBlock {
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
} drawCommand;

layout(std430, binding = 6) writeonly buffer VfxSpriteInstanceBlock {
    VfxSpriteInstanceData spriteInstances[];
};

struct Collider { vec4 centerKind; vec4 rotation; vec4 extentsRadius; vec4 velocityHeight; vec4 angularVelocity; };
layout(std430, binding = 5) readonly buffer VfxSimulationParams {
    vec4 frameAcceleration;       // dt, acceleration.xyz
    vec4 spawnDynamics;           // drag, lifetime, size.x, size.y
    vec4 spawnPositionRotation;   // position.xyz, rotation
    vec4 spawnVelocitySpin;       // velocity.xyz, spin
    vec4 spawnColor;
    uvec4 countsAndSeed;           // spawnCount, maxParticles, randomSeed, spawnCapacity
    uvec4 ageFlags; // update flags, flipbook mode, frames, quality
    vec4 curlParams; // strength, frequency, phase speed, emitter age
    vec4 windParams; // xyz, turbulence
    uvec4 spawnMeta; // ordered spawn op count, emitter stream, reserved
    vec4 ownerRotation;
    uvec4 collisionMeta; // mode, count, kill, hasSize
    vec4 collisionCoefficients;
    vec4 collisionPlanePoint;
    vec4 collisionPlaneNormal;
    vec4 ownerVelocity;
    vec4 wakeControls;
    vec4 fluidOriginDx; vec4 fluidPreviousOriginDx; vec4 fluidWindCoupling; vec4 fluidControls;
    uvec4 fluidMeta;
    Collider colliders[32];
} params;
struct SpawnOp { uvec4 meta; vec4 low; vec4 high; };
#ifdef AE_VFX_GPU_EVENTS
struct EventRecord {vec4 position;uvec4 meta;};
layout(std430,binding=7) buffer LifetimeBlock {
    vec4 color[256];vec4 dynamics[256];SpawnOp spawnOps[32];
    uvec4 eventCounters; // count, overflow, capacity, version
    uvec4 eventRoutes; // collision target/count, death target/count
    EventRecord events[];
} lifetime;
void EmitEvent(uint kind,uint id,vec3 position){
    uint count=kind==1u?lifetime.eventRoutes.y:lifetime.eventRoutes.w;
    if(count==0u||lifetime.eventCounters.w!=1u)return;
    uint target=kind==1u?lifetime.eventRoutes.x:lifetime.eventRoutes.z;
    uint slot=atomicAdd(lifetime.eventCounters.x,1u);
    if(slot>=lifetime.eventCounters.z){atomicAdd(lifetime.eventCounters.y,1u);return;}
    lifetime.events[slot].position=vec4(position,0.0);
    lifetime.events[slot].meta=uvec4(kind,id,target,count);
}
#elif defined(AE_VFX_GPU_FLUID)
struct FluidCell { vec4 velocityHeat; vec4 solid; };
layout(std430,binding=7) readonly buffer LifetimeBlock {
    vec4 color[256]; vec4 dynamics[256]; SpawnOp spawnOps[32];
    FluidCell cells[3456];
} lifetime;
#else
layout(std430, binding = 7) readonly buffer LifetimeBlock {
    vec4 color[256];
    vec4 dynamics[256];
    SpawnOp spawnOps[32];
} lifetime;
#endif
vec3 CurlField(vec3 position,float frequency,float phase) {
    const float pi=3.14159265358979323846;
    vec3 p=position*clamp(frequency,0.0,64.0)+vec3(phase);
    if(any(isnan(p))||any(isinf(p))) return vec3(0.0);
    p=mod(p+pi,2.0*pi)-pi;
    vec3 result=sin(p.yzx);
    if(params.ageFlags.w>=1u) result=(result+cos(p.zxy))*0.5;
    return result;
}
vec3 BoundedForce(vec3 v) {
    float l2=dot(v,v);
    if(isnan(l2)||isinf(l2)) return vec3(0.0);
    return l2>40000.0 ? v*(200.0/sqrt(l2)) : v;
}

// Must stay bit-identical to VFX::HashVfxSeed(emitterSeed, particleId).
// GLSL uint arithmetic wraps modulo 2^32, matching the CPU unsigned implementation.
uint HashVfxSeed(uint emitterSeed, uint particleId) {
    uint h = emitterSeed * 0x9e3779b1u + 0x85ebca77u;
    h ^= particleId + 0xc2b2ae3du + (h << 6u) + (h >> 2u);
    h ^= h >> 16u;
    h *= 0x7feb352du;
    h ^= h >> 15u;
    h *= 0x846ca68bu;
    h ^= h >> 16u;
    return h;
}

// PCG32 XSH-RR using a pair of 32-bit words (low, high). Matches Math::Random;
// no GPU-specific integer extension or change in CPU seed/replay behavior.
uvec2 Add64(uvec2 a,uvec2 b) {
    uint lo=a.x+b.x;
    return uvec2(lo,a.y+b.y+uint(lo<a.x));
}
uvec2 AdvancePcg(uvec2 state,uvec2 increment) {
    uint hi,lo;
    umulExtended(state.x,0x4c957f2du,hi,lo);
    return Add64(uvec2(lo,hi+state.x*0x5851f42du+state.y*0x4c957f2du),increment);
}
uint NextPcg(inout uvec2 state,uvec2 increment) {
    uvec2 old=state;
    state=AdvancePcg(old,increment);
    uvec2 shifted=uvec2((old.x>>18u)|(old.y<<14u),old.y>>18u)^old;
    uint x=(shifted.x>>27u)|(shifted.y<<5u);
    uint rotate=old.y>>27u;
    return (x>>rotate)|(x<<((32u-rotate)&31u));
}
float RandomFloat(inout uvec2 state,uvec2 increment) {
    return float(NextPcg(state,increment)>>8u)*(1.0/16777216.0);
}
float RangeFloat(float lo,float hi,inout uvec2 state,uvec2 increment) {
    precise float v=lo+(hi-lo)*RandomFloat(state,increment);
    return v;
}
vec3 BirthVector(SpawnOp op,inout uvec2 state,uvec2 inc) {
    if((op.meta.y&2u)==0u)return op.low.xyz;
    vec3 v;
    v.x=RangeFloat(op.low.x,op.high.x,state,inc);
    v.y=RangeFloat(op.low.y,op.high.y,state,inc);
    v.z=RangeFloat(op.low.z,op.high.z,state,inc);
    return v;
}
const float spawnPi=3.14159265358979323846;
vec3 SphereDirection(inout uvec2 state,uvec2 inc) {
    float z=1.0-2.0*RandomFloat(state,inc);
    float phi=2.0*spawnPi*RandomFloat(state,inc);
    float st=sqrt(max(0.0,1.0-z*z));
    return vec3(st*cos(phi),z,st*sin(phi));
}
void ShapeSample(SpawnOp op,inout uvec2 state,uvec2 inc,out vec3 pos,out vec3 normal) {
    const bool surface=op.meta.z!=0u;
    pos=vec3(0.0);normal=vec3(0.0,1.0,0.0);
    if(op.meta.x==1u||op.meta.x==2u) {
        normal=SphereDirection(state,inc);
        if(op.meta.x==1u)return;
        if(op.meta.w!=0u)normal.y=abs(normal.y);
        float d=op.low.x;
        if(!surface)d*=pow(RandomFloat(state,inc),1.0/3.0);
        pos=normal*d;return;
    }
    if(op.meta.x==3u) {
        vec3 size=op.low.xyz;vec3 halfSize=size*0.5;
        if(!surface) {
            pos.x=(RandomFloat(state,inc)-0.5)*size.x;
            pos.y=(RandomFloat(state,inc)-0.5)*size.y;
            pos.z=(RandomFloat(state,inc)-0.5)*size.z;
            vec3 n=vec3(halfSize.x>1e-6?pos.x/halfSize.x:0.0,
                        halfSize.y>1e-6?pos.y/halfSize.y:0.0,
                        halfSize.z>1e-6?pos.z/halfSize.z:0.0);
            vec3 a=abs(n);
            if(a.x>=a.y&&a.x>=a.z&&a.x>1e-6)normal=vec3(n.x>=0.0?1.0:-1.0,0,0);
            else if(a.y>=a.x&&a.y>=a.z&&a.y>1e-6)normal=vec3(0,n.y>=0.0?1.0:-1.0,0);
            else if(a.z>1e-6)normal=vec3(0,0,n.z>=0.0?1.0:-1.0);
            return;
        }
        vec3 area=size.yzx*size.zxy;
        float total=area.x+area.y+area.z;
        if(total<=1e-12){normal=SphereDirection(state,inc);return;}
        float pick=RandomFloat(state,inc)*total;
        float side=RandomFloat(state,inc)<0.5?1.0:-1.0;
        float u=RandomFloat(state,inc)-0.5;
        float v=RandomFloat(state,inc)-0.5;
        if(pick<area.x){pos=vec3(side*halfSize.x,u*size.y,v*size.z);normal=vec3(side,0,0);}
        else if(pick<area.x+area.y){pos=vec3(u*size.x,side*halfSize.y,v*size.z);normal=vec3(0,side,0);}
        else {pos=vec3(u*size.x,v*size.y,side*halfSize.z);normal=vec3(0,0,side);}
        return;
    }
    if(op.meta.x==4u) {
        float len=op.low.y,r0=op.low.z;
        float r1=r0+len*tan(op.low.x*(spawnPi/180.0)),dr=r1-r0;
        float u=RandomFloat(state,inc),t=u;
        if(abs(dr)>1e-5) {
            float r=surface?sqrt(r0*r0+(r1*r1-r0*r0)*u):
                pow(r0*r0*r0+(r1*r1*r1-r0*r0*r0)*u,1.0/3.0);
            t=clamp((r-r0)/dr,0.0,1.0);
        }
        float radial=r0+(r1-r0)*t;
        if(!surface)radial*=sqrt(RandomFloat(state,inc));
        float theta=2.0*spawnPi*RandomFloat(state,inc);
        float c=cos(theta),si=sin(theta);
        pos=vec3(radial*c,t*len,radial*si);
        if(len>1e-5) {
            vec3 raw=vec3(c*len,-dr,si*len);
            if(dot(raw,raw)>1e-12)normal=normalize(raw);
        } else if(radial>1e-6)normal=vec3(c,0,si);
        return;
    }
    if(op.meta.x==5u) {
        float y=(RandomFloat(state,inc)-0.5)*op.low.y;
        float theta=2.0*spawnPi*RandomFloat(state,inc);
        float radial=op.low.x;
        if(!surface)radial*=sqrt(RandomFloat(state,inc));
        normal=vec3(cos(theta),0,sin(theta));
        pos=vec3(radial*normal.x,y,radial*normal.z);
        return;
    }
    // Torus matches the CPU's area-weighted, bounded rejection sampler.
    float major=op.low.x,minor=op.low.y,outer=major+minor,phi=0.0,rho=minor;
    for(int attempt=0;attempt<16;++attempt) {
        phi=2.0*spawnPi*RandomFloat(state,inc);
        rho=minor;
        if(!surface)rho*=sqrt(RandomFloat(state,inc));
        if(outer<=1e-7)break;
        float weight=max(0.0,major+rho*cos(phi))/outer;
        if(RandomFloat(state,inc)<=weight||attempt==15)break;
    }
    float theta=2.0*spawnPi*RandomFloat(state,inc);
    float c=cos(phi),si=sin(phi),ct=cos(theta),st=sin(theta);
    float ring=major+rho*c;
    pos=vec3(ring*ct,rho*si,ring*st);normal=vec3(c*ct,si,c*st);
}
vec3 RotateBirth(vec3 v,vec4 q) {
    vec3 t=2.0*cross(q.xyz,v);
    return v+q.w*t+cross(q.xyz,t);
}
void ApplyBirthProgram(inout VfxGpuParticleState particle,uint seed) {
    uvec2 inc=uvec2((params.spawnMeta.y<<1u)|1u,params.spawnMeta.y>>31u);
    uvec2 state=AdvancePcg(Add64(inc,uvec2(seed,0u)),inc);
    vec3 pos=vec3(0.0),vel=vec3(0.0);
    float inheritOwnerVelocity=0.0;
    for(uint i=0u;i<params.spawnMeta.x;++i) {
        SpawnOp op=lifetime.spawnOps[i];
        uint code=op.meta.x;
        if(code<=6u) {
            vec3 n;
            ShapeSample(op,state,inc,pos,n);
            vel+=n*op.low.w;
        } else if(code==7u)vel=BirthVector(op,state,inc);
        else if(code==9u) {
            particle.color=op.low;
            if((op.meta.y&1u)!=0u)particle.color.rgb=
                op.low.rgb+(op.high.rgb-op.low.rgb)*RandomFloat(state,inc);
        } else if(code==10u) {
            float scale=op.low.w;
            if((op.meta.y&1u)!=0u)scale=RangeFloat(op.low.w,op.high.w,state,inc);
            vec3 size=BirthVector(op,state,inc);
            particle.sizeRotationSpin.xy=scale*size.xy;
        } else {
            float v=op.low.x;
            if((op.meta.y&1u)!=0u)v=RangeFloat(op.low.x,op.high.x,state,inc);
            if(code==8u)particle.velocityLifetime.w=v;
            else if(code==11u)particle.sizeRotationSpin.z=v*(spawnPi/180.0);
            else if(code==12u)particle.sizeRotationSpin.w=v*(spawnPi/180.0);
            else if(code==13u)inheritOwnerVelocity+=v;
        }
    }
    particle.positionAge.xyz=params.spawnPositionRotation.xyz+RotateBirth(pos,params.ownerRotation);
    particle.velocityLifetime.xyz=RotateBirth(vel,params.ownerRotation)+params.ownerVelocity.xyz*inheritOwnerVelocity;
}
// Swept contacts mirror the CPU primitive solver. Resolve at first entry, then
// project residual overlap in the authored world selection order. No collisions
// are silently skipped for a subset of particles.
const float contactBias=1e-4;
vec3 BoxFace(vec3 p,vec3 ext,out float penetration) {
    vec3 d=ext-abs(p);
    if(d.y<=d.x&&d.y<=d.z){penetration=d.y;return vec3(0,p.y>=0.0?1.0:-1.0,0);}
    if(d.x<=d.z){penetration=d.x;return vec3(p.x>=0.0?1.0:-1.0,0,0);}
    penetration=d.z;return vec3(0,0,p.z>=0.0?1.0:-1.0);
}
bool SweepBox(vec3 start,vec3 end,vec3 ext,out vec3 hit,out vec3 n,out float time) {
    vec3 d=end-start;
    if(all(lessThan(abs(start),ext))) {
        float penetration;n=BoxFace(start,ext,penetration);
        if(dot(d,n)>=0.0)return false;
        hit=start+n*(penetration+contactBias);time=0.0;return true;
    }
    float enter=0.0,leave=1.0,sgn=0.0;int axis=-1;
    for(int i=0;i<3;++i) {
        if(abs(d[i])<1e-7){if(start[i]<-ext[i]||start[i]>ext[i])return false;continue;}
        float a=(-ext[i]-start[i])/d[i],b=(ext[i]-start[i])/d[i];
        float side=d[i]>0.0?-1.0:1.0;
        if(a>b){float tmp=a;a=b;b=tmp;}
        if(a>=enter){enter=a;axis=i;sgn=side;}
        leave=min(leave,b);if(enter>leave)return false;
    }
    if(axis<0||enter>1.0||leave<0.0)return false;
    n=vec3(0);n[axis]=sgn;time=enter;hit=start+d*enter+n*contactBias;return true;
}
bool SweepSphere(vec3 start,vec3 end,vec3 center,float r,out vec3 hit,out vec3 n,out float time) {
    vec3 offset=start-center,d=end-start;
    float c=dot(offset,offset)-r*r,a=dot(d,d),b=dot(offset,d);
    if(c<0.0) {
        float dist=length(offset);if(dist<=1e-6)return false;
        n=offset/dist;if(dot(d,n)>=0.0)return false;
        hit=center+n*(r+contactBias);time=0.0;return true;
    }
    if(a<=1e-12||b>=0.0)return false;
    float disc=b*b-a*c;if(disc<0.0)return false;
    float t=(-b-sqrt(disc))/a;if(!(t>=0.0&&t<=1.0))return false;
    vec3 p=start+d*t;n=normalize(p-center);hit=p+n*contactBias;time=t;return true;
}
bool SweepCapsule(vec3 start,vec3 end,float halfSeg,float r,out vec3 hit,out vec3 n,out float time) {
    vec3 near=vec3(0,clamp(start.y,-halfSeg,halfSeg),0),d=end-start;
    vec3 offset=start-near;
    if(dot(offset,offset)<r*r) {
        float dist=length(offset);if(dist<=1e-6)return false;
        n=offset/dist;if(dot(d,n)>=0.0)return false;
        hit=near+n*(r+contactBias);time=0.0;return true;
    }
    float best=2.0;
    float a=dot(d.xz,d.xz),b=dot(start.xz,d.xz),c=dot(start.xz,start.xz)-r*r,disc=b*b-a*c;
    if(a>1e-12&&c>=0.0&&b<0.0&&disc>=0.0) {
        float t=(-b-sqrt(disc))/a;vec3 p=start+d*t;
        if(t>=0.0&&t<=1.0&&abs(p.y)<=halfSeg) {
            best=t;n=normalize(vec3(p.x,0,p.z));hit=p+n*contactBias;
        }
    }
    for(int i=0;i<2;++i) {
        vec3 p,normal;float t;
        if(SweepSphere(start,end,vec3(0,i==0?-halfSeg:halfSeg,0),r,p,normal,t)&&t<best) {
            best=t;hit=p;n=normal;
        }
    }
    if(best>1.0)return false;
    time=best;return true;
}
vec4 InverseRotation(vec4 q){return vec4(-q.xyz,q.w);}
float ColliderSurfaceDistance(Collider c,vec3 position) {
    vec3 delta=position-c.centerKind.xyz;
    uint kind=uint(c.centerKind.w);
    if(kind==1u)return max(0.0,length(delta)-c.extentsRadius.w);
    if(kind==2u) {
        vec3 up=RotateBirth(vec3(0,1,0),c.rotation);
        float halfSeg=max(0.0,c.velocityHeight.w*0.5-c.extentsRadius.w);
        return max(0.0,length(delta-up*clamp(dot(delta,up),-halfSeg,halfSeg))-c.extentsRadius.w);
    }
    vec3 local=RotateBirth(delta,InverseRotation(c.rotation));
    return length(max(vec3(0),abs(local)-c.extentsRadius.xyz));
}
vec3 ObjectWake(vec3 position,vec3 velocity) {
    float radius=params.wakeControls.x,strength=params.wakeControls.y,cap=params.wakeControls.z;
    if(radius<=0.0||strength<=0.0||cap<=0.0)return vec3(0);
    vec3 wake=vec3(0);
    for(uint i=0u;i<params.collisionMeta.y;++i) {
        Collider c=params.colliders[i];
        if(dot(c.velocityHeight.xyz,c.velocityHeight.xyz)<1e-6&&dot(c.angularVelocity.xyz,c.angularVelocity.xyz)<1e-6)continue;
        vec3 surfaceVelocity=c.velocityHeight.xyz+cross(c.angularVelocity.xyz,position-c.centerKind.xyz);
        float speed2=dot(surfaceVelocity,surfaceVelocity);
        if(isnan(speed2)||isinf(speed2))continue;
        if(speed2>3600.0)surfaceVelocity*=60.0/sqrt(speed2);
        float distance=ColliderSurfaceDistance(c,position);
        if(!(distance<radius))continue;
        float w=1.0-distance/radius;
        wake+=(surfaceVelocity-velocity)*(w*w*strength);
    }
    float l2=dot(wake,wake);
    if(isnan(l2)||isinf(l2))return vec3(0);
    return l2>cap*cap?wake*(cap/sqrt(l2)):wake;
}
#ifdef AE_VFX_GPU_FLUID
vec3 FluidSampleVelocity(vec3 p,vec3 fallback) {
    int n=int(params.fluidMeta.x);
    if(n==0||params.fluidMeta.w!=1u)return fallback;
    vec3 coord=(p-params.fluidOriginDx.xyz)/params.fluidOriginDx.w-vec3(.5);
    if(any(lessThan(coord,vec3(-.5)))||any(greaterThan(coord,vec3(float(n)-.5))))return fallback;
    vec3 u=clamp(coord,vec3(0),vec3(n-1)),f=fract(u);
    ivec3 lo=ivec3(u);vec3 velocity=vec3(0);float weight=0.;
    uint offset=params.fluidMeta.z*1728u;
    for(int z=0;z<2;++z)for(int y=0;y<2;++y)for(int x=0;x<2;++x){
        ivec3 c=min(lo+ivec3(x,y,z),ivec3(n-1));
        FluidCell cell=lifetime.cells[offset+uint((c.z*n+c.y)*n+c.x)];
        if(cell.solid.x>.5)continue;
        vec3 w=mix(vec3(1)-f,f,vec3(x,y,z));float a=w.x*w.y*w.z;
        velocity+=cell.velocityHeat.xyz*a;weight+=a;
    }
    if(weight<=1e-5)return fallback;
    vec3 edge=min(coord+vec3(.5),vec3(float(n)-.5)-coord);
    float fade=clamp(min(edge.x,min(edge.y,edge.z)),0.,1.);
    return mix(fallback,velocity/weight,fade);
}
vec3 FluidAcceleration(vec3 p,vec3 velocity,float normalizedAge){
    float coupling=params.fluidWindCoupling.w,heat=1.-normalizedAge;
    vec3 ambient=params.fluidWindCoupling.xyz+vec3(0,params.fluidControls.x*heat,0);
    vec3 a=(FluidSampleVelocity(p,ambient)-velocity)*coupling;
    if(params.fluidMeta.x==0u){
        a+=CurlField(p,1.,params.fluidControls.w)*(params.fluidControls.y*coupling*.25);
        for(uint i=0u;i<params.collisionMeta.y;++i){
            Collider c=params.colliders[i];
            if(dot(c.velocityHeight.xyz,c.velocityHeight.xyz)<1e-6&&dot(c.angularVelocity.xyz,c.angularVelocity.xyz)<1e-6)continue;
            float dist=ColliderSurfaceDistance(c,p);if(dist>=1.)continue;
            vec3 v=c.velocityHeight.xyz+cross(c.angularVelocity.xyz,p-c.centerKind.xyz);
            float v2=dot(v,v);if(isnan(v2)||isinf(v2))continue;if(v2>3600.)v*=60./sqrt(v2);
            a+=(v-velocity)*((1.-dist)*(1.-dist)*params.fluidControls.z*coupling*.25);
        }
    }
    float l2=dot(a,a);if(isnan(l2)||isinf(l2))return vec3(0);
    return l2>6400.?a*(80./sqrt(l2)):a;
}
#endif
bool SweepCollider(Collider c,vec3 start,vec3 end,float r,float dt,out vec3 hit,out vec3 n,out float t) {
    vec3 from=start-(c.centerKind.xyz-c.velocityHeight.xyz*dt),to=end-c.centerKind.xyz;
    uint kind=uint(c.centerKind.w);
    if(kind==1u) {
        if(!SweepSphere(from,to,vec3(0),max(0.001,c.extentsRadius.w)+r,hit,n,t))return false;
    } else {
        vec4 inv=InverseRotation(c.rotation);
        vec3 a=RotateBirth(from,inv),b=RotateBirth(to,inv);
        if(kind==0u) {
            if(!SweepBox(a,b,max(vec3(0.001),c.extentsRadius.xyz)+r,hit,n,t))return false;
        } else if(!SweepCapsule(a,b,max(0.0,c.velocityHeight.w*0.5-c.extentsRadius.w),
                               max(0.001,c.extentsRadius.w)+r,hit,n,t))return false;
        hit=RotateBirth(hit,c.rotation);n=RotateBirth(n,c.rotation);
    }
    hit+=c.centerKind.xyz;return true;
}
bool OverlapCollider(Collider c,vec3 pos,float r,out vec3 n,out float penetration) {
    uint kind=uint(c.centerKind.w);
    vec3 delta=pos-c.centerKind.xyz;
    if(kind==0u) {
        vec3 p=RotateBirth(delta,InverseRotation(c.rotation)),ext=max(vec3(0.001),c.extentsRadius.xyz)+r;
        if(!all(lessThan(abs(p),ext)))return false;
        n=RotateBirth(BoxFace(p,ext,penetration),c.rotation);return true;
    }
    float minDist=max(0.001,c.extentsRadius.w)+r;
    if(kind==2u) {
        float halfSeg=max(0.0,c.velocityHeight.w*0.5-c.extentsRadius.w);
        float bound=halfSeg+minDist;if(dot(delta,delta)>bound*bound)return false;
        vec3 up=RotateBirth(vec3(0,1,0),c.rotation);
        delta-=up*clamp(dot(delta,up),-halfSeg,halfSeg);
    }
    float distSq=dot(delta,delta);
    if(!(distSq<minDist*minDist))return false;
    float dist=sqrt(distSq);n=dist>1e-5?delta/dist:vec3(0,1,0);
    penetration=minDist-dist;return true;
}
void RespondCollision(inout vec3 v,vec3 surfaceVelocity,vec3 n) {
    vec3 relative=v-surfaceVelocity;float vn=dot(relative,n);
    if(vn<0.0) {
        vec3 normal=n*vn;
        v=surfaceVelocity+(relative-normal)*(1.0-params.collisionCoefficients.y)-normal*params.collisionCoefficients.x;
    }
}
bool ApplyCollision(vec3 previous,inout vec3 pos,inout vec3 velocity,vec2 size,float dt) {
    uint mode=params.collisionMeta.x;
    if(mode==0u)return false;
    bool sized=params.collisionMeta.w!=0u;
    if(mode==1u) {
        float r=sized?max(0.005,size.x*0.25):0.01;
        vec3 n=params.collisionPlaneNormal.xyz;
        float dist=dot(pos-params.collisionPlanePoint.xyz,n)-r;
        if(dist>=0.0)return false;
        pos+=n*(-dist);RespondCollision(velocity,vec3(0),n);return true;
    }
    if(params.collisionMeta.y==0u)return false;
    float r=sized?max(0.005,max(size.x,size.y)*params.collisionCoefficients.w):0.01;
    float best=2.0;int index=-1;vec3 hit=vec3(0),normal=vec3(0);
    for(uint i=0u;i<params.collisionMeta.y;++i) {
        vec3 p,n;float t;
        if(SweepCollider(params.colliders[i],previous,pos,r,dt,p,n,t)&&t<best) {
            best=t;index=int(i);hit=p;normal=n;
        }
    }
    bool collided=index>=0;
    if(collided) {
        pos=hit;RespondCollision(velocity,params.colliders[index].velocityHeight.xyz,normal);
        if(params.collisionMeta.z!=0u)return true;
    }
    for(uint i=0u;i<params.collisionMeta.y;++i) {
        vec3 n;float penetration;
        if(OverlapCollider(params.colliders[i],pos,r,n,penetration)) {
            collided=true;pos+=n*penetration;
            RespondCollision(velocity,params.colliders[i].velocityHeight.xyz,n);
            if(params.collisionMeta.z!=0u)break;
        }
    }
    return collided;
}
void main() {
    const uint index = gl_GlobalInvocationID.x;
    const uint capacity = params.countsAndSeed.y;
    const uint sourceCount = min(sourceCounters.sourceLiveCount, capacity);
    // Reserve headroom against the pre-step live count, as the CPU emitter does before
    // updating particles. New births may not race existing survivors for limited slots.
    const uint spawnCap = params.countsAndSeed.w == 0u ? capacity : min(params.countsAndSeed.w, capacity);
    const uint requested = params.countsAndSeed.x;
    const uint spawnCount = min(requested, spawnCap > sourceCount ? spawnCap - sourceCount : 0u);
    if (index == 0u && requested > spawnCount) {
        atomicAdd(destinationCounters.spawnOverflowCount, requested - spawnCount);
    }
    if (index >= sourceCount + spawnCount) return;

    VfxGpuParticleState particle;
    if (index < sourceCount) {
        particle = sourceParticles[index];
        if ((particle.identityFlags.z & 1u) == 0u || particle.velocityLifetime.w <= 0.0) return;
    } else {
        particle.positionAge = vec4(params.spawnPositionRotation.xyz, 0.0);
        particle.velocityLifetime = vec4(params.spawnVelocitySpin.xyz, params.spawnDynamics.y);
        particle.color = params.spawnColor;
        particle.sizeRotationSpin =
            vec4(params.spawnDynamics.zw, params.spawnPositionRotation.w, params.spawnVelocitySpin.w);
        const uint particleId = sourceCounters.sourceNextParticleId + index - sourceCount;
        particle.identityFlags = uvec4(particleId, HashVfxSeed(params.countsAndSeed.z, particleId), 1u, 0u);
        if(params.spawnMeta.x!=0u)ApplyBirthProgram(particle,particle.identityFlags.y);
        particle.spawnColor=particle.color;
        particle.spawnSizeFrame=vec4(particle.sizeRotationSpin.xy,0.0,0.0);
        // IDs are consumed by admitted births even if the newborn expires this substep.
        atomicMax(destinationCounters.nextParticleId, particleId + 1u);
    }

    // The CPU integrates every particle after spawning, including newborns.
    const float dt = params.frameAcceleration.x;
    const float totalLifetime=particle.positionAge.w+particle.velocityLifetime.w;
    const float normalizedAge=totalLifetime>1e-6 ?
        clamp(particle.positionAge.w/totalLifetime,0.0,1.0) : 1.0;
    const uint flags=params.ageFlags.x;
    const uint flipbookMode=params.ageFlags.y;
    const float frames=float(params.ageFlags.z);
    vec4 dynamics=vec4(1.0,0.0,0.0,0.0);
    if((flags&7u)!=0u||flipbookMode==3u) {
        float scaled=normalizedAge*255.0;
        uint i=min(uint(scaled),254u);
        float f=scaled-float(i);
        if((flags&1u)!=0u)
            particle.color=particle.spawnColor*mix(lifetime.color[i],lifetime.color[i+1u],f);
        dynamics=mix(lifetime.dynamics[i],lifetime.dynamics[i+1u],f);
        if((flags&2u)!=0u) particle.sizeRotationSpin.xy=particle.spawnSizeFrame.xy*dynamics.x;
        if((flags&4u)!=0u) particle.sizeRotationSpin.w=dynamics.y;
    }
    if(flipbookMode==1u) particle.spawnSizeFrame.z=normalizedAge*(frames-1.0);
    else if(flipbookMode==2u) particle.spawnSizeFrame.z=min(floor(normalizedAge*frames),frames-1.0);
    else if(flipbookMode==3u) {
        float frame=floor(particle.positionAge.w*max(0.0,dynamics.z));
        particle.spawnSizeFrame.z=isnan(frame)||isinf(frame) ? 0.0 : mod(frame,frames);
    }
    vec3 acceleration=params.frameAcceleration.yzw;
    if((flags&8u)!=0u)
        acceleration+=BoundedForce(CurlField(particle.positionAge.xyz,params.curlParams.y,
            params.curlParams.z*params.curlParams.w)*params.curlParams.x);
    if((flags&16u)!=0u)
        acceleration+=BoundedForce(params.windParams.xyz-particle.velocityLifetime.xyz+
            CurlField(particle.positionAge.xyz,1.0,params.curlParams.w)*params.windParams.w);
    if((flags&32u)!=0u)
        acceleration+=ObjectWake(particle.positionAge.xyz,particle.velocityLifetime.xyz);
#ifdef AE_VFX_GPU_FLUID
    if((flags&64u)!=0u)
        acceleration+=FluidAcceleration(particle.positionAge.xyz,particle.velocityLifetime.xyz,normalizedAge);
#endif
    precise float nextVelocityX = particle.velocityLifetime.x +
        (acceleration.x - particle.velocityLifetime.x * params.spawnDynamics.x) * dt;
    precise float nextVelocityY = particle.velocityLifetime.y +
        (acceleration.y - particle.velocityLifetime.y * params.spawnDynamics.x) * dt;
    precise float nextVelocityZ = particle.velocityLifetime.z +
        (acceleration.z - particle.velocityLifetime.z * params.spawnDynamics.x) * dt;
    precise float nextPositionX = particle.positionAge.x + nextVelocityX * dt;
    precise float nextPositionY = particle.positionAge.y + nextVelocityY * dt;
    precise float nextPositionZ = particle.positionAge.z + nextVelocityZ * dt;
    precise float nextAge = particle.positionAge.w + dt;
    precise float nextLifetime = particle.velocityLifetime.w - dt;
    vec3 nextPos=vec3(nextPositionX,nextPositionY,nextPositionZ);
    vec3 nextVel=vec3(nextVelocityX,nextVelocityY,nextVelocityZ);
    if(ApplyCollision(particle.positionAge.xyz,nextPos,nextVel,particle.sizeRotationSpin.xy,dt)) {
#ifdef AE_VFX_GPU_EVENTS
        EmitEvent(1u,particle.identityFlags.x,nextPos);
#endif
        if(params.collisionMeta.z!=0u){
#ifdef AE_VFX_GPU_EVENTS
            EmitEvent(2u,particle.identityFlags.x,nextPos);
#endif
            return;
        }
        float lifeLoss=params.collisionCoefficients.z*totalLifetime;
        nextAge+=lifeLoss;nextLifetime-=lifeLoss;
    }
    if (nextLifetime <= 0.0){
#ifdef AE_VFX_GPU_EVENTS
        EmitEvent(2u,particle.identityFlags.x,nextPos);
#endif
        return;
    }

    particle.positionAge = vec4(nextPos,nextAge);
    particle.velocityLifetime = vec4(nextVel,nextLifetime);
    particle.sizeRotationSpin.z += particle.sizeRotationSpin.w * dt;

    const uint outputSlot = atomicAdd(destinationCounters.liveCount, 1u);
    if (outputSlot >= capacity) {
        atomicMin(destinationCounters.liveCount, capacity);
        atomicAdd(destinationCounters.spawnOverflowCount, 1u);
        return;
    }

    destinationParticles[outputSlot] = particle;

    VfxSpriteInstanceData sprite;
    sprite.positionAndRotation =
        vec4(particle.positionAge.xyz, particle.sizeRotationSpin.z);
    sprite.velocityAndFrame = vec4(particle.velocityLifetime.xyz, particle.spawnSizeFrame.z);

    const vec3 safeRgb = max(particle.color.rgb, vec3(0.0));
    const float hdrScale = max(max(max(safeRgb.r, safeRgb.g), safeRgb.b), 1.0);
    const vec4 normalizedColor =
        vec4(safeRgb / hdrScale, clamp(particle.color.a, 0.0, 1.0));
    const uvec4 rgba8 = uvec4(floor(clamp(normalizedColor, 0.0, 1.0) * 255.0 + 0.5));
    const uint packedColor = rgba8.r | (rgba8.g << 8u) | (rgba8.b << 16u) | (rgba8.a << 24u);
    sprite.sizeAndColor = vec4(particle.sizeRotationSpin.xy, uintBitsToFloat(packedColor), hdrScale);
    spriteInstances[outputSlot] = sprite;

    atomicAdd(drawCommand.instanceCount, 1u);
}
)GLSL";


/// View-dependent alpha ordering for one bounded resident emitter. Only the
/// separate render scratch is written; stable particle identity breaks depth ties.
inline constexpr std::string_view kSortSprites = R"GLSL(#version 430 core
layout(local_size_x = 256) in;
const uint kCapacity = 4096u;
const uint kInactive = 0xffffffffu;
struct Particle {
    vec4 positionAge, velocityLifetime, color, sizeRotationSpin;
    uvec4 identityFlags;
    vec4 spawnColor, spawnSizeFrame;
};
struct Sprite {
    vec4 positionAndRotation, velocityAndFrame, sizeAndColor;
};
layout(std430,binding=0) readonly buffer Particles { Particle particles[]; };
layout(std430,binding=1) readonly buffer SourceSprites { Sprite sourceSprites[]; };
layout(std430,binding=2) readonly buffer DrawCommand {
    uint indexCount, instanceCount, firstIndex;
    int vertexOffset;
    uint firstInstance;
};
layout(std430,binding=3) writeonly buffer SortedSprites { Sprite sortedSprites[]; };
layout(std430,binding=4) readonly buffer SortParams {
    vec4 cameraPosition, cameraForward;
    uvec4 capacityVersion;
};
shared float depths[4096];
shared uint indices[4096];

bool ahead(float aDepth, uint a, float bDepth, uint b) {
    if (a == kInactive) return false;
    if (b == kInactive) return true;
    if (aDepth != bDepth) return aDepth > bDepth;
    uint ai = particles[a].identityFlags.x;
    uint bi = particles[b].identityFlags.x;
    return ai != bi ? ai < bi : a < b;
}

void main() {
    if (capacityVersion.y != 1u) return;
    uint count = min(instanceCount, min(capacityVersion.x, kCapacity));
    uint n = 1u;
    while (n < count) n *= 2u;
    uint thread = gl_LocalInvocationID.x;
    for (uint i=thread;i<n;i+=gl_WorkGroupSize.x) {
        float depth = 0.0;
        if (i < count) {
            vec3 relative = sourceSprites[i].positionAndRotation.xyz - cameraPosition.xyz;
            // Squared distance preserves radial order and avoids sqrt rounding ties.
            depth = cameraForward.w != 0.0 ? dot(relative, cameraForward.xyz) : dot(relative,relative);
            if (isnan(depth) || isinf(depth)) depth=0.0;
        }
        depths[i]=depth;
        indices[i]=i<count?i:kInactive;
    }
    barrier();
    for (uint k=2u;k<=n;k*=2u) {
        for (uint stride=k/2u;stride>0u;stride/=2u) {
            for (uint i=thread;i<n;i+=gl_WorkGroupSize.x) {
                uint j=i^stride;
                if (j<=i) continue;
                float aDepth=depths[i], bDepth=depths[j];
                uint a=indices[i], b=indices[j];
                bool descending=(i&k)==0u;
                if (descending ? ahead(bDepth,b,aDepth,a) : ahead(aDepth,a,bDepth,b)) {
                    depths[i]=bDepth; indices[i]=b;
                    depths[j]=aDepth; indices[j]=a;
                }
            }
            barrier();
        }
    }
    for (uint i=thread;i<count;i+=gl_WorkGroupSize.x)
        sortedSprites[i]=sourceSprites[indices[i]];
}
)GLSL";


/// View-dependent lighting matches the CPU center-scattering and center-smoke
/// controls. Fixed-point density accumulation makes workgroup order irrelevant.
inline constexpr std::string_view kLightSprites = R"GLSL(#version 430 core
layout(local_size_x=256) in;
struct Sprite {vec4 positionAndRotation,velocityAndFrame,sizeAndColor;};
struct Light {vec4 positionRange,directionCone,colorIntensity;uvec4 flags;};
layout(std430,binding=0) readonly buffer SourceSprites {Sprite sourceSprites[];};
layout(std430,binding=1) readonly buffer DrawCommand {uint indexCount,instanceCount,firstIndex;int vertexOffset;uint firstInstance;};
layout(std430,binding=2) writeonly buffer LitSprites {Sprite litSprites[];};
layout(std430,binding=3) readonly buffer LightingParams {vec4 cameraPosition,ambient;uvec4 controls,meta;Light lights[16];};
layout(std430,binding=4) writeonly buffer VolumeData {vec4 volumeData[];};
shared vec4 boundLo[256],boundHi[256];
shared uint density[4096];
shared uint selected[4];
shared float scores[4];
shared uint selectedCount;
shared vec3 gridOrigin;
shared float cell;
const float kFixed=262144.0;
const float kHuge=3.402823466e38;
bool finite(float v){return !isnan(v)&&!isinf(v);}
bool finite3(vec3 v){return all(not(isnan(v)))&&all(not(isinf(v)));}
vec3 normalizeSafe(vec3 v,vec3 fallback){
    float d=dot(v,v);
    return finite3(v)&&finite(d)&&d>1e-8?v*inversesqrt(d):fallback;
}
uint packedColor(Sprite p){return floatBitsToUint(p.sizeAndColor.z);}
float opacity(Sprite p){return float(packedColor(p)>>24u)/255.0;}
bool gridLocation(vec3 p,out uvec3 base,out vec3 frac) {
    vec3 g=(p-gridOrigin)/cell;
    if(!finite3(g)||any(lessThan(g,vec3(0.0)))||any(greaterThanEqual(g,vec3(float(controls.z-1u)))))return false;
    base=uvec3(g);frac=g-vec3(base);return true;
}
uint gridIndex(uvec3 p){return p.z*256u+p.y*16u+p.x;}
float weight(vec3 f,uvec3 d){
    vec3 w=mix(vec3(1.0)-f,f,vec3(d));return w.x*w.y*w.z;
}
void splat(Sprite s) {
    if(!finite(s.sizeAndColor.x)||!finite(s.sizeAndColor.y))return;
    uvec3 b;vec3 f;if(!gridLocation(s.positionAndRotation.xyz,b,f))return;
    float optical=opacity(s)*clamp(max(0.0,s.sizeAndColor.x)*max(0.0,s.sizeAndColor.y)/(cell*cell),0.0,2.0);
    for(uint z=0u;z<2u;z++)for(uint y=0u;y<2u;y++)for(uint x=0u;x<2u;x++){
        uvec3 d=uvec3(x,y,z);
        // At most 4096 particles × 2 optical units × 2^18, no uint overflow.
        atomicAdd(density[gridIndex(b+d)],uint(floor(optical*weight(f,d)*kFixed+0.5)));
    }
}
float sampleDensity(vec3 p) {
    uvec3 b;vec3 f;if(!gridLocation(p,b,f))return 0.0;
    float result=0.0;
    for(uint z=0u;z<2u;z++)for(uint y=0u;y<2u;y++)for(uint x=0u;x<2u;x++){
        uvec3 d=uvec3(x,y,z);
        result+=min(8.0,float(density[gridIndex(b+d)])/kFixed)*weight(f,d);
    }
    return result;
}
void selectLights(vec3 lo,vec3 hi) {
    selectedCount=0u;
    uint budget=min(controls.y,4u);
    if(budget==0u||lo.x>hi.x)return;
    vec3 center=lo+(hi-lo)*0.5;
    float radius=length(hi-lo)*0.5;
    for(uint i=0u;i<min(controls.x,16u);i++){
        Light l=lights[i];vec3 color=l.colorIntensity.rgb;
        float energy=l.colorIntensity.w;
        if(!finite3(color)||!finite(energy)||energy<=0.0)continue;
        float score=min(energy,32.0)*max(0.0,max(color.r,max(color.g,color.b)));
        if(l.flags.x==0u){
            vec3 p=l.positionRange.xyz;float range=l.positionRange.w;
            if(!finite3(p)||!finite(range)||range<=0.0)continue;
            vec3 d=p-clamp(p,lo,hi);float ds=dot(d,d);
            if(!finite(ds)||ds>=range*range)continue;
            float fade=1.0-ds/(range*range);score*=fade*fade/(1.0+ds);
            vec3 delta=center-p;float distance=length(delta);
            float cone=l.directionCone.w;
            if(cone>-1.0&&distance>radius&&distance>1e-5){
                float cosCenter=clamp(dot(delta/distance,normalizeSafe(l.directionCone.xyz,vec3(0,-1,0))),-1.0,1.0);
                float sinRadius=clamp(radius/distance,0.0,1.0);
                float cosRadius=sqrt(max(0.0,1.0-sinRadius*sinRadius));
                float maxCos=cosCenter>=cosRadius?1.0:cosCenter*cosRadius+sqrt(max(0.0,1.0-cosCenter*cosCenter))*sinRadius;
                score*=clamp((maxCos-cone)/max(0.001,1.0-cone),0.0,1.0);
            }
        }
        if(!finite(score)||score<=0.0)continue;
        uint slot=0u;
        while(slot<selectedCount){
            bool oldDir=lights[selected[slot]].flags.x!=0u,newDir=l.flags.x!=0u;
            if(slot==0u&&oldDir!=newDir){if(oldDir){slot++;continue;}break;}
            if(scores[slot]<score)break;
            slot++;
        }
        if(slot>=budget)continue;
        uint end=min(selectedCount,budget-1u);
        for(uint j=end;j>slot;j--){scores[j]=scores[j-1u];selected[j]=selected[j-1u];}
        scores[slot]=score;selected[slot]=i;selectedCount=min(selectedCount+1u,budget);
    }
}
Sprite applyLighting(Sprite s,float transmission,out vec3 keyFraction) {
    vec3 p=s.positionAndRotation.xyz;
    vec3 illumination=ambient.xyz,keyContribution=vec3(0);
    vec3 view=normalizeSafe(cameraPosition.xyz-p,vec3(0,0,1));
    for(uint i=0u;i<selectedCount;i++){
        Light l=lights[selected[i]];
        vec3 toward=-l.directionCone.xyz;float attenuation=1.0;
        if(l.flags.x==0u){
            vec3 delta=l.positionRange.xyz-p;float ds=dot(delta,delta),range=l.positionRange.w;
            if(!finite(ds)||range<=0.0||ds>=range*range)continue;
            toward=normalizeSafe(delta,vec3(0,1,0));
            float fade=1.0-ds/(range*range);attenuation=fade*fade/(1.0+ds);
            if(l.directionCone.w>-1.0){
                float cone=dot(-toward,normalizeSafe(l.directionCone.xyz,vec3(0,-1,0)));
                attenuation*=clamp((cone-l.directionCone.w)/max(0.001,1.0-l.directionCone.w),0.0,1.0);
            }
        }else toward=normalizeSafe(toward,vec3(0,1,0));
        float phase=0.5+0.5*max(0.0,dot(view,toward));
        vec3 contribution=l.colorIntensity.rgb*(min(l.colorIntensity.w,32.0)*attenuation*phase*(i==0u?transmission:1.0));
        illumination+=contribution;if(i==0u)keyContribution=contribution;
    }
    vec3 total=clamp(illumination,vec3(0.03),vec3(4.0));
    vec3 fill=clamp(illumination-keyContribution,vec3(0.03),vec3(4.0));
    keyFraction=clamp((total-fill)/total,vec3(0),vec3(1));
    uint original=packedColor(s);
    vec3 rgb=unpackUnorm4x8(original).rgb*max(s.sizeAndColor.w,0.0);
    rgb=max(rgb*clamp(illumination,vec3(0.03),vec3(4.0)),vec3(0.0));
    float hdr=max(1.0,max(rgb.r,max(rgb.g,rgb.b)));
    uvec3 bytes=uvec3(floor(clamp(rgb/hdr,vec3(0.0),vec3(1.0))*255.0+0.5));
    s.sizeAndColor.z=uintBitsToFloat(bytes.r|(bytes.g<<8u)|(bytes.b<<16u)|(original&0xff000000u));
    s.sizeAndColor.w=hdr;
    return s;
}
void main(){
    if(meta.z!=1u&&meta.z!=2u)return;
    uint count=min(instanceCount,min(meta.x,4096u));
    uint t=gl_LocalInvocationID.x;
    vec3 lo=vec3(kHuge),hi=vec3(-kHuge);
    for(uint i=t;i<count;i+=256u){
        Sprite p=sourceSprites[i];vec3 pos=p.positionAndRotation.xyz;
        if(finite3(pos)&&opacity(p)>0.0){lo=min(lo,pos);hi=max(hi,pos);}
    }
    boundLo[t]=vec4(lo,0);boundHi[t]=vec4(hi,0);
    barrier();
    for(uint stride=128u;stride>0u;stride/=2u){
        if(t<stride){boundLo[t]=min(boundLo[t],boundLo[t+stride]);boundHi[t]=max(boundHi[t],boundHi[t+stride]);}
        barrier();
    }
    if(t==0u){
        selectLights(boundLo[0].xyz,boundHi[0].xyz);
        if(meta.z==2u){
            volumeData[0]=vec4(0);volumeData[1]=vec4(0,-1,0,0);
            if(selectedCount>0u){Light key=lights[selected[0]];
                volumeData[0]=vec4(key.positionRange.xyz,key.flags.x!=0u?1.0:2.0);
                volumeData[1]=vec4(normalizeSafe(key.directionCone.xyz,vec3(0,-1,0)),0);
            }
        }
        vec3 extent=boundHi[0].xyz-boundLo[0].xyz;
        cell=max(0.1,max(extent.x,max(extent.y,extent.z))/float(controls.z-3u));
        gridOrigin=boundLo[0].xyz-vec3(cell);
    }
    for(uint i=t;i<4096u;i+=256u)density[i]=0u;
    barrier();
    bool smoke=(meta.y==2u||meta.y==3u)&&count>=2u&&selectedCount>0u&&finite(cell);
    if(smoke)for(uint i=t;i<count;i+=256u)splat(sourceSprites[i]);
    barrier();
    for(uint i=t;i<count;i+=256u){
        Sprite p=sourceSprites[i];float transmission=1.0;
        if(smoke){
            Light key=lights[selected[0]];
            vec3 delta=key.positionRange.xyz-p.positionAndRotation.xyz;
            bool directional=key.flags.x!=0u;
            float lightDistance=directional?cell*float(controls.w+1u):length(delta);
            vec3 toward=normalizeSafe(directional?-key.directionCone.xyz:delta,vec3(0,1,0));
            float opticalDepth=0.0;
            for(uint step=0u;step<controls.w;step++){
                float d=(1.75+float(step))*cell;if(d>=lightDistance)break;
                opticalDepth+=sampleDensity(p.positionAndRotation.xyz+toward*d);
            }
            transmission=exp(-min(opticalDepth,8.0));
        }
        vec3 fraction;litSprites[i]=applyLighting(p,transmission,fraction);
        if(meta.z==2u)volumeData[i+2u]=vec4(fraction,0);
    }
}
)GLSL";

// Bounded camera-facing ribbon build; source identity/order remains immutable.
inline constexpr std::string_view kBuildRibbon=R"GLSL(#version 430 core
layout(local_size_x=256) in;
struct Particle {vec4 positionAge,velocityLifetime,color,sizeRotationSpin;uvec4 identityFlags;vec4 spawnColor,spawnSizeFrame;};
struct Segment {vec4 startU,endU,sideWidth,color0,color1,endWidthFrames;};
layout(std430,binding=0) readonly buffer Particles {Particle particles[];};
layout(std430,binding=1) readonly buffer SourceDraw {uint sourceIndexCount,sourceCount,sourceFirstIndex;int sourceVertexOffset;uint sourceFirstInstance;};
layout(std430,binding=2) buffer Segments {Segment segments[];};
layout(std430,binding=3) buffer RibbonDraw {uint indexCount,instanceCount,firstIndex;int vertexOffset;uint firstInstance;};
layout(std430,binding=4) readonly buffer Params {vec4 camera,forward,dimensions;uvec4 controls;};
shared uint order[4096],segmentOrder[4096];
const uint invalid=0xffffffffu;
bool lessIndex(uint a,uint b){
    if(a==invalid)return false;if(b==invalid)return true;
    uint idA=particles[a].identityFlags.x,idB=particles[b].identityFlags.x;
    return idA<idB||(idA==idB&&a<b);
}
bool finite3(vec3 p){return all(not(isnan(p)))&&all(not(isinf(p)));}
void main(){
    if(controls.z!=1u)return;
    uint n=min(sourceCount,min(controls.x,4096u)),t=gl_LocalInvocationID.x;
    uint padded=1u;while(padded<n)padded*=2u;
    for(uint i=t;i<padded;i+=256u)order[i]=i<n?i:invalid;
    barrier();
    for(uint k=2u;k<=padded;k*=2u){
        for(uint j=k/2u;j>0u;j/=2u){
            for(uint i=t;i<padded;i+=256u){
                uint other=i^j;if(other<=i)continue;
                uint a=order[i],b=order[other];
                bool ascending=(i&k)==0u;
                if(ascending?lessIndex(b,a):lessIndex(a,b)){order[i]=b;order[other]=a;}
            }barrier();
        }
    }
    if(t==0u){
        indexCount=6u;firstIndex=0u;vertexOffset=0;firstInstance=0u;
        uint outputCount=0u;float total=0.0;
        uint start=n>controls.y?n-controls.y:0u;
        for(uint i=start;i+1u<n;i++){
            vec3 a=particles[order[i]].positionAge.xyz,b=particles[order[i+1u]].positionAge.xyz;
            float len=length(b-a);
            if(!finite3(a)||!finite3(b)||isnan(len)||isinf(len)||len<=1e-5)continue;
            segmentOrder[outputCount]=i;
            segments[outputCount].startU=vec4(a,total/dimensions.y);total+=len;
            segments[outputCount].endU=vec4(b,total/dimensions.y);
            outputCount++;
        }
        instanceCount=outputCount;
        // At most 4095 segments. Final shared lane carries the compact count.
        segmentOrder[4095]=outputCount;
    }
    memoryBarrierBuffer();barrier();
    for(uint k=t;k<segmentOrder[4095];k+=256u){
        uint i=segmentOrder[k];Particle a=particles[order[i]],b=particles[order[i+1u]];
        vec3 tangent=normalize(b.positionAge.xyz-a.positionAge.xyz);
        vec3 toCam=camera.xyz-(a.positionAge.xyz+b.positionAge.xyz)*.5;
        vec3 view=dot(toCam,toCam)>1e-6?normalize(toCam):-forward.xyz;
        vec3 side=cross(tangent,view);side=dot(side,side)>1e-6?normalize(side):vec3(1,0,0);
        segments[k].sideWidth=vec4(side,max(.01,a.sizeRotationSpin.x)*dimensions.x*.5);
        segments[k].color0=a.color;segments[k].color1=b.color;
        segments[k].endWidthFrames=vec4(max(.01,b.sizeRotationSpin.x)*dimensions.x*.5,a.spawnSizeFrame.z,b.spawnSizeFrame.z,0);
    }
}
)GLSL";


/// Resident 8³/12³ gas grid. All 128 lanes cooperate on a bounded field in
/// one workgroup: SSBO barriers separate every phase and avoid CPU readback.
inline constexpr std::string_view kFluidField = R"GLSL(#version 430 core
layout(local_size_x=128) in;
struct VfxGpuParticleState {
    vec4 positionAge;
    vec4 velocityLifetime;
    vec4 color;
    vec4 sizeRotationSpin;
    uvec4 identityFlags;
    vec4 spawnColor;
    vec4 spawnSizeFrame;
};
layout(std430,binding=0) readonly buffer SourceParticles {VfxGpuParticleState particles[];};
layout(std430,binding=1) readonly buffer SourceCounters {uint liveCount;uint nextId;uint overflow;uint reserved;};
struct Collider { vec4 centerKind; vec4 rotation; vec4 extentsRadius; vec4 velocityHeight; vec4 angularVelocity; };
layout(std430, binding = 2) readonly buffer VfxSimulationParams {
    vec4 frameAcceleration;       // dt, acceleration.xyz
    vec4 spawnDynamics;           // drag, lifetime, size.x, size.y
    vec4 spawnPositionRotation;   // position.xyz, rotation
    vec4 spawnVelocitySpin;       // velocity.xyz, spin
    vec4 spawnColor;
    uvec4 countsAndSeed;           // spawnCount, maxParticles, randomSeed, spawnCapacity
    uvec4 ageFlags; // update flags, flipbook mode, frames, quality
    vec4 curlParams; // strength, frequency, phase speed, emitter age
    vec4 windParams; // xyz, turbulence
    uvec4 spawnMeta; // ordered spawn op count, emitter stream, reserved
    vec4 ownerRotation;
    uvec4 collisionMeta; // mode, count, kill, hasSize
    vec4 collisionCoefficients;
    vec4 collisionPlanePoint;
    vec4 collisionPlaneNormal;
    vec4 ownerVelocity;
    vec4 wakeControls;
    vec4 fluidOriginDx; vec4 fluidPreviousOriginDx; vec4 fluidWindCoupling; vec4 fluidControls;
    uvec4 fluidMeta;
    Collider colliders[32];
} params;
struct SpawnOp {uvec4 meta;vec4 low;vec4 high;};
struct FluidCell {vec4 velocityHeat;vec4 solid;};
struct Accum {ivec4 velocityHeat;uvec4 count;};
layout(std430,binding=3) coherent buffer Field {
    vec4 color[256];vec4 dynamics[256];SpawnOp spawnOps[32];
    FluidCell cells[3456];Accum accum[1728];float pressureA[1728];float pressureB[1728];float divergence[1728];
} field;
vec3 Limit(vec3 v,float limit){
    float s=dot(v,v);if(isnan(s)||isinf(s))return vec3(0);
    return s>limit*limit?v*(limit/sqrt(s)):v;
}
vec3 Rotate(vec3 v,vec4 q){return v+2.*cross(q.xyz,cross(q.xyz,v)+q.w*v);}
float SignedDistance(Collider c,vec3 p){
    vec3 r=p-c.centerKind.xyz;uint kind=uint(c.centerKind.w);
    if(kind==1u)return length(r)-max(c.extentsRadius.w,0.);
    vec3 local=Rotate(r,vec4(-c.rotation.xyz,c.rotation.w));
    if(kind==2u){float radius=max(c.extentsRadius.w,0.),h=max(0.,c.velocityHeight.w*.5-radius);
        return length(local-vec3(0,clamp(local.y,-h,h),0))-radius;}
    vec3 d=abs(local)-max(c.extentsRadius.xyz,vec3(0));
    return length(max(d,vec3(0)))+min(0.,max(d.x,max(d.y,d.z)));
}
vec3 SurfaceVelocity(Collider c,vec3 p){
    return Limit(c.velocityHeight.xyz+cross(c.angularVelocity.xyz,p-c.centerKind.xyz),20.);
}
vec3 Curl(vec3 p,float phase){
    return .5*vec3(sin(p.y+phase)+cos(p.z-phase),sin(p.z+phase)+cos(p.x-phase),sin(p.x+phase)+cos(p.y-phase));
}
uint Index(ivec3 c,int n){return uint((c.z*n+c.y)*n+c.x);}
ivec3 Coord(uint i,int n){int j=int(i);return ivec3(j%n,(j/n)%n,j/(n*n));}
uint Neighbor(ivec3 c,int n){return Index(clamp(c,ivec3(0),ivec3(n-1)),n);}
vec4 SamplePrevious(vec3 p,vec3 fallback){
    int n=int(params.fluidMeta.y);if(n!=8&&n!=12)return vec4(fallback,0.);
    vec3 coord=(p-params.fluidPreviousOriginDx.xyz)/params.fluidPreviousOriginDx.w-vec3(.5);
    if(any(lessThan(coord,vec3(-.5)))||any(greaterThan(coord,vec3(float(n)-.5))))return vec4(fallback,0.);
    vec3 u=clamp(coord,vec3(0),vec3(n-1)),f=fract(u);ivec3 lo=ivec3(u);
    uint offset=(1u-params.fluidMeta.z)*1728u;vec4 sum=vec4(0);float weight=0.;
    for(int z=0;z<2;++z)for(int y=0;y<2;++y)for(int x=0;x<2;++x){
        ivec3 c=min(lo+ivec3(x,y,z),ivec3(n-1));FluidCell cell=field.cells[offset+Index(c,n)];
        if(cell.solid.x>.5)continue;
        vec3 w=mix(vec3(1)-f,f,vec3(x,y,z));float a=w.x*w.y*w.z;
        sum+=cell.velocityHeat*a;weight+=a;
    }
    if(weight<=1e-5)return vec4(fallback,0.);
    vec3 edge=min(coord+vec3(.5),vec3(float(n)-.5)-coord);
    float fade=clamp(min(edge.x,min(edge.y,edge.z)),0.,1.);
    return mix(vec4(fallback,0),sum/weight,fade);
}
void SyncField(){memoryBarrierBuffer();barrier();}
void main(){
    int n=int(params.fluidMeta.x);
    if(params.fluidMeta.w!=1u||(n!=8&&n!=12)||params.fluidMeta.z>1u)return;
    uint id=gl_LocalInvocationID.x, stride=gl_WorkGroupSize.x, count=uint(n*n*n);
    uint offset=params.fluidMeta.z*1728u;
    float dx=params.fluidOriginDx.w,dt=params.frameAcceleration.x;
    vec3 origin=params.fluidOriginDx.xyz,center=origin+vec3(dx*float(n)*.5);
    vec3 wind=Limit(params.fluidWindCoupling.xyz,20.);
    for(uint i=id;i<count;i+=stride){field.accum[i].velocityHeat=ivec4(0);field.accum[i].count=uvec4(0);
        field.pressureA[i]=0.;field.pressureB[i]=0.;field.divergence[i]=0.;}
    SyncField();
    // Integer reduction is commutative; at most 4096 * 20 * 1024 fits int32.
    for(uint i=id;i<min(liveCount,min(params.countsAndSeed.y,4096u));i+=stride){
        VfxGpuParticleState p=particles[i];if((p.identityFlags.z&1u)==0u)continue;
        vec3 c=(p.positionAge.xyz-origin)/dx;
        if(any(isnan(c))||any(isinf(c))||any(lessThan(c,vec3(0)))||any(greaterThanEqual(c,vec3(n))))continue;
        uint j=Index(ivec3(c),n);
        float total=p.positionAge.w+p.velocityLifetime.w;
        float heat=total>1e-6?clamp(p.velocityLifetime.w/total,0.,1.):0.;
        ivec4 q=ivec4(round(vec4(Limit(p.velocityLifetime.xyz,20.),heat)*1024.));
        atomicAdd(field.accum[j].velocityHeat.x,q.x);atomicAdd(field.accum[j].velocityHeat.y,q.y);
        atomicAdd(field.accum[j].velocityHeat.z,q.z);atomicAdd(field.accum[j].velocityHeat.w,q.w);
        atomicAdd(field.accum[j].count.x,1u);
    }
    SyncField();
    for(uint i=id;i<count;i+=stride){
        ivec3 c=Coord(i,n);vec3 p=origin+(vec3(c)+.5)*dx;
        vec4 old=SamplePrevious(p,wind),cell=SamplePrevious(p-old.xyz*dt,wind);
        cell.w=clamp(cell.w*exp(-1.2*dt),0.,1.);
        cell.xyz+=(wind-cell.xyz)*(1.-exp(-.6*dt));
        float sources=float(field.accum[i].count.x);
        if(sources>0.){float blend=1.-exp(-5.*dt*min(sources,4.));
            cell=mix(cell,vec4(field.accum[i].velocityHeat)/(1024.*sources),blend);}
        cell.xyz+=(vec3(0,params.fluidControls.x*cell.w,0)+
            Curl((p-center)/(dx*float(n)*.5),params.fluidControls.w)*params.fluidControls.y*(.25+.75*cell.w))*dt;
        float best=1e20;vec3 boundary=vec3(0),wake=vec3(0);
        for(uint j=0u;j<params.collisionMeta.y;++j){
            Collider col=params.colliders[j];float distance=SignedDistance(col,p);
            vec3 surface=SurfaceVelocity(col,p);
            if(distance<=0.&&distance<best){best=distance;boundary=surface;}
            else if(distance>0.&&distance<2.*dx&&dot(surface,surface)>1e-6){
                float w=1.-distance/(2.*dx);wake+=(surface-cell.xyz)*(w*w*params.fluidControls.z);}
        }
        FluidCell outputCell;
        if(best<=0.){outputCell.velocityHeat=vec4(boundary,0);outputCell.solid=vec4(1,0,0,0);}
        else{outputCell.velocityHeat=vec4(Limit(cell.xyz+Limit(wake,50.)*dt,20.),clamp(cell.w,0.,1.));outputCell.solid=vec4(0);}
        field.cells[offset+i]=outputCell;
    }
    SyncField();
    for(uint i=id;i<count;i+=stride){
        if(field.cells[offset+i].solid.x>.5)continue;
        ivec3 c=Coord(i,n);
        uvec3 a=uvec3(Neighbor(c-ivec3(1,0,0),n),Neighbor(c-ivec3(0,1,0),n),Neighbor(c-ivec3(0,0,1),n));
        uvec3 b=uvec3(Neighbor(c+ivec3(1,0,0),n),Neighbor(c+ivec3(0,1,0),n),Neighbor(c+ivec3(0,0,1),n));
        field.divergence[i]=(field.cells[offset+b.x].velocityHeat.x-field.cells[offset+a.x].velocityHeat.x+
          field.cells[offset+b.y].velocityHeat.y-field.cells[offset+a.y].velocityHeat.y+
          field.cells[offset+b.z].velocityHeat.z-field.cells[offset+a.z].velocityHeat.z)/(2.*dx);
    }
    SyncField();
    int iterations=n==12?6:4;
    for(int iter=0;iter<iterations;++iter){
        bool fromA=(iter%2)==0;
        for(uint i=id;i<count;i+=stride){
            float outPressure=0.;
            if(field.cells[offset+i].solid.x<.5){
                ivec3 c=Coord(i,n);
                uint ns[6]=uint[6](Neighbor(c+ivec3(1,0,0),n),Neighbor(c-ivec3(1,0,0),n),
                    Neighbor(c+ivec3(0,1,0),n),Neighbor(c-ivec3(0,1,0),n),Neighbor(c+ivec3(0,0,1),n),Neighbor(c-ivec3(0,0,1),n));
                float sum=0.;int used=0;
                for(int j=0;j<6;j++)if(ns[j]!=i&&field.cells[offset+ns[j]].solid.x<.5){
                    sum+=fromA?field.pressureA[ns[j]]:field.pressureB[ns[j]];used++;}
                if(used>0)outPressure=clamp((sum-field.divergence[i]*dx*dx)/float(used),-100.,100.);
            }
            if(fromA)field.pressureB[i]=outPressure;else field.pressureA[i]=outPressure;
        }
        SyncField();
    }
    for(uint i=id;i<count;i+=stride){
        if(field.cells[offset+i].solid.x>.5)continue;
        ivec3 c=Coord(i,n);vec3 gradient=vec3(0),v=field.cells[offset+i].velocityHeat.xyz;
        for(int axis=0;axis<3;++axis){
            ivec3 d=ivec3(0);d[axis]=1;uint a=Neighbor(c-d,n),b=Neighbor(c+d,n);
            bool sa=field.cells[offset+a].solid.x>.5,sb=field.cells[offset+b].solid.x>.5;
            float pa=sa?field.pressureA[i]:field.pressureA[a],pb=sb?field.pressureA[i]:field.pressureA[b];
            gradient[axis]=(pb-pa)*(.5/dx);v[axis]-=gradient[axis];
            if(sa)v[axis]=max(v[axis],field.cells[offset+a].velocityHeat[axis]);
            if(sb)v[axis]=min(v[axis],field.cells[offset+b].velocityHeat[axis]);
        }
        field.cells[offset+i].velocityHeat.xyz=Limit(v,20.);
    }
}
)GLSL";

} // namespace AE::Render::Shader::VfxGpu
