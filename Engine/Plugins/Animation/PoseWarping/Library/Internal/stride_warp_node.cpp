// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "stride_warp_node.h"

#include "ae_plugin.hpp"
#include "stride_warp_solver.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>

namespace AE::PoseWarping {
namespace {

constexpr std::array kKeys{"thigh_left","shin_left","foot_left","thigh_right","shin_right","foot_right"};
constexpr std::array kHumanoid{"AE_Thigh_LE","AE_Shin_LE","AE_Foot_LE","AE_Thigh_RE","AE_Shin_RE","AE_Foot_RE"};
constexpr float kMinClipSpeed = 0.01F;
constexpr float kMaxClipSpeed = 30.F;
constexpr float kMaxIdleSpeed = 10.F;
constexpr float kMaxHeading = 180.F;

std::uint32_t Copy(const char* text, char* out, const std::uint32_t capacity) noexcept {
    const auto size = static_cast<std::uint32_t>(std::strlen(text));
    if (out && capacity > 0) {
        const auto copied = std::min(size, capacity - 1U);
        std::memcpy(out, text, copied);
        out[copied] = '\0';
    }
    return size + 1U;
}
float Number(const AeGraphNodeView* node, const char* key, const float fallback) noexcept {
    double value = 0;
    return ae::Plugin::Graph()->settingNumber(node, key, &value) == AE_OK ? static_cast<float>(value) : fallback;
}
std::string Text(const AeGraphNodeView* node, const char* key, const char* fallback = "") {
    char value[192]{};
    const auto size = ae::Plugin::Graph()->settingText(node, key, value, sizeof(value));
    if (size > sizeof(value)) throw std::length_error("Stride Warp setting is too long");
    return size > 0 ? value : fallback;
}

struct Settings {
    std::array<std::string, 6> names;
    std::string characterSpeed, characterDirection, weightParameter;
    float manualScale = 1.F;
    float minScale = 0.55F, maxScale = 1.6F, blendRate = 5.F;
    float clipSpeed = 1.4F, idleSpeed = 0.05F;
    float heading = 0.F, facingHeading = 0.F, weight = 1.F;

    [[nodiscard]] StrideSettings Solver() const noexcept {
        return {{{{names[0],names[1],names[2]}, {names[3],names[4],names[5]}}}, minScale, maxScale, blendRate};
    }
    [[nodiscard]] bool Valid() const noexcept {
        return ValidStrideSettings(Solver()) && manualScale >= 0.25F && manualScale <= 2.5F &&
               clipSpeed >= kMinClipSpeed && clipSpeed <= kMaxClipSpeed &&
               idleSpeed >= 0.F && idleSpeed <= kMaxIdleSpeed &&
               std::abs(heading) <= kMaxHeading && std::abs(facingHeading) <= kMaxHeading &&
               weight >= 0.F && weight <= 1.F;
    }
};
Settings Read(const AeGraphNodeView* node) {
    Settings s;
    for (std::size_t i = 0; i < s.names.size(); ++i) s.names[i] = Text(node, kKeys[i], kHumanoid[i]);
    s.characterSpeed = Text(node, "character_speed");
    s.characterDirection = Text(node, "character_direction");
    s.weightParameter = Text(node, "weight_parameter");
    s.manualScale = Number(node, "stride_scale", s.manualScale);
    s.minScale = Number(node, "min_stride", s.minScale);
    s.maxScale = Number(node, "max_stride", s.maxScale);
    s.blendRate = Number(node, "blend_rate", s.blendRate);
    s.clipSpeed = Number(node, "clip_speed", s.clipSpeed);
    s.idleSpeed = Number(node, "idle_speed", s.idleSpeed);
    s.heading = Number(node, "heading", s.heading);
    s.facingHeading = Number(node, "facing_heading", s.facingHeading);
    s.weight = Number(node, "weight", s.weight);
    return s;
}
std::uint32_t Validate(void*, const AeGraphNodeView* node, char* out, std::uint32_t capacity) {
    try {
        if (Read(node).Valid()) return 0;
        return Copy("Choose six distinct leg bones, a positive clip speed, and stride bounds surrounding 1.", out, capacity);
    } catch (...) { return Copy("Stride Warp settings could not be read.", out, capacity); }
}

struct Instance {
    Settings settings;
    StrideState state;
    std::atomic<StrideStatus> status{StrideStatus::Disabled};
    explicit Instance(Settings s) : settings(std::move(s)) {}
    Instance(const Instance& other) : settings(other.settings), state(other.state), status(other.status.load()) {}
};
void* Create(void*, const AeGraphNodeView* node) {
    try {
        auto settings = Read(node);
        return settings.Valid() ? new Instance(std::move(settings)) : nullptr;
    } catch (...) { return nullptr; }
}
void* Clone(void*, void* raw) {
    try { return new Instance(*static_cast<Instance*>(raw)); }
    catch (...) { return nullptr; }
}
void Destroy(void*, void* raw) { delete static_cast<Instance*>(raw); }
std::int32_t Step(void*, void*, const AeGraphStepContext*, const AeGraphStep*, AeGraphPlayback*) { return 0; }

AeResult Modify(void*, void* raw, const AeGraphStepContext* context, const float dt, AeGraphPose* pose) {
    auto& instance = *static_cast<Instance*>(raw);
    const auto& s = instance.settings;
    const auto* graph = ae::Plugin::Graph();
    StrideInput input{s.manualScale, s.heading, s.weight};
    bool valid = pose != nullptr;
    if (!s.characterSpeed.empty()) {
        double speed = 0;
        valid = valid && graph->parameterNumber(context, s.characterSpeed.c_str(), &speed) == AE_OK &&
                std::isfinite(speed) && speed >= 0;
        if (valid) {
            // Avoid converting an extremely large but finite graph scalar into infinity.
            const double range = static_cast<double>(s.maxScale) + 1.0;
            input.scale = speed <= s.idleSpeed ? 1.F :
                          static_cast<float>(std::min(speed / s.clipSpeed, range));
        }
    }
    if (!s.characterDirection.empty()) {
        double dir = 0;
        valid = valid && graph->parameterNumber(context, s.characterDirection.c_str(), &dir) == AE_OK &&
                std::isfinite(dir) && std::abs(dir) <= kMaxHeading;
        if (valid) input.heading = s.facingHeading - static_cast<float>(dir);
    }
    if (!s.weightParameter.empty()) {
        double weight = 0;
        valid = valid && graph->parameterNumber(context, s.weightParameter.c_str(), &weight) == AE_OK &&
                weight >= 0 && weight <= 1;
        if (valid) input.weight = static_cast<float>(weight);
    }
    const auto status = valid ? ApplyStrideWarp(*pose,s.Solver(),input,instance.state,dt) : StrideStatus::InvalidInput;
    instance.status.store(status);
    if (status == StrideStatus::InvalidInput || status == StrideStatus::InvalidRig) {
        instance.state = {};
        return AE_ERR_INVALID_ARGUMENT;
    }
    return AE_OK;
}
std::uint32_t Explain(void*, void* raw, char* out, std::uint32_t capacity) {
    switch (static_cast<Instance*>(raw)->status.load()) {
    case StrideStatus::Applied: return Copy("Warping stride along travel; root motion unchanged.", out, capacity);
    case StrideStatus::Limited: return Copy("Stride limited by settings, leg reach or knee bend plane.", out, capacity);
    case StrideStatus::InvalidRig:
        return Copy("Use distinct thigh → shin → foot chains with uniform positive bone scales.", out, capacity);
    case StrideStatus::InvalidInput:
        return Copy("Check the speed, direction and weight parameter bindings. Input pose preserved.", out, capacity);
    default: return Copy("No stride correction at the current speed or weight.", out, capacity);
    }
}
std::uint32_t Describe(void*, const AeGraphNodeView*, char* out, std::uint32_t capacity) {
    return Copy(
        "bone\tthigh_left\tLeft thigh\tFirst bone of the left leg\t\t\t\t\tAE_Thigh_LE\n"
        "bone\tshin_left\tLeft shin\tDirect child of the left thigh\t\t\t\t\tAE_Shin_LE\n"
        "bone\tfoot_left\tLeft foot\tDirect child of the left shin; its animated facing is preserved\t\t\t\t\tAE_Foot_LE\n"
        "bone\tthigh_right\tRight thigh\tFirst bone of the right leg\t\t\t\t\tAE_Thigh_RE\n"
        "bone\tshin_right\tRight shin\tDirect child of the right thigh\t\t\t\t\tAE_Shin_RE\n"
        "bone\tfoot_right\tRight foot\tDirect child of the right shin; its animated facing is preserved\t\t\t\t\tAE_Foot_RE\n"
        "number\tstride_scale\tStride scale\tManual foot travel multiplier when no Character speed is bound\t0.25\t2.5\t0.01\t1\t\n"
        "text\tcharacter_speed\tCharacter speed\tOptional Character Speed float in m/s; speed divided by Clip speed replaces manual scale\t\t\t\t\t\n"
        "number\tclip_speed\tClip speed\tAuthored ground travel speed in m/s at the current clip play rate\t0.01\t30\t0.01\t1.4\t\n"
        "number\tidle_speed\tIdle speed\tWhen Character speed is below this threshold, fade the stride multiplier back to 1\t0\t10\t0.01\t0.05\t\n"
        "number\theading\tTravel heading\tSkeleton-space stride axis: +Z is zero and +X is +90\t-180\t180\t1\t0\t\n"
        "text\tcharacter_direction\tCharacter direction\tOptional right-positive Character Direction float overriding Travel heading\t\t\t\t\t\n"
        "number\tfacing_heading\tFacing heading\tCharacter forward in skeleton space; only used with Character direction\t-180\t180\t1\t0\t\n"
        "number\tmin_stride\tMinimum scale\tLower bound even in Character speed mode\t0.25\t1\t0.01\t0.55\t\n"
        "number\tmax_stride\tMaximum scale\tUpper bound even in Character speed mode\t1\t2.5\t0.01\t1.6\t\n"
        "number\tblend_rate\tStride blend rate\tMaximum stride multiplier change per second; zero is immediate\t0\t100\t0.1\t5\t\n"
        "number\tweight\tWeight\t0 preserves the input pose, 1 applies the full adjustment\t0\t1\t0.01\t1\t\n"
        "text\tweight_parameter\tWeight parameter\tOptional float in [0,1] overriding Weight\t\t\t\t\t\n",
        out, capacity);
}

int Match(const AeGraphSetupRig& rig, const char* name) {
    const int mapped = rig.findHumanoidRole ? rig.findHumanoidRole(rig.context, name) : -1;
    if (mapped >= 0 && static_cast<std::uint32_t>(mapped) < rig.count) return mapped;
    int match = -1;
    for (std::uint32_t i = 0; i < rig.count; ++i) {
        if (!rig.bones[i].name || std::string_view{rig.bones[i].name} != name) continue;
        if (match >= 0) return -1;
        match = static_cast<int>(i);
    }
    return match;
}
void Setup(void*, const AeGraphSetupRig* rig, const std::uint32_t action, AeGraphSetupOutput* out) {
    if (!out) return;
    *out = {};
    if (!rig || !rig->bones || action != AE_GRAPH_SETUP_STANCE) return;
    std::array<int, 6> bones{};
    for (std::size_t i = 0; i < bones.size(); ++i) {
        bones[i] = Match(*rig, kHumanoid[i]);
        if (bones[i] < 0 || std::find(bones.begin(), bones.begin()+i, bones[i]) != bones.begin()+i ||
            (i%3 != 0 && rig->bones[bones[i]].parent != bones[i-1])) {
            Copy("Could not map both direct humanoid leg chains. Select the six bones manually.",
                 out->message, sizeof(out->message));
            return;
        }
    }
    out->count = static_cast<std::uint32_t>(bones.size());
    for (std::size_t i = 0; i < bones.size(); ++i) {
        Copy(kKeys[i], out->fields[i].key, sizeof(out->fields[i].key));
        out->fields[i].isBone = 1;
        out->fields[i].bone = static_cast<std::uint32_t>(bones[i]);
    }
    Copy("Mapped both leg chains. Confirm clip speed and travel heading.", out->message, sizeof(out->message));
}

} // namespace

AeGraphNodeType MakeStrideWarpNode() noexcept {
    AeGraphNodeType type{};
    type.structSize = sizeof(type);
    type.typeName = "posewarping.stride";
    type.displayName = "Stride Warp";
    type.category = "Pose Warping";
    type.editorIcon = AE_GRAPH_ICON_TWO_BONE_IK;
    type.validate = Validate;
    type.create = Create;
    type.clone = Clone;
    type.destroy = Destroy;
    type.step = Step;
    type.explain = Explain;
    type.describe = Describe;
    type.modifyPose = Modify;
    type.quickSetupActions = AE_GRAPH_SETUP_STANCE;
    type.quickSetup = Setup;
    return type;
}

} // namespace AE::PoseWarping
