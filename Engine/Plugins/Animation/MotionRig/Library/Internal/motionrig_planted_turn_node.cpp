// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_nodes.h"

#include "motionrig.h"
#include "quick_setup_solver.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <utility>

namespace AE::MotionRig::Nodes {
namespace {
struct TurnInstance {
    PlantedTurnSettings settings;
    PlantedTurnState state;
    std::atomic<SolveStatus> status{SolveStatus::Disabled};
    explicit TurnInstance(PlantedTurnSettings value) : settings(std::move(value)) {}
    TurnInstance(const TurnInstance &from)
        : settings(from.settings), state(from.state), status(from.status.load()) {}
};
PlantedTurnSettings ReadTurnSettings(const AeGraphNodeView *node) {
    PlantedTurnSettings s;
    s.pelvis = Text(node, "pelvis", "hips");
    s.target = Text(node, "target_bone", "LookAt_Target");
    s.stabilize = Text(node, "stabilize", "");
    s.thigh[0] = Text(node, "thigh_l", "upperleg_l");
    s.shin[0] = Text(node, "shin_l", "lowerleg_l");
    s.foot[0] = Text(node, "foot_l", "foot_l");
    s.thigh[1] = Text(node, "thigh_r", "upperleg_r");
    s.shin[1] = Text(node, "shin_r", "lowerleg_r");
    s.foot[1] = Text(node, "foot_r", "foot_r");
    s.up[0] = Number(node, "up_x", 0);
    s.up[1] = Number(node, "up_y", 1);
    s.up[2] = Number(node, "up_z", 0);
    s.forward[0] = Number(node, "forward_x", 0);
    s.forward[1] = Number(node, "forward_y", 0);
    s.forward[2] = Number(node, "forward_z", 1);
    s.startDegrees = Number(node, "start_degrees", 70);
    s.maxDegrees = Number(node, "max_degrees", 30);
    s.speedDegrees = Number(node, "speed_degrees", 90);
    s.step = Number(node, "step", 0) >= 0.5F;
    s.stepTrigger = Number(node, "step_trigger", 18);
    s.stepHeight = Number(node, "step_height", 0.055);
    s.stepDuration = Number(node, "step_duration", 0.30);
    s.weight = Number(node, "weight", 1);
    return s;
}
const char *InvalidTurnSettings(const PlantedTurnSettings &s) {
    const std::string *names[]{&s.pelvis, &s.target, &s.thigh[0], &s.shin[0], &s.foot[0],
                               &s.thigh[1], &s.shin[1], &s.foot[1]};
    for (std::size_t i = 0; i < std::size(names); ++i) {
        if (names[i]->empty())
            return "Choose the pelvis, both direct leg chains and a separate target bone.";
        for (std::size_t j = 0; j < i; ++j)
            if (*names[i] == *names[j])
                return "Choose distinct bones for the planted turn.";
    }
    AeGraphPose empty{};
    empty.structSize = sizeof(empty);
    PlantedTurnState unused;
    if (ApplyPlantedTurn(empty, s, unused, 0.0F) == SolveStatus::InvalidSettings)
        return "Check the forward/up axes, weight and turn limits.";
    return nullptr;
}
uint32_t ValidateTurn(void *, const AeGraphNodeView *node, char *out, uint32_t capacity) {
    try {
        if (const char *error = InvalidTurnSettings(ReadTurnSettings(node)))
            return Copy(error, out, capacity);
        return 0;
    } catch (...) {
        return Copy("Planted Turn settings could not be read.", out, capacity);
    }
}
void *CreateTurn(void *, const AeGraphNodeView *node) {
    try {
        auto settings = ReadTurnSettings(node);
        return InvalidTurnSettings(settings) ? nullptr : new TurnInstance(std::move(settings));
    } catch (...) {
        return nullptr;
    }
}
void *CloneTurn(void *, void *raw) {
    try {
        return new TurnInstance(*static_cast<TurnInstance *>(raw));
    } catch (...) {
        return nullptr;
    }
}
void DestroyTurn(void *, void *raw) { delete static_cast<TurnInstance *>(raw); }
AeResult ModifyTurn(void *, void *raw, const AeGraphStepContext *, float dt, AeGraphPose *pose) {
    auto &instance = *static_cast<TurnInstance *>(raw);
    const auto status = pose ? ApplyPlantedTurn(*pose, instance.settings, instance.state, dt)
                             : SolveStatus::InvalidSettings;
    instance.status.store(status);
    return status == SolveStatus::Applied || status == SolveStatus::Clamped || status == SolveStatus::Disabled
        ? AE_OK : AE_ERR_INVALID_ARGUMENT;
}
uint32_t ExplainTurn(void *, void *raw, char *out, uint32_t capacity) {
    switch (static_cast<TurnInstance *>(raw)->status.load()) {
    case SolveStatus::Applied:
        return Copy(static_cast<TurnInstance *>(raw)->settings.step
            ? "Stationary turn step evaluated; the supporting ankle stays planted."
            : "Pelvis turn evaluated; input ankle transforms preserved.", out, capacity);
    case SolveStatus::Clamped: return Copy("Turn limited by stance, leg reach or moving input feet.", out, capacity);
    case SolveStatus::InvalidSkeleton:
        return Copy("Use two distinct thigh-to-shin-to-ankle chains and a target outside the pelvis subtree.", out, capacity);
    default:
        return Copy(DescribeStatus(static_cast<TurnInstance *>(raw)->status.load()), out, capacity);
    }
}
uint32_t DescribeTurn(void *, const AeGraphNodeView *, char *out, uint32_t capacity) {
    return Copy(
        "bone\tpelvis\tPelvis\tJoint above both leg chains; may be the skeleton root\t\t\t\t\thips\n"
        "bone\ttarget_bone\tLook target\tShare the Look At control bone; keep it outside the pelvis subtree\t\t\t\t\tLookAt_Target\n"
        "bone\tstabilize\tPreserve look bone\tOptional head orientation from a preceding Look At\t\t\t\t\t\n"
        "bone\tthigh_l\tLeft thigh\tFirst joint of the left leg chain\t\t\t\t\tupperleg_l\n"
        "bone\tshin_l\tLeft shin\tDirect child of left thigh\t\t\t\t\tlowerleg_l\n"
        "bone\tfoot_l\tLeft ankle\tDirect child of left shin; its input frame stays planted\t\t\t\t\tfoot_l\n"
        "bone\tthigh_r\tRight thigh\tFirst joint of the right leg chain\t\t\t\t\tupperleg_r\n"
        "bone\tshin_r\tRight shin\tDirect child of right thigh\t\t\t\t\tlowerleg_r\n"
        "bone\tfoot_r\tRight ankle\tDirect child of right shin; its input frame stays planted\t\t\t\t\tfoot_r\n"
        "number\tup_x\tUp X\tSkeleton-space vertical axis\t-1\t1\t0.01\t0\t\n"
        "number\tup_y\tUp Y\tSkeleton-space vertical axis\t-1\t1\t0.01\t1\t\n"
        "number\tup_z\tUp Z\tSkeleton-space vertical axis\t-1\t1\t0.01\t0\t\n"
        "number\tforward_x\tForward X\tPelvis-local forward axis\t-1\t1\t0.01\t0\t\n"
        "number\tforward_y\tForward Y\tPelvis-local forward axis\t-1\t1\t0.01\t0\t\n"
        "number\tforward_z\tForward Z\tPelvis-local forward axis\t-1\t1\t0.01\t1\t\n"
        "number\tstart_degrees\tStart yaw\tYaw before the pelvis starts sharing the turn\t0\t149\t1\t70\t\n"
        "number\tmax_degrees\tMaximum pelvis yaw\tContribution before leg reach reduces it\t0\t45\t1\t30\t\n"
        "number\tspeed_degrees\tTurn speed\tMaximum pelvis yaw change in degrees per second\t1\t360\t1\t90\t\n"
        "bool\tstep\tStep to Turn\tLevel stationary stance only; lift and replant one foot at a time\t0\t1\t1\t0\t\n"
        "number\tstep_trigger\tStep threshold\tDegrees between the planted foot and requested stance\t4\t30\t1\t18\t\n"
        "number\tstep_height\tStep lift\tMetres above the input ankle plane; no terrain query\t0.005\t0.15\t0.005\t0.055\t\n"
        "number\tstep_duration\tStep duration\tSeconds for one foot to swing and replant\t0.15\t1\t0.05\t0.3\t\n"
        "number\tweight\tWeight\tScale the pelvis contribution without blending away the ankle plants\t0\t1\t0.01\t1\t\n",
        out, capacity);
}

void SetupStance(void*, const AeGraphSetupRig* rig, uint32_t action, AeGraphSetupOutput* out) {
    if (rig && out) QuickSetup(*rig,QuickSetupKind::Stance,action,*out);
}
} // namespace

AeGraphNodeType MakePlantedTurnNode() {
    AeGraphNodeType turn{};
    turn.structSize = sizeof(turn);
    turn.category = "MotionRig";
    turn.editorIcon = AE_GRAPH_ICON_TURN;
    turn.typeName = "motionrig.planted_turn";
    turn.validate = ValidateTurn;
    turn.create = CreateTurn;
    turn.clone = CloneTurn;
    turn.destroy = DestroyTurn;
    turn.step = Step;
    turn.explain = ExplainTurn;
    turn.describe = DescribeTurn;
    turn.modifyPose = ModifyTurn;
    turn.flags |= AE_GRAPH_NODE_ACCEPTS_REST_POSE;
    turn.quickSetupActions = AE_GRAPH_SETUP_STANCE;
    turn.quickSetup = SetupStance;
    return turn;
}
} // namespace AE::MotionRig::Nodes
