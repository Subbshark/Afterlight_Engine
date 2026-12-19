// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_nodes.h"

#include "ae_plugin.hpp"
#include "motionrig.h"
#include "quick_setup_solver.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace AE::MotionRig::Nodes {
namespace {
constexpr float kDefaultPolePoint[]{0.25F, 1.0F, -0.3F};
bool PositionalPole(void* mode, const AeGraphNodeView* node) {
    return mode != nullptr && Number(node, "pole_point", 0) >= 0.5F;
}
bool EditingPole(void* mode, const AeGraphNodeView* node) {
    return PositionalPole(mode, node) && Number(node, "edit_pole", 0) >= 0.5F;
}
ArmSettings Settings(void *mode, const AeGraphNodeView *node) {
    ArmSettings s;
    s.anchored = mode != nullptr;
    s.upper = Text(node, "upper", "upperarm_l");
    s.lower = Text(node, "lower", "lowerarm_l");
    s.hand = Text(node, "hand", "hand_l");
    s.anchor = Text(node, "anchor", "head");
    s.headAim = s.anchored && Number(node, "head_aim", 0) >= 0.5F;
    s.aimAxis[0] = Number(node, "aim_x", 0);
    s.aimAxis[1] = Number(node, "aim_y", 0);
    s.aimAxis[2] = Number(node, "aim_z", 1);
    s.aimDistance = Number(node, "aim_distance", 0.4F);
    s.shoulderAssist = s.anchored && Number(node, "shoulder_assist", 0) >= 0.5F;
    s.assistStart = Number(node, "assist_start", 0.82F);
    s.clavicleDegrees = Number(node, "clavicle_assist", 18);
    s.chestDegrees = Number(node, "chest_assist", 8);
    s.target[0] = Number(node, "target_x", 0.25F);
    s.target[1] = Number(node, "target_y", -0.25F);
    s.target[2] = Number(node, "target_z", 0.35F);
    s.pole[0] = Number(node, "pole_x", 0);
    s.pole[1] = Number(node, "pole_y", -1);
    s.pole[2] = Number(node, "pole_z", 0);
    s.poleAnchored = Number(node, "pole_anchor", 0) >= 0.5F;
    s.poleFrame = Text(node, "pole_frame", "");
    s.usePolePoint = PositionalPole(mode, node);
    s.polePoint[0] = Number(node, "pole_point_x", kDefaultPolePoint[0]);
    s.polePoint[1] = Number(node, "pole_point_y", kDefaultPolePoint[1]);
    s.polePoint[2] = Number(node, "pole_point_z", kDefaultPolePoint[2]);
    s.avoidBody = Number(node, "avoid_body", s.anchored ? 1.0F : 0.0F) >= 0.5F;
    s.autoBody = Number(node, "auto_body", s.anchored ? 1.0F : 0.0F) >= 0.5F;
    s.autoBodyScale = Number(node, "auto_body_scale", 1.0F);
    s.headHint = Text(node, "measure_head", "head");
    s.face = {Text(node, "face_bone", s.autoBody ? "" : "head"),
              {Number(node, "face_x", 0), Number(node, "face_y", 0), Number(node, "face_z", 0)},
              Number(node, "face_radius", 0.12F)};
    s.chest = {Text(node, "chest_bone", s.autoBody ? "" : "chest"),
               {Number(node, "chest_x", 0), Number(node, "chest_y", 0), Number(node, "chest_z", 0)},
               Number(node, "chest_radius", 0.16F)};
    s.forearmRadius = Number(node, "forearm_radius", 0.035F);
    s.weight = Number(node, "weight", 1);
    s.minimumBendDegrees = Number(node, "min_bend", 1);
    s.maximumBendDegrees = Number(node, "max_bend", 155);
    s.orientHand = Number(node, "orient_hand", 1) >= 0.5F;
    s.orientation[0] = Number(node, "rotation_x", 0);
    s.orientation[1] = Number(node, "rotation_y", 0);
    s.orientation[2] = Number(node, "rotation_z", 0);
    s.orientation[3] = Number(node, "rotation_w", 1);
    return s;
}
struct Instance {
    ArmSettings settings;
    std::string targetParameter, weightParameter;
    std::atomic<SolveStatus> status{SolveStatus::Disabled};
    std::atomic<unsigned> assistNotes{0};
    ElbowClearanceState clearanceState;
    Instance(void *mode, const AeGraphNodeView *node)
        : settings(Settings(mode, node)), targetParameter(Text(node, "target_parameter", "")),
          weightParameter(Text(node, "weight_parameter", "")) {}
    Instance(const Instance &from)
        : settings(from.settings), targetParameter(from.targetParameter), weightParameter(from.weightParameter),
          status(from.status.load()), assistNotes(from.assistNotes.load()), clearanceState(from.clearanceState) {}
};
uint32_t Validate(void *mode, const AeGraphNodeView *node, char *out, uint32_t capacity) {
    try {
        const auto s = Settings(mode, node);
        if (s.avoidBody && !s.autoBody && ((s.face.radius > 0 && s.face.bone.empty()) || (s.chest.radius > 0 && s.chest.bone.empty())))
            return Copy("Choose a bone for each active clearance sphere, or set its radius to zero.", out, capacity);
        if (s.hand.empty() || (s.anchored && s.anchor.empty()) ||
            (!s.shoulderAssist && (s.upper.empty() || s.lower.empty() ||
                                   s.upper == s.lower || s.upper == s.hand || s.lower == s.hand)))
            return Copy("Choose an arm chain and a separate anchor, or enable Shoulder Assist and choose a Hand.", out, capacity);
        if (s.headAim && !Text(node, "target_parameter", "").empty())
            return Copy("Head Aim and Target parameter cannot be used together.", out, capacity);
        if (s.headAim && (!std::isfinite(s.aimDistance) || s.aimDistance < 0 ||
                          !std::isfinite(std::hypot(s.aimAxis[0], s.aimAxis[1], s.aimAxis[2])) ||
                          std::hypot(s.aimAxis[0], s.aimAxis[1], s.aimAxis[2]) <= 1.0e-6F))
            return Copy("Head Aim needs a nonzero local forward axis and a nonnegative distance.", out, capacity);
        AeGraphPose empty{};
        empty.structSize = sizeof(empty);
        if (ApplyArm(empty, s) == SolveStatus::InvalidSettings || s.weight < 0 || s.weight > 1)
            return Copy("Check finite transforms, weight (0..1), elbow limits, and nonnegative clearance radii.", out, capacity);
        return 0;
    } catch (...) {
        return Copy("MotionRig settings could not be read.", out, capacity);
    }
}
void *Create(void *mode, const AeGraphNodeView *node) {
    try {
        if (Validate(mode, node, nullptr, 0))
            return nullptr;
        return new Instance(mode, node);
    } catch (...) {
        return nullptr;
    }
}
void *Clone(void *, void *raw) {
    try {
        return new Instance(*static_cast<Instance *>(raw));
    } catch (...) {
        return nullptr;
    }
}
void Destroy(void *, void *raw) { delete static_cast<Instance *>(raw); }
AeResult Modify(void *, void *raw, const AeGraphStepContext *context, float deltaSeconds, AeGraphPose *pose) {
    auto &instance = *static_cast<Instance *>(raw);
    // No settings copy here: strings would allocate on the animation worker. Overrides are restored after solving.
    auto &settings = instance.settings;
    const float savedTarget[]{settings.target[0], settings.target[1], settings.target[2]};
    const float savedWeight = settings.weight;
    bool valid = true;
    if (!instance.targetParameter.empty())
        valid =
            ae::Plugin::Graph()->parameterVector(context, instance.targetParameter.c_str(), settings.target) == AE_OK;
    if (!instance.weightParameter.empty()) {
        double value = 0;
        valid =
            valid && ae::Plugin::Graph()->parameterNumber(context, instance.weightParameter.c_str(), &value) == AE_OK;
        settings.weight = static_cast<float>(value);
    }
    ShoulderAssistReport report;
    const auto status = valid && pose ? ApplyArm(*pose, settings, &instance.clearanceState, deltaSeconds, &report)
                                      : SolveStatus::InvalidSettings;
    std::copy_n(savedTarget, 3, settings.target);
    settings.weight = savedWeight;
    instance.status.store(status);
    instance.assistNotes.store((report.clavicle ? 1U : 0U) | (report.chest ? 2U : 0U) |
                               (report.unavailable ? 4U : 0U) | (report.inferredArm ? 8U : 0U));
    return status == SolveStatus::Applied || status == SolveStatus::Clamped ||
                   status == SolveStatus::Disabled || status == SolveStatus::AimUnreachable ||
                   status == SolveStatus::ClearanceLimited
               ? AE_OK
               : AE_ERR_INVALID_ARGUMENT;
}
uint32_t Explain(void *, void *raw, char *out, uint32_t capacity) {
    const auto &instance = *static_cast<Instance *>(raw);
    const char *status = DescribeStatus(instance.status.load());
    const unsigned notes = instance.assistNotes.load();
    if (!notes) return Copy(status, out, capacity);
    try {
        std::string message{status};
        if (notes & 8U) message += " Arm chain detected from Hand.";
        if ((notes & 3U) == 3U) message += " Clavicle/upper chest assist active.";
        else if (notes & 2U) message += " Upper chest assist active.";
        else if (notes & 1U) message += " Clavicle assist active.";
        if (notes & 4U) message += " Some assist joints could not be mapped; no guessed joints moved.";
        return Copy(message.c_str(), out, capacity);
    } catch (...) { return Copy(status, out, capacity); }
}
uint32_t Describe(void *mode, const AeGraphNodeView *node, char *out, uint32_t capacity) {
    try {
        const bool anchor = mode != nullptr;
        std::string fields =
        "bone\tupper\tUpper arm\tExact upper arm bone name\t\t\t\t\tupperarm_l\n"
        "bone\tlower\tForearm\tDirect child of upper arm\t\t\t\t\tlowerarm_l\n"
        "bone\thand\tHand\tDirect child of forearm\t\t\t\t\thand_l\n"
        "bone\tanchor\tAnchor bone\tHand Anchor only: head or another bone outside the arm chain\t\t\t\t\thead\n"
        "bone\tmeasure_head\tHead ruler bone\tEditor distance guide only; does not change the IK anchor\t\t\t\t\thead\n"
        "bool\thead_aim\tHead Aim\tHand Anchor only: solve along the forward ray of the anchor bone\t0\t1\t1\t0\t\n"
        "number\taim_distance\tAim distance\tPreferred distance along the head ray in anchor-local meters\t0\t1000\t0.01\t0.4\t\n"
        "number\taim_x\tHead forward X\tLocal forward direction X\t-1\t1\t0.01\t0\t\n"
        "number\taim_y\tHead forward Y\tLocal forward direction Y\t-1\t1\t0.01\t0\t\n"
        "number\taim_z\tHead forward Z\tLocal forward direction Z\t-1\t1\t0.01\t1\t\n"
        "number\ttarget_x\tTarget X\tMeters; anchor-local offset or skeleton-space target\t-1000\t1000\t0.001\t0.25\t\n"
        "number\ttarget_y\tTarget Y\tMeters\t-1000\t1000\t0.001\t-0.25\t\n"
        "number\ttarget_z\tTarget Z\tMeters\t-1000\t1000\t0.001\t0.35\t\n"
        "number\tpole_x\tElbow direction X\tSkeleton-space or anchor-relative direction\t-1\t1\t0.01\t0\t\n"
        "number\tpole_y\tElbow direction Y\tSkeleton-space direction\t-1\t1\t0.01\t-1\t\n"
        "number\tpole_z\tElbow direction Z\tSkeleton-space or anchor-relative direction\t-1\t1\t0.01\t0\t\n"
        "bool\tpole_anchor\tElbow follows anchor\tHand Anchor only: use the anchor frame when no elbow frame is selected\t0\t1\t1\t0\t\n"
        "bone\tpole_frame\tElbow frame\tOptional torso bone; pole position/direction is local to this bone\t\t\t\t\t\n";
        if (anchor) {
            fields += "bool\tpole_point\tUse elbow pole point\tGuide the elbow toward a point instead of a direction\t0\t1\t1\t0\t\n";
            if (PositionalPole(mode, node)) {
                fields +=
                    "bool\tedit_pole\tEdit elbow pole gizmo\tSwitch the viewport handle from the wrist target to the elbow pole\t0\t1\t1\t0\t\n"
                    "number\tpole_point_x\tPole position X\tMeters in the elbow frame or skeleton space\t-1000\t1000\t0.005\t0.25\t\n"
                    "number\tpole_point_y\tPole position Y\tMeters in the elbow frame or skeleton space\t-1000\t1000\t0.005\t1\t\n"
                    "number\tpole_point_z\tPole position Z\tMeters in the elbow frame or skeleton space\t-1000\t1000\t0.005\t-0.3\t\n";
            }
        }
        fields += anchor
            ? "bool\tavoid_body\tArm body clearance\tSteer the arm around fitted body proxies without moving the hand target\t0\t1\t1\t1\t\n"
              "bool\tauto_body\tAuto-fit body proxies\tEstimate head and chest proxies from mapped bones; not mesh collision\t0\t1\t1\t1\t\n"
            : "bool\tavoid_body\tArm body clearance\tSteer the arm around body proxies without moving the hand target\t0\t1\t1\t0\t\n"
              "bool\tauto_body\tAuto-fit body proxies\tEstimate head and chest proxies from mapped bones; not mesh collision\t0\t1\t1\t0\t\n";
        fields +=
        "number\tauto_body_scale\tAuto-fit padding scale\tScale the estimated head and chest radii\t0.1\t3\t0.05\t1\t\n";
        fields += anchor ? "bone\tface_bone\tFace proxy bone\tOptional override; leave empty for auto-fit\t\t\t\t\t\n"
                         : "bone\tface_bone\tFace proxy bone\tBone carrying the face clearance sphere\t\t\t\t\thead\n";
        fields +=
        "number\tface_radius\tFace radius\tLocal meters; zero disables the face sphere\t0\t2\t0.005\t0.12\t\n"
        "number\tface_x\tFace center X\tFace sphere center in bone-local meters\t-2\t2\t0.005\t0\t\n"
        "number\tface_y\tFace center Y\tFace sphere center in bone-local meters\t-2\t2\t0.005\t0\t\n"
        "number\tface_z\tFace center Z\tFace sphere center in bone-local meters\t-2\t2\t0.005\t0\t\n";
        fields += anchor ? "bone\tchest_bone\tChest proxy bone\tOptional override; leave empty for auto-fit\t\t\t\t\t\n"
                         : "bone\tchest_bone\tChest proxy bone\tBone carrying the chest clearance sphere\t\t\t\t\tchest\n";
        fields +=
        "number\tchest_radius\tChest radius\tLocal meters; zero disables the chest sphere\t0\t2\t0.005\t0.16\t\n"
        "number\tchest_x\tChest center X\tChest sphere center in bone-local meters\t-2\t2\t0.005\t0\t\n"
        "number\tchest_y\tChest center Y\tChest sphere center in bone-local meters\t-2\t2\t0.005\t0\t\n"
        "number\tchest_z\tChest center Z\tChest sphere center in bone-local meters\t-2\t2\t0.005\t0\t\n"
        "number\tforearm_radius\tForearm radius\tThickness of the forearm clearance capsule in local meters\t0\t1\t0.005\t0.035\t\n"
        "number\tweight\tWeight\tBlend with input animation\t0\t1\t0.01\t1\t\n"
        "number\tmin_bend\tMinimum elbow bend\tDegrees; zero is straight\t0\t179.9\t1\t1\t\n"
        "number\tmax_bend\tMaximum elbow bend\tDegrees\t0\t179.9\t1\t155\t\n"
        "bool\torient_hand\tOrient hand\tApply target rotation\t0\t1\t1\t1\t\n"
        "number\trotation_x\tRotation X\tQuaternion; anchor-relative or skeleton-space\t-1\t1\t0.01\t0\t\n"
        "number\trotation_y\tRotation Y\tQuaternion\t-1\t1\t0.01\t0\t\n"
        "number\trotation_z\tRotation Z\tQuaternion\t-1\t1\t0.01\t0\t\n"
        "number\trotation_w\tRotation W\tQuaternion\t-1\t1\t0.01\t1\t\n"
        "text\ttarget_parameter\tTarget parameter\tOptional Vector3 parameter overriding target or offset\t\t\t\t\t\n"
        "text\tweight_parameter\tWeight parameter\tOptional float parameter overriding weight\t\t\t\t\t\n";
        if (anchor) {
            fields +=
            "bool\tshoulder_assist\tShoulder Assist\tInfer the arm from Hand, and use the same-side clavicle and upper chest near the reach limit\t0\t1\t1\t0\t\n"
            "number\tassist_start\tAssist start\tFraction of the arm's reachable distance; not a head angle\t0\t0.99\t0.01\t0.82\t\n"
            "number\tclavicle_assist\tMax clavicle assist\tDegrees; zero disables clavicle rotation\t0\t45\t1\t18\t\n"
            "number\tchest_assist\tMax chest assist\tDegrees; zero disables chest rotation\t0\t20\t1\t8\t\n";
        }
        return Copy(fields.c_str(), out, capacity);
    } catch (...) {
        return 0;
    }
}

int32_t ArmGuide(void* mode,const AeGraphNodeView* node,AeGraphTargetGuide* out) {
    try {
        const bool editingPole = EditingPole(mode, node);
        if (!out || (!editingPole && !Text(node,"target_parameter","").empty())) return 0;
        auto& g=*out; g={};
        if (editingPole) {
            const auto s = Settings(mode, node);
            const auto& frame = s.poleFrame.empty() && s.poleAnchored ? s.anchor : s.poleFrame;
            Copy("MotionRig Elbow Pole", g.label, sizeof(g.label));
            Copy(frame.c_str(), g.frameBone, sizeof(g.frameBone));
            Copy(s.upper.c_str(), g.measureBones[0], sizeof(g.measureBones[0]));
            Copy(s.lower.c_str(), g.measureBones[1], sizeof(g.measureBones[1]));
            Copy(s.hand.c_str(), g.measureBones[2], sizeof(g.measureBones[2]));
            const char* keys[]{"pole_point_x", "pole_point_y", "pole_point_z"};
            for (int i = 0; i < 3; ++i) {
                Copy(keys[i], g.offsetKeys[i], sizeof(g.offsetKeys[i]));
                g.offset[i] = s.polePoint[i];
            }
            return 1;
        }
        GuideKeys(g);
        const bool anchored=mode!=nullptr;
        const bool aiming=anchored && Number(node,"head_aim",0)>=.5F;
        Copy(aiming ? "MotionRig Head Aim Target" : "MotionRig Hand Target",g.label,sizeof(g.label));
        if (anchored) Copy(Text(node,"anchor","head").c_str(),g.frameBone,sizeof(g.frameBone));
        Copy(Text(node,"upper","upperarm_l").c_str(),g.measureBones[0],sizeof(g.measureBones[0]));
        Copy(Text(node,"hand","hand_l").c_str(),g.measureBones[1],sizeof(g.measureBones[1]));
        Copy(Text(node,aiming ? "anchor" : "measure_head","head").c_str(),g.measureBones[2],sizeof(g.measureBones[2]));
        g.offset[0]=Number(node,"target_x",.25F); g.offset[1]=Number(node,"target_y",-.25F);
        g.offset[2]=Number(node,"target_z",.35F);
        if (aiming) {
            Copy("aim_distance",g.distanceKey,sizeof(g.distanceKey));
            g.aimAxis[0]=Number(node,"aim_x",0); g.aimAxis[1]=Number(node,"aim_y",0);
            g.aimAxis[2]=Number(node,"aim_z",1); g.aimDistance=Number(node,"aim_distance",.4F);
        }
        return 1;
    } catch (...) { return 0; }
}
int32_t HandRotationGuide(void* mode, const AeGraphNodeView* node, AeGraphTargetRotation* out) {
    try {
        if (!out || EditingPole(mode, node) || Number(node, "orient_hand", 1) < 0.5F) return 0;
        const auto anchor = Text(node, "anchor", "head");
        const auto hand = Text(node, "hand", "hand_l");
        if (anchor.empty() || hand.empty()) return 0;
        *out = {};
        Copy(anchor.c_str(), out->frameBone, sizeof(out->frameBone));
        Copy(hand.c_str(), out->pivotBone, sizeof(out->pivotBone));
        constexpr const char* keys[]{"rotation_x", "rotation_y", "rotation_z", "rotation_w"};
        for (std::size_t i = 0; i < 4; ++i) {
            Copy(keys[i], out->rotationKeys[i], sizeof(out->rotationKeys[i]));
            out->rotation[i] = Number(node, keys[i], i == 3 ? 1.F : 0.F);
        }
        return 1;
    } catch (...) { return 0; }
}

void ArmGuideLines(void* mode,const AeGraphNodeView* node,AeGraphGuideLines* out) {
    if (!out) return;
    if (EditingPole(mode, node)) {
        out->count = 3;
        out->lines[0] = {0,1,0,1,AE_GRAPH_OVERLAY_GOOD,AE_GRAPH_GUIDE_DOT_FROM|AE_GRAPH_GUIDE_DOT_TO,0.F,"Upper arm"};
        out->lines[1] = {1,2,1,2,AE_GRAPH_OVERLAY_GOOD,AE_GRAPH_GUIDE_DOT_TO,0.F,"Forearm"};
        out->lines[2] = {1,AE_GRAPH_GUIDE_TARGET,1,AE_GRAPH_GUIDE_TARGET,AE_GRAPH_OVERLAY_INFO,
                         AE_GRAPH_GUIDE_DASHED,0.F,"Elbow pole"};
        return;
    }
    const bool aiming=mode!=nullptr && Number(node,"head_aim",0)>=.5F;
    out->count=4;
    out->lines[0]={2,0,0,0,AE_GRAPH_GUIDE_DIM,0,0.F,""};
    out->lines[1]={2,aiming ? AE_GRAPH_GUIDE_TARGET : 1U,2,1,AE_GRAPH_OVERLAY_INFO,
                   AE_GRAPH_GUIDE_DASHED|AE_GRAPH_GUIDE_DOT_FROM,0.F,"Head to hand"};
    out->lines[2]={0,1,0,1,AE_GRAPH_OVERLAY_GOOD,AE_GRAPH_GUIDE_DOT_FROM|AE_GRAPH_GUIDE_DOT_TO,0.F,"Arm reach"};
    out->lines[3]={1,AE_GRAPH_GUIDE_TARGET,1,AE_GRAPH_GUIDE_TARGET,AE_GRAPH_OVERLAY_WARN,
                   AE_GRAPH_GUIDE_DASHED,.005F,"Target gap"};
}

void SetupArm(void* anchor, const AeGraphSetupRig* rig, uint32_t action, AeGraphSetupOutput* out) {
    if (rig && out) QuickSetup(*rig,anchor ? QuickSetupKind::HandAnchor : QuickSetupKind::Arm,action,*out);
}
void ArmJointGuides(void *mode, const AeGraphNodeView* node, const AeGraphPoseBone* bones,
                    std::uint32_t count, AeGraphJointGuides* out) {
    if (!bones || !out || EditingPole(mode, node)) return;
    try {
        const auto find = [&](const std::string& name) -> int {
            for (std::uint32_t i = 0; i < count; ++i)
                if (bones[i].name && name == bones[i].name) return static_cast<int>(i);
            return -1;
        };
        const int shoulder = find(Text(node, "upper", "upperarm_l"));
        const int elbow = find(Text(node, "lower", "lowerarm_l"));
        const int wrist = find(Text(node, "hand", "hand_l"));
        if (shoulder < 0 || elbow < 0 || wrist < 0 ||
            bones[elbow].parent != shoulder || bones[wrist].parent != elbow) return;
        out->edges[0] = {static_cast<std::uint32_t>(shoulder), static_cast<std::uint32_t>(elbow), AE_GRAPH_GUIDE_DIM};
        out->edges[1] = {static_cast<std::uint32_t>(elbow), static_cast<std::uint32_t>(wrist), AE_GRAPH_OVERLAY_INFO};
        out->count = 2;
    } catch (...) { out->count = 0; }
}
} // namespace

AeGraphNodeType MakeArmNode(bool anchored) {
    static int anchorMode = 1;
    AeGraphNodeType type{};
    type.structSize = sizeof(type);
    type.typeName = anchored ? "motionrig.hand_anchor" : "motionrig.two_bone_arm_ik";
    type.displayName = anchored ? "Hand Anchor" : "Two-Bone Arm IK";
    type.category = "MotionRig";
    type.editorIcon = anchored ? AE_GRAPH_ICON_HAND_ANCHOR : AE_GRAPH_ICON_TWO_BONE_IK;
    type.user = anchored ? &anchorMode : nullptr;
    type.validate = Validate;
    type.create = Create;
    type.clone = Clone;
    type.destroy = Destroy;
    type.step = Step;
    type.explain = Explain;
    type.describe = Describe;
    type.modifyPose = Modify;
    type.flags |= AE_GRAPH_NODE_ACCEPTS_REST_POSE;
    type.quickSetupActions = AE_GRAPH_SETUP_LEFT | AE_GRAPH_SETUP_RIGHT;
    type.quickSetup = SetupArm;
    type.targetGuide = ArmGuide;
    type.targetGuideLines = ArmGuideLines;
    if (anchored) type.targetGuideRotation = HandRotationGuide;
    type.jointGuides = ArmJointGuides;
    return type;
}
} // namespace AE::MotionRig::Nodes
