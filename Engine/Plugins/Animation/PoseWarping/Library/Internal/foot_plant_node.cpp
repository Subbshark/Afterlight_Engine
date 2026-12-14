// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "foot_plant_node.h"
#include "foot_plant_solver.h"
#include "leg_node.h"

#include <cmath>
#include <utility>

namespace AE::PoseWarping {
namespace {
using namespace LegNode;
constexpr std::array kOffsets{"sole_l_x","sole_l_y","sole_l_z","sole_r_x","sole_r_y","sole_r_z"};

struct Settings {
    std::array<std::string, 6> names;
    std::string weightParameter;
    float weight = 1.F;
    bool logBypass = false;
    FootPlantSettings solver;

    // Derive views only at use time. A cloned instance owns its strings.
    FootPlantSettings Solver() const noexcept {
        auto result = solver;
        for (std::size_t i = 0; i < names.size(); ++i) result.legs[i/3][i%3] = names[i];
        return result;
    }
    bool Valid() const noexcept {
        return weight >= 0.F && weight <= 1.F && ValidFootPlantSettings(Solver());
    }
};

Settings Read(const AeGraphNodeView* node) {
    Settings s;
    for (std::size_t i = 0; i < s.names.size(); ++i) {
        s.names[i] = Text(node, kKeys[i], kHumanoid[i]);
        s.solver.sole[i/3][i%3] = Number(node, kOffsets[i], 0.F);
    }
    s.weightParameter = Text(node, "weight_parameter");
    s.logBypass = Number(node, "log_bypass", 0.F) > .5F;
    s.weight = Number(node, "weight", s.weight);
    s.solver.blendIn = Number(node, "blend_in", s.solver.blendIn);
    s.solver.release = Number(node, "release", s.solver.release);
    s.solver.maxCorrection = Number(node, "max_correction", s.solver.maxCorrection);
    s.solver.tolerance = Number(node, "tolerance", s.solver.tolerance);
    s.solver.terrain.enabled = Number(node, "terrain", 0.F) > .5F;
    s.solver.pivotLock = Number(node, "pivot_lock", 0.F) > .5F;
    auto& terrain = s.solver.terrain;
    terrain.halfLength = Number(node, "foot_half_length", terrain.halfLength);
    terrain.halfWidth = Number(node, "foot_half_width", terrain.halfWidth);
    terrain.maxRise = Number(node, "terrain_rise", terrain.maxRise);
    terrain.maxDrop = Number(node, "terrain_drop", terrain.maxDrop);
    terrain.maxSlopeDegrees = Number(node, "terrain_slope", terrain.maxSlopeDegrees);
    terrain.surfaceTolerance = Number(node, "terrain_tolerance", terrain.surfaceTolerance);
    return s;
}
std::uint32_t Validate(void*, const AeGraphNodeView* node, char* out, std::uint32_t size) {
    try {
        if (Read(node).Valid()) return 0;
    } catch (...) {}
    return Copy("Choose six distinct leg bones and check sole offsets and blend limits.", out, size);
}

struct Instance {
    Settings settings;
    FootPlantState state{};
    FootPlantStatus status = FootPlantStatus::Unavailable;
    unsigned reported = 0;
};

void* Create(void*, const AeGraphNodeView* node) {
    try { return new Instance{Read(node)}; } catch (...) { return nullptr; }
}
void* Clone(void*, void* raw) {
    // A copied graph can belong to a different world even when entity indices match.
    try { return new Instance{static_cast<Instance*>(raw)->settings}; } catch (...) { return nullptr; }
}
void Destroy(void*, void* raw) { delete static_cast<Instance*>(raw); }
std::int32_t Step(void*, void*, const AeGraphStepContext*, const AeGraphStep*, AeGraphPlayback*) { return 0; }

std::uint32_t Explain(void*, void* raw, char* out, std::uint32_t size);

AeResult Modify(void*, void* raw, const AeGraphStepContext* context, float, AeGraphPose* pose) {
    auto& instance = *static_cast<Instance*>(raw);
    const auto* graph = ae::Plugin::Graph();
    const auto& s = instance.settings;
    double weight = s.weight;
    if (!pose || graph->header.version < AE_GRAPH_FOOT_CONTACT_VERSION) {
        instance.state = {};
        instance.status = FootPlantStatus::Unavailable;
    } else if (s.solver.terrain.enabled && graph->header.version < AE_GRAPH_TERRAIN_CONTACT_VERSION) {
        instance.state = {};
        instance.status = FootPlantStatus::Unavailable;
    } else if ((!s.weightParameter.empty() &&
                graph->parameterNumber(context, s.weightParameter.c_str(), &weight) != AE_OK) ||
               !(weight >= 0 && weight <= 1)) {
        instance.state = {};
        instance.status = FootPlantStatus::Disabled;
    } else {
        instance.status = ApplyFootPlant(*pose, s.Solver(), instance.state, static_cast<float>(weight));
    }
    // Optional diagnostics use the public Host log once per reason per instance.
    // This also works in Level Play where the graph Inspector may be closed.
    if (s.logBypass && (instance.status == FootPlantStatus::Unavailable ||
                        instance.status == FootPlantStatus::MissingTiming ||
                        instance.status == FootPlantStatus::InvalidRig ||
                        instance.status == FootPlantStatus::Limited ||
                        (s.solver.terrain.enabled && instance.status == FootPlantStatus::Applied))) {
        const unsigned bit = 1U << static_cast<unsigned>(instance.status);
        if (!(instance.reported & bit)) {
            instance.reported |= bit;
            char message[256]{};
            Explain(nullptr, raw, message, sizeof(message));
            try { ae::Plugin::Log(AE_LOG_INFO, "PoseWarping", message); } catch (...) {}
        }
    }
    return instance.status == FootPlantStatus::InvalidRig ? AE_ERR_INVALID_ARGUMENT : AE_OK;
}
std::uint32_t Explain(void*, void* raw, char* out, std::uint32_t size) {
    const auto& instance = *static_cast<Instance*>(raw);
    switch (instance.status) {
    case FootPlantStatus::Unavailable:
        if (instance.settings.solver.terrain.enabled)
            return Copy("Terrain Foot IK needs Graph v5, a grounded controller in Physics Play, and a direct Output connection.", out, size);
        return Copy("Foot Plant bypassed. Connect directly to Output. Use Graph v4, Physics Play, a grounded controller and a static level box.", out, size);
    case FootPlantStatus::MissingTiming:
        return Copy("Foot Plant bypassed. Supply alternating FootPlant_L/R and FootRelease_L/R markers on both feet.", out, size);
    case FootPlantStatus::InvalidRig:
        return Copy("Foot Plant bypassed. Check Map Stance, direct leg chains, offsets and positive uniform scales.", out, size);
    case FootPlantStatus::Limited:
        return Copy("Foot Plant limited by reach, turn or support. Check sole offsets and step length.", out, size);
    case FootPlantStatus::Applied:
        return Copy(instance.settings.solver.terrain.enabled ? "Terrain Foot IK holding a sampled world contact."
            : "Foot Plant holding a world contact.", out, size);
    case FootPlantStatus::Releasing:
        return Copy("Foot Plant releasing into the animated swing.", out, size);
    case FootPlantStatus::Swing:
        return Copy("Foot Plant waiting for contact.", out, size);
    default: return Copy("Foot Plant disabled. Check weight and its parameter binding.", out, size);
    }
}
std::uint32_t Describe(void*, const AeGraphNodeView*, char* out, std::uint32_t size) {
    return Copy(
        "bone\tthigh_left\tLeft thigh\tFirst bone of the left leg\t\t\t\t\tAE_Thigh_LE\n"
        "bone\tshin_left\tLeft shin\tDirect child of the left thigh\t\t\t\t\tAE_Shin_LE\n"
        "bone\tfoot_left\tLeft foot\tDirect child of the left shin; its animated facing is preserved\t\t\t\t\tAE_Foot_LE\n"
        "bone\tthigh_right\tRight thigh\tFirst bone of the right leg\t\t\t\t\tAE_Thigh_RE\n"
        "bone\tshin_right\tRight shin\tDirect child of the right thigh\t\t\t\t\tAE_Shin_RE\n"
        "bone\tfoot_right\tRight foot\tDirect child of the right shin; its animated facing is preserved\t\t\t\t\tAE_Foot_RE\n"
        "number\tweight\tWeight\tWorld lock strength in Physics Play on a grounded character\t0\t1\t0.01\t1\t\n"
        "text\tweight_parameter\tWeight parameter\tOptional float override for live blending without restarting playback\t\t\t\t\t\n"
        "number\tblend_in\tPlant (s)\tBlend in at FootPlant_L or FootPlant_R\t0.005\t0.25\t0.005\t0.045\t\n"
        "number\trelease\tRelease (s)\tFade out at FootRelease_L or FootRelease_R\t0.02\t0.25\t0.005\t0.09\t\n"
        "number\tmax_correction\tReach fraction\tStandard drift limit. In Pivot mode, allowable error beyond anatomical reach.\t0.01\t0.3\t0.01\t0.12\t\n"
        "number\ttolerance\tFloor tolerance (m)\tWorld height allowance when taking a contact\t0.001\t0.1\t0.001\t0.025\t\n"
        "bool\tpivot_lock\tPivot Foot Lock\tFlat-ground turn contacts hold through yaw and use actual leg reach. Terrain mode uses its own solver.\t\t\t\t0\t\n"
        "bool\tterrain\tTerrain Foot IK\tProbe independent static supports. Turn off for legacy flat-ground locking\t\t\t\t0\t\n"
        "number\tfoot_half_length\tHalf sole length (m)\tFrom calibrated sole centre to heel/toe probe along foot local Z\t0.02\t0.3\t0.005\t0.09\t\n"
        "number\tfoot_half_width\tHalf sole width (m)\tFrom sole centre to outer probe along foot local X\t0.015\t0.15\t0.005\t0.035\t\n"
        "number\tterrain_rise\tMax rise (m)\tLimits static contact above the authored sole; scaled by rig\t0.01\t0.35\t0.005\t0.13\t\n"
        "number\tterrain_drop\tMax drop (m)\tLimits static contact below the authored sole; scaled by rig\t0.01\t0.35\t0.005\t0.10\t\n"
        "number\tterrain_slope\tMax slope (deg)\tReject steeper support rather than tipping the ankle\t5\t55\t1\t32\t\n"
        "number\tterrain_tolerance\tSole plane tolerance (m)\tReject sharp edges or holes instead of averaging across them\t0.001\t0.05\t0.001\t0.018\t\n"
        "bool\tlog_bypass\tLog bypass\tReport bypass reasons and the first successful terrain contact in the Host log\t\t\t\t0\t\n"
        "bool\tguide_right\tEdit right sole\tSwitch the calibration gizmo from left to right in Preview\t\t\t\t0\t\n"
        "number\tsole_l_x\tLeft sole X\tFoot-local metres\t-0.5\t0.5\t0.001\t0\t\n"
        "number\tsole_l_y\tLeft sole Y\tFoot-local metres\t-0.5\t0.5\t0.001\t0\t\n"
        "number\tsole_l_z\tLeft sole Z\tFoot-local metres\t-0.5\t0.5\t0.001\t0\t\n"
        "number\tsole_r_x\tRight sole X\tFoot-local metres\t-0.5\t0.5\t0.001\t0\t\n"
        "number\tsole_r_y\tRight sole Y\tFoot-local metres\t-0.5\t0.5\t0.001\t0\t\n"
        "number\tsole_r_z\tRight sole Z\tFoot-local metres\t-0.5\t0.5\t0.001\t0\t\n", out, size);
}

std::int32_t Guide(void*, const AeGraphNodeView* node, AeGraphTargetGuide* out) {
    if (!out) return 0;
    try {
        const auto s = Read(node);
        const int side = Number(node, "guide_right", 0.F) > .5F ? 1 : 0;
        const auto& foot = s.names[side*3+2];
        if (!s.Valid() || foot.size() >= sizeof(out->frameBone)) return 0;
        *out = {};
        Copy(side ? "Right sole" : "Left sole", out->label, sizeof(out->label));
        Copy(foot.c_str(), out->frameBone, sizeof(out->frameBone));
        for (int i = 0; i < 3; ++i) {
            Copy(kOffsets[side*3+i], out->offsetKeys[i], sizeof(out->offsetKeys[i]));
            Copy(s.names[side*3+i].c_str(), out->measureBones[i], sizeof(out->measureBones[i]));
            out->offset[i] = s.solver.sole[side][i];
        }
        out->sphereRadius = .018F;
        return 1;
    } catch (...) { return 0; }
}
void Lines(void*, const AeGraphNodeView*, AeGraphGuideLines* out) {
    *out = {};
    out->count = 3;
    for (unsigned i = 0; i < 3; ++i) {
        auto& line = out->lines[i];
        line.from = line.measureFrom = i;
        line.to = line.measureTo = i + 1;
        line.flags = AE_GRAPH_GUIDE_DOT_TO;
    }
}
} // namespace

AeGraphNodeType MakeFootPlantNode() noexcept {
    AeGraphNodeType type{};
    type.structSize = sizeof(type);
    type.typeName = "posewarping.footplant";
    type.displayName = "Foot Plant";
    type.category = "Pose Warping";
    type.editorIcon = AE_GRAPH_ICON_TWO_BONE_IK;
    type.flags = ae::Plugin::Graph()->header.version >= AE_GRAPH_FOOT_CONTACT_VERSION
        ? AE_GRAPH_NODE_FOOT_CONTACT : AE_GRAPH_NODE_HIDE_FROM_PALETTE;
    if (ae::Plugin::Graph()->header.version >= AE_GRAPH_TERRAIN_CONTACT_VERSION)
        type.flags |= AE_GRAPH_NODE_TERRAIN_CONTACT;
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
    type.targetGuide = Guide;
    type.targetGuideLines = Lines;
    return type;
}

} // namespace AE::PoseWarping
