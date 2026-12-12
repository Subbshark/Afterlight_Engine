// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_plugin.hpp"
#include "motion_warp_solver.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#include <numbers>

namespace {
using namespace AE::MotionWarping;
struct Instance {
    Settings settings;
    State state{};
    std::atomic<AeGraphWarpStatus> status{AE_GRAPH_WARP_WAITING};
};
uint32_t Copy(const char* text, char* out, uint32_t capacity) {
    const auto size = static_cast<uint32_t>(std::strlen(text));
    if (out && capacity) {
        const auto n = std::min(size, capacity-1);
        std::memcpy(out, text, n);
        out[n] = '\0';
    }
    return size+1;
}
double Number(const AeGraphNodeView* node, const char* key, double fallback) {
    double value = fallback;
    return ae::Plugin::Graph()->settingNumber(node,key,&value)==AE_OK ? value : fallback;
}
Settings Read(const AeGraphNodeView* node) {
    constexpr double rad = std::numbers::pi / 180;
    Settings s;
    s.window.startSeconds = Number(node,"start",0.15);
    s.window.endSeconds = Number(node,"end",0.85);
    s.window.markerOffsetXZ[0] = static_cast<float>(Number(node,"offset_x",0));
    s.window.markerOffsetXZ[1] = static_cast<float>(Number(node,"offset_z",0));
    s.window.markerYawOffset = static_cast<float>(Number(node,"facing",0) * rad);
    s.maxTranslation = static_cast<float>(Number(node,"max_distance",0.65));
    s.maxYaw = static_cast<float>(Number(node,"max_yaw",60) * rad);
    s.positionTolerance = static_cast<float>(Number(node,"arrival_cm",3) / 100);
    s.yawTolerance = static_cast<float>(Number(node,"arrival_yaw",5) * rad);
    return s;
}
uint32_t Validate(void*, const AeGraphNodeView* node, char* out, uint32_t cap) {
    return Valid(Read(node)) ? 0 : Copy("Choose valid limits and a warp window at least 0.1 sec long.",out,cap);
}
void* Create(void*, const AeGraphNodeView* node) {
    const auto s = Read(node);
    return Valid(s) ? new (std::nothrow) Instance{s} : nullptr;
}
void* Clone(void*, void* raw) {
    auto& self = *static_cast<Instance*>(raw);
    auto* copy = new (std::nothrow) Instance{self.settings, self.state};
    if (copy) copy->status.store(self.status.load());
    return copy;
}
void Destroy(void*, void* raw) { delete static_cast<Instance*>(raw); }
int32_t NoPlayback(void*, void*, const AeGraphStepContext*, const AeGraphStep*, AeGraphPlayback*) { return 0; }
int32_t Window(void*, void* raw, AeGraphWarpWindow* out) {
    *out = static_cast<Instance*>(raw)->settings.window;
    return 1;
}
void Warp(void*, void* raw, const AeGraphWarpStep* frame, AeGraphWarpOutput* out) {
    auto& self = *static_cast<Instance*>(raw);
    *out = Step(self.settings,self.state,*frame);
    const auto status = static_cast<AeGraphWarpStatus>(out->status);
    const auto previous = self.status.exchange(status);
    if (status != previous && frame->valid &&
        (status == AE_GRAPH_WARP_ALIGNED || status == AE_GRAPH_WARP_BLOCKED || status == AE_GRAPH_WARP_OUT_OF_RANGE)) {
        const char* label = status == AE_GRAPH_WARP_ALIGNED ? "Aligned" :
            status == AE_GRAPH_WARP_BLOCKED ? "Blocked" : "Out of range";
        char message[200];
        const double distance = std::hypot(frame->actorXZ[0]-frame->targetXZ[0], frame->actorXZ[1]-frame->targetXZ[1]);
        const double yawError = std::abs(std::remainder(frame->actorYaw-frame->targetYaw,2*std::numbers::pi)) *
            180 / std::numbers::pi;
        std::snprintf(message,sizeof(message),"%s at target (%.3f, %.3f): %.3f m, %.2f deg from arrival",
                      label,frame->targetXZ[0],frame->targetXZ[1],distance,yawError);
        try { ae::Plugin::Log(AE_LOG_INFO,"warp",message); } catch (...) {}
    }
}
uint32_t Explain(void*, void* raw, char* out, uint32_t cap) {
    const char* labels[]{
        "Waiting for the authored warp window.",
        "Warping ground root motion through the character controller.",
        "Aligned: position and facing verified after movement.",
        "Blocked or target moved; interaction withheld until the clip restarts.",
        "Adjustment exceeds the configured travel or yaw limit.",
        "Needs a live Physics graph, non-looping root-motion Clip, marker and Character3D."};
    return Copy(labels[static_cast<Instance*>(raw)->status.load()],out,cap);
}
uint32_t Describe(void*, const AeGraphNodeView*, char* out, uint32_t cap) {
    return Copy(
        "number\tstart\tStart (s)\tTime in the input Clip, not gameplay time\t0\t600\t0.01\t0.15\t\n"
        "number\tend\tAlign by (s)\tThe character must reach the marker at this clip time\t0.1\t600\t0.01\t0.85\t\n"
        "number\toffset_x\tMarker X (m)\tExtra marker-local lateral offset\t-10\t10\t0.01\t0\t\n"
        "number\toffset_z\tMarker Z (m)\tExtra marker-local forward offset\t-10\t10\t0.01\t0\t\n"
        "number\tfacing\tFacing offset\tExtra yaw in degrees from the marker’s forward axis\t-180\t180\t1\t0\t\n"
        "number\tmax_distance\tMax adjustment (m)\tMaximum change from the clip's natural endpoint\t0\t3\t0.01\t0.65\t\n"
        "number\tmax_yaw\tMax yaw\tMaximum facing correction in degrees\t0\t180\t1\t60\t\n"
        "number\tarrival_cm\tArrival tolerance (cm)\tVerify the controller actually reached the marker\t0.1\t10\t0.1\t3\t\n"
        "number\tarrival_yaw\tFacing tolerance\tArrival tolerance in degrees\t0.06\t20\t0.1\t5\t\n",out,cap);
}
int Initialize() {
    const auto* graph = ae::Plugin::Graph();
    if (!graph || graph->header.structSize < offsetof(AeGraphService, nodeTypeStructSize)+sizeof(graph->nodeTypeStructSize) ||
        graph->nodeTypeStructSize < sizeof(AeGraphNodeType)) return 1;
    AeGraphNodeType type{};
    type.structSize = sizeof(type);
    type.typeName = "motionwarping.align";
    type.validate = Validate;
    type.create = Create;
    type.clone = Clone;
    type.destroy = Destroy;
    type.step = NoPlayback;
    type.explain = Explain;
    type.describe = Describe;
    type.rootWarpWindow = Window;
    type.stepRootWarp = Warp;
    return graph->registerNodeType(ae::Plugin::Host(),&type)==AE_OK ? 0 : 1;
}
void Shutdown() {}
const char* const capabilities[]{AE_CAPABILITY_RUNTIME_GRAPH};
} // namespace
AE_DEFINE_PLUGIN("ae.motionwarping", "Motion Warping", 0U, 1U, 0U, capabilities, Initialize, Shutdown)
