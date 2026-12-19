// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "procedural_lean_node.h"
#include "procedural_lean_solver.h"
#include "leg_node.h"

#include <array>
#include <atomic>
#include <cmath>
#include <string>
#include <utility>

namespace AE::PoseWarping {
namespace {
using LegNode::Copy;
using LegNode::Number;
using LegNode::Text;
constexpr std::array kRoles{"AE_Hips_CE", "AE_Spine1_CE", "AE_Spine5_CE"};
constexpr std::array kKeys{"hips", "spine", "chest"};

struct Settings {
    std::string hips, spine, chest, acceleration, weightParameter, resetParameter;
    LeanSettings tuning{};
    LeanInput input{};

    LeanSettings Solver() const noexcept {
        auto s = tuning;
        s.hips = hips;
        s.spine = spine;
        s.chest = chest;
        return s;
    }
    bool Valid() const noexcept {
        return ValidLeanSettings(Solver()) && (input.manual || !acceleration.empty()) &&
               std::abs(input.lateral) <= 30.F && std::abs(input.forward) <= 30.F &&
               input.weight >= 0.F && input.weight <= 1.F;
    }
};

Settings Read(const AeGraphNodeView* node) {
    Settings s;
    s.hips = Text(node, "hips", kRoles[0]);
    s.spine = Text(node, "spine", kRoles[1]);
    s.chest = Text(node, "chest", kRoles[2]);
    s.acceleration = Text(node, "acceleration_parameter", "Acceleration");
    s.weightParameter = Text(node, "weight_parameter");
    s.resetParameter = Text(node, "reset_parameter");
    s.input.manual = Number(node, "manual_preview", 0.F) >= .5F;
    s.input.lateral = Number(node, "preview_x", 0.F);
    s.input.forward = Number(node, "preview_z", 0.F);
    s.input.weight = Number(node, "weight", s.input.weight);
    auto& t = s.tuning;
    t.sideLimit = Number(node, "side_limit", t.sideLimit);
    t.forwardLimit = Number(node, "forward_limit", t.forwardLimit);
    t.brakeLimit = Number(node, "brake_limit", t.brakeLimit);
    t.deadZone = Number(node, "dead_zone", t.deadZone);
    t.strength = Number(node, "strength", t.strength);
    t.turnGain = Number(node, "turn_gain", t.turnGain);
    t.accelerationGain = Number(node, "accel_gain", t.accelerationGain);
    t.brakeGain = Number(node, "brake_gain", t.brakeGain);
    t.response = Number(node, "response", t.response);
    t.recovery = Number(node, "recovery", t.recovery);
    t.spineShare = Number(node, "spine_share", t.spineShare);
    return s;
}

std::uint32_t Validate(void*, const AeGraphNodeView* node, char* out, std::uint32_t capacity) {
    try {
        if (Read(node).Valid()) return 0;
        return Copy("Choose distinct hips, spine and chest. Check limits and the acceleration parameter.", out, capacity);
    } catch (...) { return Copy("Could not read Procedural Lean settings.", out, capacity); }
}

struct Instance {
    Settings settings;
    LeanState state;
    std::atomic<LeanStatus> status{LeanStatus::Neutral};
    explicit Instance(Settings s) : settings(std::move(s)) {}
};
void* Create(void*, const AeGraphNodeView* node) {
    try {
        auto s = Read(node);
        return s.Valid() ? new Instance(std::move(s)) : nullptr;
    } catch (...) { return nullptr; }
}
void* Clone(void*, void* raw) {
    // A copied graph may belong to another actor. Start without the old impulse.
    try { return new Instance(static_cast<Instance*>(raw)->settings); }
    catch (...) { return nullptr; }
}
void Destroy(void*, void* raw) { delete static_cast<Instance*>(raw); }
std::int32_t Step(void*, void*, const AeGraphStepContext*, const AeGraphStep*, AeGraphPlayback*) { return 0; }

bool ReadInput(const Settings& s, const AeGraphStepContext* context, LeanInput& in) noexcept {
    if (in.manual) return true; // explicit authoring override, including paused preview
    const auto* graph = ae::Plugin::Graph();
    const auto unit = [&](const std::string& key, float& value) {
        double v{};
        if (graph->parameterNumber(context, key.c_str(), &v) != AE_OK || !(v >= 0. && v <= 1.)) return false;
        value = static_cast<float>(v);
        return true;
    };
    if (!s.weightParameter.empty()) {
        float w{};
        if (!unit(s.weightParameter, w)) return false;
        in.weight *= w;
    }
    if (in.weight == 0.F) return true;
    if (!s.resetParameter.empty()) {
        float reset{};
        if (!unit(s.resetParameter, reset)) return false;
        in.reset = reset >= .5F;
        if (in.reset) return true;
    }
    float a[3]{};
    if (graph->parameterVector(context, s.acceleration.c_str(), a) != AE_OK || !std::isfinite(a[1])) return false;
    in.lateral = a[0];
    in.forward = a[2];
    return true;
}

AeResult Modify(void*, void* raw, const AeGraphStepContext* context, float dt, AeGraphPose* pose) {
    auto& instance = *static_cast<Instance*>(raw);
    const auto& s = instance.settings;
    auto in = s.input;
    const auto result = pose && ReadInput(s, context, in)
        ? ApplyProceduralLean(*pose, s.Solver(), in, instance.state, dt) : LeanStatus::InvalidInput;
    instance.status.store(result);
    if (result == LeanStatus::InvalidInput || result == LeanStatus::InvalidRig) {
        instance.state = {};
        return AE_ERR_INVALID_ARGUMENT;
    }
    return AE_OK;
}

std::uint32_t Explain(void*, void* raw, char* out, std::uint32_t capacity) {
    const char* message = "Neutral acceleration.";
    switch (static_cast<Instance*>(raw)->status.load()) {
    case LeanStatus::InvalidRig: message = "Bypassed. Map an upright hips > spine > chest chain with positive uniform scales."; break;
    case LeanStatus::InvalidInput: message = "Bypassed. Check rig-space Vector3 acceleration, scalar bindings and time step."; break;
    case LeanStatus::Reset: message = "History cleared by reset or a long frame."; break;
    case LeanStatus::Disabled: message = "Zero weight or strength. Input pose preserved."; break;
    case LeanStatus::Preview: message = "Manual Preview overrides runtime input. Turn it off before Play."; break;
    case LeanStatus::Applied: message = "Applying measured acceleration to spine and chest."; break;
    case LeanStatus::Neutral: break;
    }
    return Copy(message, out, capacity);
}

std::uint32_t Describe(void*, const AeGraphNodeView*, char* out, std::uint32_t capacity) {
    return Copy(
        "bool\tmanual_preview\tManual Preview\tOverride live input with fixed values, even without a clip. Turn off before Play.\t\t\t\t0\t\n"
        "number\tpreview_x\tPreview X\tLateral acceleration in rig space (m/s²)\t-30\t30\t0.1\t0\t\n"
        "number\tpreview_z\tPreview Z\tPositive for forward acceleration, negative for braking (m/s²)\t-30\t30\t0.1\t0\t\n"
        "text\tacceleration_parameter\tAcceleration parameter\tMeasured rig-space Vector3 in m/s². Y is ignored.\t\t\t\t\tAcceleration\n"
        "bone\thips\tHips reference\tAncestor for validation only. This joint is never written.\t\t\t\t\tAE_Hips_CE\n"
        "bone\tspine\tSpine\tLower torso joint below the hips in the hierarchy\t\t\t\t\tAE_Spine1_CE\n"
        "bone\tchest\tChest\tUpper torso joint below Spine in the hierarchy\t\t\t\t\tAE_Spine5_CE\n"
        "number\tspine_share\tSpine share\tFraction on the spine. The chest receives the remainder.\t0\t1\t0.01\t0.4\t\n"
        "number\tstrength\tStrength\tOverall gain before angular limits\t0\t2\t0.01\t0.6\t\n"
        "number\tturn_gain\tTurn gain\tScale sideways lean without changing pitch\t0\t2\t0.01\t1\t\n"
        "number\taccel_gain\tAcceleration gain\tScale forward pitch without changing braking\t0\t2\t0.01\t1\t\n"
        "number\tbrake_gain\tBrake gain\tScale braking pitch without changing turn or forward pitch\t0\t2\t0.01\t1\t\n"
        "number\tside_limit\tTurn limit\tMaximum lateral tilt in degrees\t0\t35\t0.5\t14\t\n"
        "number\tforward_limit\tForward limit\tMaximum positive pitch in degrees\t0\t35\t0.5\t10\t\n"
        "number\tbrake_limit\tBrake limit\tMaximum negative pitch in degrees\t0\t35\t0.5\t8\t\n"
        "number\tdead_zone\tDead zone\tIgnore small per-axis accelerations in m/s²\t0\t5\t0.05\t0.15\t\n"
        "number\tresponse\tResponse\tTime constant in seconds while accelerating. Zero is immediate.\t0\t2\t0.01\t0.1\t\n"
        "number\trecovery\tRecovery\tTime constant in seconds when returning to neutral\t0\t2\t0.01\t0.16\t\n"
        "number\tweight\tWeight\tZero clears history and passes the original pose through\t0\t1\t0.01\t1\t\n"
        "text\tweight_parameter\tWeight parameter\tOptional multiplier in [0,1] for Parameter mode\t\t\t\t\t\n"
        "text\treset_parameter\tReset parameter\tOptional Boolean to bypass and clear history during teleports or unsupported movement\t\t\t\t\t\n",
        out, capacity);
}

void Setup(void*, const AeGraphSetupRig* rig, std::uint32_t action, AeGraphSetupOutput* out) {
    if (!out) return;
    *out = {};
    if (!rig || !rig->bones || action != AE_GRAPH_SETUP_STANCE) return;
    int previous = -1;
    for (std::size_t i = 0; i < kRoles.size(); ++i) {
        const int bone = LegNode::Match(*rig, kRoles[i]);
        int ancestor = bone;
        while (ancestor > previous) {
            const int parent = rig->bones[ancestor].parent;
            if (parent >= ancestor) break;
            ancestor = parent;
        }
        if (bone <= previous || ancestor != previous) {
            Copy("Check the mapping for hips, lower spine and chest.", out->message, sizeof(out->message));
            return;
        }
        Copy(kKeys[i], out->fields[i].key, sizeof(out->fields[i].key));
        out->fields[i].bone = static_cast<std::uint32_t>(bone);
        out->fields[i].isBone = 1;
        previous = bone;
    }
    out->count = static_cast<std::uint32_t>(kRoles.size());
    Copy("Mapped hips reference, spine and chest. Check both directions in Manual Preview.", out->message, sizeof(out->message));
}
} // namespace

AeGraphNodeType MakeProceduralLeanNode() noexcept {
    AeGraphNodeType type{};
    type.structSize = sizeof(type);
    type.typeName = "posewarping.lean";
    type.displayName = "Procedural Lean";
    type.category = "Pose Warping";
    type.editorIcon = AE_GRAPH_ICON_TURN;
    // The current v6 Host understands the rest-pose flag. Older Hosts can
    // still evaluate Lean with an upstream pose and no reserved flags set.
    if (ae::Plugin::Graph()->header.version >= AE_GRAPH_JOINT_GUIDES_VERSION)
        type.flags = AE_GRAPH_NODE_ACCEPTS_REST_POSE;
    type.validate = Validate;
    type.create = Create;
    type.clone = Clone;
    type.destroy = Destroy;
    type.step = Step;
    type.modifyPose = Modify;
    type.describe = Describe;
    type.explain = Explain;
    type.quickSetupActions = AE_GRAPH_SETUP_STANCE;
    type.quickSetup = Setup;
    return type;
}
} // namespace AE::PoseWarping
