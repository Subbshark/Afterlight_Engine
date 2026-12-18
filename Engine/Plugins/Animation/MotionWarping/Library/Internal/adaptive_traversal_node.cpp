// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motion_warp_nodes.h"
#include "motion_warp_node_settings.h"
#include "character_route_solver.h"
#include "root_route_solver.h"

#include <cmath>
#include <cstdint>
#include <cstring>

namespace AE::MotionWarping::Nodes {
namespace {
uint32_t DescribeVault(void*, const AeGraphNodeView*, char* out, uint32_t cap) {
    return Copy(
        "bool\tlocomotion_handoff\tLocomotion handoff\tOpt in to an outer Blend by Bool with vault as True and locomotion as False\t0\t1\t1\t0\t\n"
        "bool\trequery_locomotion\tQuery fresh locomotion pose\tReseed a direct playback source once after low-vault touchdown\t0\t1\t1\t0\t\n"
        "number\treach\tProbe reach (m)\tHow far the character looks for a barrier\t0.05\t2\t0.01\t0.8\t\n"
        "number\tvault_takeoff_gap\tVault takeoff gap (m)\tMaximum capsule distance to start a vault; probe reach can stay farther\t0.02\t0.24\t0.01\t0.10\t\n"
        "number\tmin_height\tMin height (m)\tBelow this it is not a vault\t0.1\t1.35\t0.01\t0.30\t\n"
        "number\tmax_height\tMax height (m)\tReject taller obstacles\t0.1\t1.35\t0.01\t0.85\t\n"
        "number\tmax_depth\tMax depth (m)\tReject barriers thicker than this\t0.08\t2\t0.01\t1.10\t\n"
        "number\tlanding_gap\tLanding gap (m)\tAdditional distance beyond the barrier and capsule\t0.05\t0.65\t0.01\t0.14\t\n"
        "number\tclearance\tTop clearance (m)\tExtra height for the in-place route; authored mantle uses the clip\t0.05\t0.4\t0.01\t0.10\t\n"
        "number\ttravel_start\tForward start\tNormalized route phase when forward movement starts\t0\t0.98\t0.01\t0.30\t\n"
        "number\ttravel_end\tForward end\tNormalized route phase when forward movement ends\t0.02\t1\t0.01\t0.78\t\n"
        "number\trise_end\tRise end\tNormalized phase at which the capsule first reaches the apex\t0.02\t0.98\t0.01\t0.32\t\n"
        "number\tdescent_start\tDescent start\tNormalized phase to leave the apex and descend\t0.02\t0.98\t0.01\t0.74\t\n"
        "number\tduration\tVault duration (s)\tMaps the in-place clip onto the swept route\t0.4\t3\t0.01\t0.9\t\n"
        "number\tmantle_height\tMax mantle height (m)\tRequires a separate mantle clip and room to land on top\t0.1\t2.5\t0.01\t1.65\t\n"
        "number\tmantle_duration\tMantle duration (s)\tDuration of the in-place mantle; authored mantle uses the clip duration\t0.4\t4\t0.01\t1.3\t\n"
        "bool\tmantle_root_motion\tMantle root motion\tUse authored lift and travel instead of the procedural mantle arc\t0\t1\t1\t0\t\n"
        "bone\tmantle_root_bone\tMantle root bone\tTop-level motion root with authored rise and forward travel\t\t\t\t\tRoot\n"
        "number\tmantle_root_fit\tMax root fit scale\tBound how much authored rise and travel can be scaled to the detected ledge\t1\t3\t0.05\t1.5\t\n"
        "bool\tgrip_enabled\tAdapt mantle grip\tUse the input mantle clip's Grip Start and Grip End events\t0\t1\t1\t0\t\n"
        "bone\tgrip_left\tLeft wrist\tWrist under its direct forearm and upper arm\t\t\t\t\t\n"
        "bone\tgrip_right\tRight wrist\tWrist under its direct forearm and upper arm\t\t\t\t\t\n"
        "number\tgrip_blend\tGrip blend (clip s)\tSmooth approach before Grip Start and release after Grip End\t0.01\t1\t0.01\t0.08\t\n"
        "number\tgrip_depth\tGrip inset (m)\tContact offset from the detected front face onto the ledge\t0.01\t0.30\t0.01\t0.06\t\n"
        "number\tgrip_lift\tWrist lift (m)\tClearance above the contact surface for this rig's wrist pivot\t0\t0.20\t0.01\t0.04\t\n"
        "number\tgrip_adjust\tMax wrist adjustment (m)\tRefuse the mantle if either wrist needs a greater correction\t0.02\t0.70\t0.01\t0.30\t\n"
        "bool\tdebug_gizmo\tDebug gizmo\tShow the last real traversal attempt in Play-in-Editor\t0\t1\t1\t0\t\n",out,cap);
}
void RouteSettings(void*,const AeGraphNodeView* node,AeGraphRoutePolicy* out) {
    if (!out) return;
    *out={};
    if (Number(node,"debug_gizmo",0)>=.5) out->flags|=AE_GRAPH_ROUTE_DEBUG;
    if (Number(node,"mantle_root_motion",0)>=.5) out->flags|=AE_GRAPH_ROUTE_AUTHORED_ROOT;
    if (Number(node,"grip_enabled",0)>=.5) out->flags|=AE_GRAPH_ROUTE_PLANT_HANDS;
    const auto text=[&](const char* key,char* dest,uint32_t cap,const char* fallback) {
        if (const auto n=ae::Plugin::Graph()->settingText(node,key,dest,cap); !n || n>cap) Copy(fallback,dest,cap);
    };
    text("mantle_root_bone",out->rootBone,sizeof(out->rootBone),"Root");
    text("grip_left",out->wrist[0],sizeof(out->wrist[0]),"");
    text("grip_right",out->wrist[1],sizeof(out->wrist[1]),"");
    out->reach=static_cast<float>(Number(node,"reach",.8));
    out->inset=static_cast<float>(Number(node,"grip_depth",.06));
    out->lift=static_cast<float>(Number(node,"grip_lift",.04));
    out->maxAdjustment=static_cast<float>(Number(node,"grip_adjust",.30));
}
int32_t ContactWindow(void*,const AeGraphNodeView* node,double seconds,const AeGraphTimedMarker* markers,
                      uint32_t count,AeGraphContactWindow* out) {
    const float blend=static_cast<float>(Number(node,"grip_blend",.08));
    if (!(seconds>0) || !std::isfinite(seconds) || !(blend>0) || !std::isfinite(blend) || !markers || !out) return 0;
    double start=-1,end=-1;
    bool seenStart=false,seenEnd=false;
    for (uint32_t i=0;i<count;++i) {
        const auto& m=markers[i];
        if (!m.name) continue;
        const bool first=std::strcmp(m.name,"Grip Start")==0;
        if (!first && std::strcmp(m.name,"Grip End")!=0) continue;
        bool& seen=first?seenStart:seenEnd;
        if (seen || !std::isfinite(m.seconds)) return 0;
        seen=true; (first?start:end)=m.seconds;
    }
    if (start<blend || end<=start || end+blend>seconds) return 0;
    *out={static_cast<float>(start/seconds),static_cast<float>(end/seconds),static_cast<float>(blend/seconds)};
    return 1;
}
void PlanRoute(void*, const AeGraphNodeView* node, const AeGraphCharacterRouteRequest* route, AeGraphCharacterRoute* out) {
    const auto read=[&](const char* key,float fallback){ return static_cast<float>(Number(node,key,fallback)); };
    CharacterRouteSettings s;
    s.reach=read("reach",s.reach); s.minHeight=read("min_height",s.minHeight); s.maxHeight=read("max_height",s.maxHeight);
    s.vaultTakeoffGap=read("vault_takeoff_gap",s.vaultTakeoffGap);
    s.maxDepth=read("max_depth",s.maxDepth); s.landingGap=read("landing_gap",s.landingGap);
    s.overhead=read("clearance",s.overhead); s.duration=read("duration",s.duration);
    s.mantleHeight=read("mantle_height",s.mantleHeight); s.mantleDuration=read("mantle_duration",s.mantleDuration);
    if (route && out) *out=PlanCharacterRoute(*route,s);
}
void DrawRoute(void*,const AeGraphRouteTrace* t,const AeGraphOverlaySink* g) {
    if (!t || !g || t->structSize<sizeof(*t) || g->structSize<sizeof(*g) ||
        t->state==AE_GRAPH_TRACE_NONE || t->pathCount>AE_GRAPH_MAX_ROOT_ROUTE_KEYS ||
        (t->pathCount && !t->path) || !g->line || !g->box || !g->cross || !g->title || !g->label) return;
    constexpr auto obstacle=AE_GRAPH_OVERLAY_WARN, route=AE_GRAPH_OVERLAY_INFO;
    const bool failed=t->state==AE_GRAPH_TRACE_REFUSED || t->state==AE_GRAPH_TRACE_INTERRUPTED;
    const auto landing=failed ? AE_GRAPH_OVERLAY_ERROR : AE_GRAPH_OVERLAY_GOOD;
    const bool mantle=(t->flags&AE_GRAPH_ROUTE_MANTLE)!=0;
    if (t->flags&AE_GRAPH_ROUTE_OBSTACLE) g->box(g->context,t->obstacleCenter.xyz,t->obstacleHalf.xyz,obstacle,2.F);
    if (t->flags&AE_GRAPH_ROUTE_PROBED) g->line(g->context,t->start.xyz,t->probeEnd.xyz,obstacle,1.8F);
    for (std::uint32_t i=1;i<t->pathCount;++i) g->line(g->context,t->path[i-1].xyz,t->path[i].xyz,route,2.6F);
    if ((t->flags&AE_GRAPH_ROUTE_PROBED) && t->pathCount) g->box(g->context,t->reached.xyz,t->half.xyz,route,1.4F);
    if ((t->flags&AE_GRAPH_ROUTE_LANDING) && (!failed || t->pathCount)) {
        const float x=t->landing.xyz[0], y=t->landing.xyz[1]-t->half.xyz[1]+.012F, z=t->landing.xyz[2];
        const float footprint[]{x,y,z}, half[]{t->half.xyz[0],.011F,t->half.xyz[2]};
        g->box(g->context,footprint,half,landing,2.5F);
        constexpr float arm=.11F;
        const float left[]{x-arm,y,z}, right[]{x+arm,y,z}, back[]{x,y,z-arm}, front[]{x,y,z+arm};
        g->line(g->context,left,right,landing,2.4F);
        g->line(g->context,back,front,landing,2.4F);
    }
    if (t->flags&AE_GRAPH_ROUTE_BLOCKED) {
        g->box(g->context,t->blocked.xyz,t->half.xyz,AE_GRAPH_OVERLAY_ERROR,2.1F);
        g->cross(g->context,t->blocked.xyz,AE_GRAPH_OVERLAY_ERROR,7.F,2.5F);
    }
    const char* title=t->state==AE_GRAPH_TRACE_REFUSED ? "TRAVERSAL  /  REFUSED" :
        t->state==AE_GRAPH_TRACE_INTERRUPTED ? "TRAVERSAL  /  STOPPED" :
        t->state==AE_GRAPH_TRACE_COMPLETE ? (mantle ? "MANTLE  /  LANDED" : "VAULT  /  LANDED") :
        (mantle ? "MANTLE  /  PATH CLEAR" : "VAULT  /  PATH CLEAR");
    g->title(g->context,title,landing);
    if (t->reason && *t->reason) g->label(g->context,t->reason,AE_GRAPH_OVERLAY_ERROR);
    else {
        g->label(g->context,"Obstacle",obstacle);
        g->label(g->context,"Swept body",route);
        g->label(g->context,"Landing",AE_GRAPH_OVERLAY_GOOD);
    }
}
int32_t LedgeContact(void*,const AeGraphNodeView* node,const AeGraphSurfaceContactRequest* r,float out[3]) {
    if (!r || r->structSize<sizeof(*r) || !r->raycast || !r->surface || !out) return 0;
    constexpr float edgeProbe=.04F;
    const auto inset=static_cast<float>(Number(node,"grip_depth",.06));
    const auto lift=static_cast<float>(Number(node,"grip_lift",.04));
    if (!(inset>=.01F && inset<=.30F && lift>=0.F && lift<=.20F)) return 0;
    const float side[]{-r->forward[2],0,r->forward[0]};
    const float lateral=(r->authoredPoint[0]-r->characterStart[0])*side[0]+
                        (r->authoredPoint[2]-r->characterStart[2])*side[2];
    const float from[]{r->characterStart[0]+side[0]*lateral,r->surfaceTop-edgeProbe,
                       r->characterStart[2]+side[2]*lateral};
    AeGraphSurfaceHit face{};
    if (!r->raycast(r->context,from,r->forward,r->probeReach,&face) || face.entity!=r->surface ||
        face.normal[0]*r->forward[0]+face.normal[1]*r->forward[1]+face.normal[2]*r->forward[2]>-.85F)
        return 0;
    const float above[]{face.position[0]+r->forward[0]*inset,r->surfaceTop+edgeProbe,
                        face.position[2]+r->forward[2]*inset};
    const float down[]{0,-1,0};
    AeGraphSurfaceHit top{};
    if (!r->raycast(r->context,above,down,2.F*edgeProbe,&top) || top.entity!=r->surface || top.normal[1]<.97F)
        return 0;
    out[0]=top.position[0]; out[1]=top.position[1]+lift; out[2]=top.position[2];
    return 1;
}
int32_t ProceduralCurve(void*, const AeGraphNodeView* node, AeGraphRouteCurve* out) {
    if (!out) return 0;
    *out={static_cast<float>(Number(node,"travel_start",.30)),static_cast<float>(Number(node,"travel_end",.78)),
          static_cast<float>(Number(node,"rise_end",.32)),static_cast<float>(Number(node,"descent_start",.74))};
    return 1;
}
int32_t FitRoute(void*, const AeGraphNodeView* node, const AeGraphRootRouteRequest* route, AeGraphRootRouteKey* out) {
    return route && FitRootRoute(*route,static_cast<float>(Number(node,"mantle_root_fit",1.5)),out) ? 1 : 0;
}
AeResult VaultPose(void*, void*, const AeGraphStepContext*, float, AeGraphPose*) { return AE_OK; }
} // namespace

AeGraphNodeType MakeAdaptiveTraversalNode(const AeGraphNodeType& groundWarp) noexcept {
    AeGraphNodeType type{};
    type.structSize = sizeof(type);
    type.category = groundWarp.category;
    // Preserve the existing warp instance lifecycle and validate/step contract.
    // Traversal supplies its own route and pose callbacks, not ground alignment.
    type.validate = groundWarp.validate;
    type.create = groundWarp.create;
    type.clone = groundWarp.clone;
    type.destroy = groundWarp.destroy;
    type.step = groundWarp.step;
    type.typeName = "motionwarping.low_vault";
    type.displayName = "Adaptive Traversal";
    type.editorIcon = AE_GRAPH_ICON_COLLIDER;
    type.sceneTargetKind = AE_GRAPH_SCENE_TARGET_NONE;
    type.sceneTargetLabel = nullptr;
    type.describe = DescribeVault;
    type.modifyPose = VaultPose;
    type.fitRootRoute = FitRoute;
    type.planCharacterRoute = PlanRoute;
    type.routePolicy = RouteSettings;
    type.contactWindow = ContactWindow;
    type.routeCurve = ProceduralCurve;
    type.surfaceContact = LedgeContact;
    type.routeOverlay = DrawRoute;
    return type;
}
} // namespace AE::MotionWarping::Nodes
