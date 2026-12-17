// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_nodes.h"

#include "motionrig.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <utility>

namespace AE::MotionRig::Nodes {
namespace {
struct EyeInstance {
    EyeFocusSettings settings;
    EyeFocusState state;
    std::atomic<SolveStatus> status{SolveStatus::Disabled};
    explicit EyeInstance(EyeFocusSettings value) : settings(std::move(value)) {}
    EyeInstance(const EyeInstance &from)
        : settings(from.settings), state(from.state), status(from.status.load()) {}
};
EyeFocusSettings ReadEyeSettings(const AeGraphNodeView *node) {
    EyeFocusSettings s;
    s.head = Text(node, "head", "head");
    s.target = Text(node, "target_bone", "LookAt_Target");
    s.eye[0] = Text(node, "eye_l", "eye_l");
    s.eye[1] = Text(node, "eye_r", "eye_r");
    const char *const keys[4][3]{{"forward_x", "forward_y", "forward_z"}, {"up_x", "up_y", "up_z"},
                                {"left_x", "left_y", "left_z"}, {"right_x", "right_y", "right_z"}};
    float *const axes[]{s.forward, s.up, s.optical[0], s.optical[1]};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 3; ++j)
            axes[i][j] = Number(node, keys[i][j], axes[i][j]);
    s.yawDegrees = Number(node, "yaw_degrees", s.yawDegrees);
    s.pitchDegrees = Number(node, "pitch_degrees", s.pitchDegrees);
    s.convergenceDegrees = Number(node, "convergence_degrees", s.convergenceDegrees);
    s.response = Number(node, "response", s.response);
    s.weight = Number(node, "weight", s.weight);
    return s;
}
bool ValidEyeSettings(const EyeFocusSettings &s) {
    if (s.head == s.eye[0] || s.head == s.eye[1] || s.target == s.head ||
        s.target == s.eye[0] || s.target == s.eye[1])
        return false;
    AeGraphPose empty{};
    empty.structSize = sizeof(empty);
    EyeFocusState unused;
    return ApplyEyeFocus(empty, s, unused, 0) != SolveStatus::InvalidSettings;
}
uint32_t ValidateEye(void *, const AeGraphNodeView *node, char *out, uint32_t capacity) {
    try {
        if (ValidEyeSettings(ReadEyeSettings(node)))
            return 0;
        return Copy("Choose distinct head, target and eye bones. Check the local axes, weight and gaze limits.", out, capacity);
    } catch (...) {
        return Copy("Eye Focus settings could not be read.", out, capacity);
    }
}
void *CreateEye(void *, const AeGraphNodeView *node) {
    try {
        auto settings = ReadEyeSettings(node);
        return ValidEyeSettings(settings) ? new EyeInstance(std::move(settings)) : nullptr;
    } catch (...) {
        return nullptr;
    }
}
void *CloneEye(void *, void *raw) {
    try {
        return new EyeInstance(*static_cast<EyeInstance *>(raw));
    } catch (...) {
        return nullptr;
    }
}
void DestroyEye(void *, void *raw) { delete static_cast<EyeInstance *>(raw); }
AeResult ModifyEye(void *, void *raw, const AeGraphStepContext *, float dt, AeGraphPose *pose) {
    auto &instance = *static_cast<EyeInstance *>(raw);
    const auto status = pose ? ApplyEyeFocus(*pose, instance.settings, instance.state, dt) : SolveStatus::InvalidSettings;
    instance.status.store(status);
    // Optional modifier: on rigs without the two weighted eye bones, keep upstream playback running.
    return status == SolveStatus::InvalidSettings ? AE_ERR_INVALID_ARGUMENT : AE_OK;
}
uint32_t ExplainEye(void *, void *raw, char *out, uint32_t capacity) {
    switch (static_cast<EyeInstance *>(raw)->status.load()) {
    case SolveStatus::Applied: return Copy("Both eyes track the shared target; head pose preserved.", out, capacity);
    case SolveStatus::Clamped: return Copy("Gaze is limited or returning to the input pose.", out, capacity);
    case SolveStatus::MissingBone: return Copy("Eye Focus needs two named eye bones, a head and a separate target; pose unchanged.", out, capacity);
    case SolveStatus::InvalidSkeleton: return Copy("Use independent eye bones under the head and a target outside it; pose unchanged.", out, capacity);
    default: return Copy(DescribeStatus(static_cast<EyeInstance *>(raw)->status.load()), out, capacity);
    }
}
uint32_t DescribeEye(void *, const AeGraphNodeView *, char *out, uint32_t capacity) {
    return Copy(
        "bone\thead\tHead\tHead frame after upstream body motion\t\t\t\t\thead\n"
        "bone\ttarget_bone\tLook target\tUse the same detached bone as Look At\t\t\t\t\tLookAt_Target\n"
        "bone\teye_l\tLeft eye\tAn independently weighted eye bone under the head\t\t\t\t\teye_l\n"
        "bone\teye_r\tRight eye\tAn independently weighted eye bone under the head\t\t\t\t\teye_r\n"
        "number\tforward_x\tHead forward X\tHead-local forward\t-1\t1\t0.01\t0\t\n"
        "number\tforward_y\tHead forward Y\tHead-local forward\t-1\t1\t0.01\t0\t\n"
        "number\tforward_z\tHead forward Z\tHead-local forward\t-1\t1\t0.01\t1\t\n"
        "number\tup_x\tHead up X\tHead-local up\t-1\t1\t0.01\t0\t\n"
        "number\tup_y\tHead up Y\tHead-local up\t-1\t1\t0.01\t1\t\n"
        "number\tup_z\tHead up Z\tHead-local up\t-1\t1\t0.01\t0\t\n"
        "number\tleft_x\tLeft optical X\tLeft eye-local optical axis\t-1\t1\t0.01\t0\t\n"
        "number\tleft_y\tLeft optical Y\tLeft eye-local optical axis\t-1\t1\t0.01\t0\t\n"
        "number\tleft_z\tLeft optical Z\tLeft eye-local optical axis\t-1\t1\t0.01\t1\t\n"
        "number\tright_x\tRight optical X\tRight eye-local optical axis\t-1\t1\t0.01\t0\t\n"
        "number\tright_y\tRight optical Y\tRight eye-local optical axis\t-1\t1\t0.01\t0\t\n"
        "number\tright_z\tRight optical Z\tRight eye-local optical axis\t-1\t1\t0.01\t1\t\n"
        "number\tyaw_degrees\tShared yaw limit\tDegrees from head forward\t0\t60\t1\t30\t\n"
        "number\tpitch_degrees\tShared pitch limit\tDegrees from head level\t0\t45\t1\t20\t\n"
        "number\tconvergence_degrees\tConvergence limit\tMaximum degrees from shared direction per eye; zero is parallel\t0\t15\t0.5\t6\t\n"
        "number\tresponse\tResponse\tEasing rate per second; zero snaps when playing\t0\t120\t1\t18\t\n"
        "number\tweight\tWeight\tBlend from the incoming eye pose\t0\t1\t0.01\t1\t\n",
        out, capacity);
}
} // namespace

AeGraphNodeType MakeEyeFocusNode() {
    AeGraphNodeType eye{};
    eye.structSize = sizeof(eye);
    eye.category = "MotionRig";
    eye.editorIcon = AE_GRAPH_ICON_EYE;
    eye.typeName = "motionrig.eye_focus";
    eye.validate = ValidateEye;
    eye.create = CreateEye;
    eye.clone = CloneEye;
    eye.destroy = DestroyEye;
    eye.step = Step;
    eye.explain = ExplainEye;
    eye.describe = DescribeEye;
    eye.modifyPose = ModifyEye;
    eye.flags |= AE_GRAPH_NODE_ACCEPTS_REST_POSE;
    return eye;
}
} // namespace AE::MotionRig::Nodes
