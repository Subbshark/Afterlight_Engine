// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_nodes.h"

#include "ae_plugin.hpp"
#include "motionrig.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <utility>

namespace AE::MotionRig::Nodes {
namespace {
constexpr const char *gripRootKeys[]{"thumb_root", "index_root", "middle_root", "ring_root", "pinky_root"};
GripSettings ReadGripSettings(const AeGraphNodeView *node, bool prop) {
    GripSettings s;
    s.hand = Text(node, "hand", "hand_l");
    for (int i = 0; i < GripDigits; ++i)
        s.roots[i] = Text(node, gripRootKeys[i], "");
    s.manualPalmDirection = Number(node, "manual_palm", 0) >= 0.5F;
    if (s.manualPalmDirection) {
        s.palmDirection[0] = Number(node, "palm_x", 0);
        s.palmDirection[1] = Number(node, "palm_y", 1);
        s.palmDirection[2] = Number(node, "palm_z", 0);
    }
    s.curlLimit = Number(node, "curl_limit", 1);
    s.center[0] = Number(node, "target_x", 0);
    s.center[1] = Number(node, "target_y", 0);
    s.center[2] = Number(node, "target_z", 0);
    s.radius = Number(node, "sphere_radius", 0.055F);
    s.approach = Number(node, "approach", 0.18F);
    s.padRatio = Number(node, "pad_ratio", 0.2F);
    s.response = Number(node, "response", 12);
    s.weight = Number(node, "weight", 1);
    s.avoidPalm = prop && Number(node, "avoid_palm", 0) >= 0.5F;
    if (s.avoidPalm) {
        s.palmTravel = Number(node, "palm_travel", s.palmTravel);
        s.palmPadRatio = Number(node, "palm_pad_ratio", s.palmPadRatio);
        s.palmClearance = Number(node, "palm_margin_mm", s.palmClearance * 1000.0F) / 1000.0F;
    }
    return s;
}
struct GripInstance {
    GripSettings settings;
    std::string target, radius;
    GripState state;
    std::atomic<SolveStatus> status{SolveStatus::Disabled};
    std::atomic<unsigned> mapped{}, contacts{};
    std::atomic<bool> palmCorrected{}, palmLimited{};
    const bool sceneProp;
    GripInstance(GripSettings settings_, const AeGraphNodeView *node, bool prop)
        : settings(std::move(settings_)), target(prop ? "" : Text(node, "target_parameter", "")),
          radius(prop ? "" : Text(node, "radius_parameter", "")), sceneProp(prop) {}
    GripInstance(const GripInstance &from)
        : settings(from.settings), target(from.target), radius(from.radius), state(from.state),
          status(from.status.load()), mapped(from.mapped.load()), contacts(from.contacts.load()),
          palmCorrected(from.palmCorrected.load()), palmLimited(from.palmLimited.load()), sceneProp(from.sceneProp) {}
};
uint32_t ValidateGrip(void *mode, const AeGraphNodeView *node, char *out, uint32_t capacity) {
    try {
        if (ValidGrip(ReadGripSettings(node, mode != nullptr)))
            return 0;
        return Copy("Check the hand, palm direction, curl and clearance settings.", out, capacity);
    } catch (...) {
        return Copy("Adaptive Grip settings could not be read.", out, capacity);
    }
}
void *CreateGrip(void *mode, const AeGraphNodeView *node) {
    try {
        auto s = ReadGripSettings(node, mode != nullptr);
        return ValidGrip(s) ? new GripInstance(std::move(s), node, mode != nullptr) : nullptr;
    } catch (...) {
        return nullptr;
    }
}
void *CloneGrip(void *, void *raw) {
    try {
        return new GripInstance(*static_cast<GripInstance *>(raw));
    } catch (...) {
        return nullptr;
    }
}
void DestroyGrip(void *, void *raw) { delete static_cast<GripInstance *>(raw); }
AeResult ModifyGrip(void *, void *raw, const AeGraphStepContext *context, float dt, AeGraphPose *pose) {
    auto &i = *static_cast<GripInstance *>(raw);
    auto &s = i.settings;
    const float savedCenter[]{s.center[0], s.center[1], s.center[2]};
    const float savedRadius = s.radius;
    bool valid = pose != nullptr;
    const AeGraphTargetPrimitive *primitive = nullptr;
    const AeGraphTargetMesh *mesh = nullptr;
    if (i.sceneProp) {
        if (pose && pose->structSize >= offsetof(AeGraphPose, targetMesh))
            primitive = pose->targetPrimitive;
        if (pose && pose->structSize >= offsetof(AeGraphPose, targetMotion))
            mesh = pose->targetMesh;
        const AeGraphTargetSphere *sphere =
            pose && pose->structSize >= offsetof(AeGraphPose, targetPrimitive) ? pose->targetSphere : nullptr;
        // A graph can still run on an older host or after the scene prop was removed.
        // Never fall back to a phantom sphere at the origin.
        if (!primitive && !sphere && !mesh) {
            i.state = {};
            i.status.store(SolveStatus::MissingTarget);
            i.mapped.store(0);
            i.contacts.store(0);
            i.palmCorrected.store(false);
            i.palmLimited.store(false);
            return AE_OK;
        }
        if (!mesh) {
            std::copy_n(primitive ? primitive->center : sphere->center, 3, s.center);
            s.radius = primitive && primitive->shape == AE_GRAPH_TARGET_BOX
                ? primitive->halfExtents[0] : primitive ? primitive->radius : sphere->radius;
        }
    }
    if (valid && !i.target.empty())
        valid = context && ae::Plugin::Graph()->parameterVector(context, i.target.c_str(), s.center) == AE_OK;
    if (valid && !i.radius.empty()) {
        double radius = 0;
        valid = context && ae::Plugin::Graph()->parameterNumber(context, i.radius.c_str(), &radius) == AE_OK;
        s.radius = static_cast<float>(radius);
    }
    const auto status = valid ? ApplyGrip(*pose, s, i.state, dt, primitive, mesh) : SolveStatus::InvalidSettings;
    i.status.store(status);
    i.mapped.store(valid ? i.state.mapped : 0);
    i.contacts.store(valid ? i.state.contacts : 0);
    i.palmCorrected.store(valid && i.state.palmCorrected);
    i.palmLimited.store(valid && i.state.palmLimited);
    std::copy_n(savedCenter, 3, s.center);
    s.radius = savedRadius;
    return status == SolveStatus::InvalidSettings ? AE_ERR_INVALID_ARGUMENT : AE_OK;
}
uint32_t ExplainGrip(void *, void *raw, char *out, uint32_t capacity) {
    const auto &i = *static_cast<GripInstance *>(raw);
    const auto status = i.status.load();
    if (status == SolveStatus::Applied || status == SolveStatus::ClearanceLimited) {
        try {
            const unsigned mapped = i.mapped.load(), contacts = i.contacts.load();
            constexpr const char *names[]{"Thumb", "Index", "Middle", "Ring", "Pinky"};
            std::string info = "Fingers: ";
            for (int d = 0; d < GripDigits; ++d) {
                if (d) info += ", ";
                info += names[d];
                info += !(mapped & (1u << d)) ? " (not mapped)" : (contacts & (1u << d)) ? " (contact)" : " (mapped)";
            }
            if (i.palmLimited.load())
                info += ". Palm clearance blocked by wrist travel, arm reach or rig mapping; reposition the prop or hand.";
            else if (i.palmCorrected.load())
                info += ". Palm clearance corrected the wrist; arm lengths preserved.";
            if (status == SolveStatus::ClearanceLimited && !i.palmLimited.load())
                info += i.settings.avoidPalm ? " A finger could not clear the target within its flexion limit." :
                    ". Palm or fingers overlap the target; reposition the wrist or prop.";
            return Copy(info.c_str(), out, capacity);
        } catch (...) {
            return 0;
        }
    }
    if (status == SolveStatus::MissingBone)
        return Copy("No supported finger chains under the selected hand. Use root overrides for unusual names.", out, capacity);
    if (status == SolveStatus::InvalidSkeleton)
        return Copy("Adaptive Grip needs a valid rest skeleton from the editor/runtime.", out, capacity);
    if (status == SolveStatus::InvalidSettings)
        return Copy("Check the sphere and graph parameter binding; pose unchanged.", out, capacity);
    return Copy(DescribeStatus(status), out, capacity);
}
uint32_t DescribeGrip(void *mode, const AeGraphNodeView *node, char *out, uint32_t capacity) {
    constexpr const char *hand =
        "bone\thand\tHand\tChoose the wrist; finger chains are detected below it\t\t\t\t\thand_l\n";
    constexpr const char *fixed =
        "number\ttarget_x\tSphere X\tSphere center in skeleton space\t-1000\t1000\t0.001\t0\t\n"
        "number\ttarget_y\tSphere Y\tSphere center in skeleton space\t-1000\t1000\t0.001\t0\t\n"
        "number\ttarget_z\tSphere Z\tSphere center in skeleton space\t-1000\t1000\t0.001\t0\t\n"
        "number\tsphere_radius\tSphere radius\tCollider radius in meters\t0.001\t10\t0.001\t0.055\t\n"
        "text\ttarget_parameter\tSphere position parameter\tOptional graph Vector3 in skeleton space\t\t\t\t\t\n"
        "text\tradius_parameter\tSphere radius parameter\tOptional graph float in skeleton-space meters\t\t\t\t\t\n";
    constexpr const char *tuning =
        "number\tapproach\tOpen ahead\tOpen before touching; distance in meters\t0.001\t10\t0.001\t0.18\t\n"
        "number\tpad_ratio\tFinger thickness\tCollision pad size relative to each segment\t0\t0.5\t0.01\t0.2\t\n"
        "number\tresponse\tResponse\tEasing rate per second\t0\t120\t1\t12\t\n"
        "number\tcurl_limit\tCurl limit\tFraction of normal flexion; never adds backward bending\t0\t1\t0.01\t1\t\n"
        "bool\tmanual_palm\tOverride palm direction\tFor unusual rest axes or incomplete finger mapping\t0\t1\t1\t0\t\n"
        "number\tweight\tWeight\tBlend with the input animation\t0\t1\t0.01\t1\t\n"
        "bool\tmanual_mapping\tShow finger overrides\tFor nonstandard joint names only\t0\t1\t1\t0\t\n";
    try {
        std::string fields = hand;
        if (mode == nullptr) fields += fixed;
        else {
            fields += "bool\tmesh_surface\tMesh surface\tUse actual static mesh triangles instead of an authored primitive\t0\t1\t1\t0\t\n"
                      "bool\tavoid_palm\tPalm clearance\tUse rotation-only Arm IK to keep the palm outside the selected prop; place after Arm IK\t0\t1\t1\t0\t\n";
            if (Number(node, "avoid_palm", 0) >= 0.5F)
                fields += "number\tpalm_travel\tMax wrist travel\tMaximum correction from the input wrist in meters\t0.001\t1\t0.001\t0.12\t\n"
                          "number\tpalm_pad_ratio\tPalm thickness\tPad radius relative to each wrist-to-knuckle span\t0\t0.5\t0.01\t0.2\t\n"
                          "number\tpalm_margin_mm\tSkin margin (mm)\tExtra clearance in millimeters\t0.1\t50\t0.1\t2\t\n";
        }
        fields += tuning;
        if (Number(node, "manual_palm", 0) >= 0.5F)
            fields += "number\tpalm_x\tPalm direction X\tFlexion side in hand-local space\t-1\t1\t0.01\t0\t\n"
                      "number\tpalm_y\tPalm direction Y\tFlexion side in hand-local space\t-1\t1\t0.01\t1\t\n"
                      "number\tpalm_z\tPalm direction Z\tFlexion side in hand-local space\t-1\t1\t0.01\t0\t\n";
        if (Number(node, "manual_mapping", 0) < 0.5F)
            return Copy(fields.c_str(), out, capacity);
        return Copy((fields +
            "bone\tthumb_root\tThumb root\tOptional override\t\t\t\t\t\n"
            "bone\tindex_root\tIndex root\tOptional override\t\t\t\t\t\n"
            "bone\tmiddle_root\tMiddle root\tOptional override\t\t\t\t\t\n"
            "bone\tring_root\tRing root\tOptional override\t\t\t\t\t\n"
            "bone\tpinky_root\tPinky root\tOptional override\t\t\t\t\t\n").c_str(), out, capacity);
    } catch (...) {
        return Copy(hand, out, capacity);
    }
}

int32_t PreferPropMesh(void*,const AeGraphNodeView* node) {
    return Number(node,"mesh_surface",0)>=.5F ? 1 : 0;
}
int32_t GripGuide(void*,const AeGraphNodeView* node,AeGraphTargetGuide* out) {
    try {
        if (!out || !Text(node,"target_parameter","").empty()) return 0;
        auto& g=*out; g={}; GuideKeys(g);
        Copy("Adaptive Grip Sphere",g.label,sizeof(g.label));
        g.offset[0]=Number(node,"target_x",0); g.offset[1]=Number(node,"target_y",0);
        g.offset[2]=Number(node,"target_z",0); g.sphereRadius=Number(node,"sphere_radius",.055F);
        return g.sphereRadius>0 ? 1 : 0;
    } catch (...) { return 0; }
}
void GripJointGuides(void* mode, const AeGraphNodeView* node, const AeGraphPoseBone* bones,
                     std::uint32_t count, AeGraphJointGuides* out) {
    if (!bones || !out) return;
    try {
        const auto map = MapGripJoints(bones, count, ReadGripSettings(node, mode != nullptr));
        if (map.status != SolveStatus::Applied) return;
        for (const auto& digit : map.joints) {
            int previous = map.hand;
            for (const int joint : digit) {
                if (joint < 0 || previous < 0 || out->count >= AE_GRAPH_MAX_JOINT_GUIDES) break;
                out->edges[out->count++] = {static_cast<std::uint32_t>(previous), static_cast<std::uint32_t>(joint),
                    previous == map.hand ? AE_GRAPH_GUIDE_DIM : static_cast<std::uint32_t>(AE_GRAPH_OVERLAY_INFO)};
                previous = joint;
            }
        }
    } catch (...) { out->count = 0; }
}
} // namespace

AeGraphNodeType MakeGripNode(bool sceneProp) {
    AeGraphNodeType grip{};
    grip.structSize = sizeof(grip);
    grip.category = "MotionRig";
    grip.editorIcon = AE_GRAPH_ICON_GRIP;
    grip.typeName = "motionrig.adaptive_grip";
    grip.validate = ValidateGrip;
    grip.create = CreateGrip;
    grip.clone = CloneGrip;
    grip.destroy = DestroyGrip;
    grip.step = Step;
    grip.explain = ExplainGrip;
    grip.describe = DescribeGrip;
    grip.modifyPose = ModifyGrip;
    grip.flags |= AE_GRAPH_NODE_ACCEPTS_REST_POSE;
    grip.targetGuide = GripGuide;
    grip.jointGuides = GripJointGuides;
    if (!sceneProp)
        return grip;
    static int scenePropMode = 1;
    AeGraphNodeType prop = grip;
    prop.typeName = "motionrig.prop_grip";
    prop.user = &scenePropMode;
    prop.flags |= AE_GRAPH_NODE_WAIT_FOR_ROOT_WARP;
    prop.targetGuide = nullptr;
    prop.editorIcon = AE_GRAPH_ICON_COLLIDER;
    prop.sceneTargetKind = AE_GRAPH_SCENE_TARGET_SURFACE;
    prop.sceneTargetLabel = "Target Object";
    prop.preferMeshSurface = PreferPropMesh;
    return prop;
}
} // namespace AE::MotionRig::Nodes
