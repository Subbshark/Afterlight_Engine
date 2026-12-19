// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "quick_setup_solver.h"
#include <cstdio>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace AE::MotionRig {
namespace {

struct Vector3 {
    float x{},y{},z{};
    Vector3 operator+(Vector3 b) const { return {x+b.x,y+b.y,z+b.z}; }
    Vector3 operator-(Vector3 b) const { return {x-b.x,y-b.y,z-b.z}; }
    Vector3 operator*(float s) const { return {x*s,y*s,z*s}; }
};
float Dot(Vector3 a,Vector3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Vector3 Cross(Vector3 a,Vector3 b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
float Length(Vector3 v) { return std::sqrt(Dot(v,v)); }
Vector3 Normalize(Vector3 v) { return v*(1.F/Length(v)); }
Vector3 InverseRotate(const float q[4],Vector3 v) {
    const Vector3 u{-q[0],-q[1],-q[2]};
    const Vector3 t=Cross(u,v)*2.F;
    return v+t*q[3]+Cross(u,t);
}
void Message(AeGraphSetupOutput& plan,const char* text) {
    std::snprintf(plan.message,sizeof(plan.message),"%s",text);
}
void Name(AeGraphSetupOutput& plan,const char* key,int index) {
    auto& field=plan.fields[plan.count++];
    std::snprintf(field.key,sizeof(field.key),"%s",key);
    field.isBone=1; field.bone=static_cast<uint32_t>(index);
}
void Axis(AeGraphSetupOutput& plan,const char* key,Vector3 axis) {
    const float values[]{axis.x,axis.y,axis.z};
    for (int i=0;i<3;++i) {
        auto& field=plan.fields[plan.count++];
        std::snprintf(field.key,sizeof(field.key),"%s_%c",key,"xyz"[i]);
        field.value=values[i];
    }
}
bool Ancestor(const AeGraphSetupRig& rig,int parent,int child) {
    for (;child>=0;child=rig.bones[child].parent) if(child==parent) return true;
    return false;
}
struct Map {
    const AeGraphSetupRig& rig;
    int Match(const char* role, const char* alias=nullptr) const {
        const int found=rig.findHumanoidRole ? rig.findHumanoidRole(rig.context,role) : -1;
        if (found>=0 && static_cast<uint32_t>(found)<rig.count) return found;
        if (alias) for (uint32_t i=0;i<rig.count;++i)
            if (rig.bones[i].name && std::string_view{rig.bones[i].name}==alias) return static_cast<int>(i);
        return -1;
    }
};

struct Leg final { int upper, lower, ankle, toe; };
std::array<Leg, 2> Legs(const Map& m) {
    // Some older skinned sample rigs use numbered joint names. Keep these
    // exact aliases; don't guess that every numbered child is a usable leg.
    return {{
        {m.Match("AE_Thigh_LE", "leg_joint_L_1"), m.Match("AE_Shin_LE", "leg_joint_L_2"),
         m.Match("AE_Foot_LE", "leg_joint_L_3"), m.Match("AE_Toe_LE", "leg_joint_L_5")},
        {m.Match("AE_Thigh_RE", "leg_joint_R_1"), m.Match("AE_Shin_RE", "leg_joint_R_2"),
         m.Match("AE_Foot_RE", "leg_joint_R_3"), m.Match("AE_Toe_RE", "leg_joint_R_5")}
    }};
}

struct Basis final { Vector3 up; Vector3 forward; };
std::optional<Basis> StanceBasis(const Map& m, const std::array<Leg, 2>& legs, int head, int pelvis) {
    for (const auto& l : legs)
        if (l.ankle < 0 || l.toe < 0 || l.toe == l.ankle || !Ancestor(m.rig, l.ankle, l.toe))
            return std::nullopt;
    if (head < 0 || pelvis < 0 || head == pelvis || !Ancestor(m.rig, pelvis, head))
        return std::nullopt;
    const auto at = [&](int i) { const auto* p=m.rig.bones[i].worldPosition; return Vector3{p[0],p[1],p[2]}; };
    const auto torso = at(head) - at(pelvis);
    const auto across = at(legs[0].ankle) - at(legs[1].ankle);
    if (Length(torso) < 0.10F || Length(across) < 0.025F)
        return std::nullopt;
    const auto side = Normalize(across);
    const auto sagittal = [&](Vector3 v) { return v - side * Dot(v, side); };
    const auto l = sagittal(at(legs[0].toe) - at(legs[0].ankle));
    const auto r = sagittal(at(legs[1].toe) - at(legs[1].ankle));
    if (Length(l) < 0.025F || Length(r) < 0.025F ||
        Dot(Normalize(l), Normalize(r)) < 0.65F)
        return std::nullopt;
    // Toes may dip below the ankles. Remove that pitch while retaining the
    // sign given by both toe chains and the upright defined by the torso.
    auto up = Normalize(sagittal(torso));
    constexpr Vector3 axes[]{{1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 1.0F}};
    for (const auto axis : axes) {
        const float d = Dot(up, axis);
        if (std::abs(d) > 0.99F) {
            up = axis * std::copysign(1.0F, d);
            break;
        }
    }
    const auto plane = [&](Vector3 v) { return v - up * Dot(v, up); };
    const auto leftFlat = plane(l);
    const auto rightFlat = plane(r);
    if (Length(leftFlat) < 0.02F || Length(rightFlat) < 0.02F ||
        Dot(Normalize(leftFlat), Normalize(rightFlat)) < 0.70F)
        return std::nullopt;
    return Basis{up, Normalize(leftFlat + rightFlat)};
}

int Wrist(const Map& m, int forearm, int hand, bool right) {
    const auto& bones = m.rig.bones;
    if (bones[hand].parent == forearm)
        return hand;
    // Bind the one identifiable articulated wrist on a forearm-to-hand
    // path, never collapse a twist or skip a joint on that chain.
    const int parent = bones[hand].parent;
    if (parent < 0 || bones[parent].parent != forearm)
        return -1;
    for (const char* alias : right ? std::array{"wrist.r", "wrist_r", "rightwrist"}
                                  : std::array{"wrist.l", "wrist_l", "leftwrist"})
        if (bones[parent].name && std::string_view{bones[parent].name} == alias)
            return parent;
    return -1;
}

} // namespace

void QuickSetup(const AeGraphSetupRig& rig,QuickSetupKind kind,uint32_t action,AeGraphSetupOutput& plan) noexcept {
    plan={};
    const auto Failure=[&](const char* text){ plan={}; Message(plan,text); };
    if (rig.structSize<sizeof(rig) || !rig.count || !rig.bones || rig.count>256U)
        return Failure("Select a valid humanoid skeleton first.");
    for (uint32_t i=0;i<rig.count;++i)
        if (rig.bones[i].parent<-1 || rig.bones[i].parent>=static_cast<int32_t>(i))
            return Failure("Select a parent-first humanoid skeleton.");
    const bool rightArm=action==AE_GRAPH_SETUP_RIGHT;
    const Map m{rig};
    const int head = m.Match("AE_Head_CE", "Skeleton_neck_joint_2");
    const int pelvis = m.Match("AE_Hips_CE", "Skeleton_torso_joint_1");
    const auto legs = Legs(m);
    const auto basis = StanceBasis(m, legs, head, pelvis);

    if (kind == QuickSetupKind::Stance) {
        for (const auto& l : legs)
            if (pelvis < 0 || l.upper < 0 || l.lower < 0 || l.ankle < 0 || l.upper == pelvis ||
                !Ancestor(m.rig, pelvis, l.upper) || m.rig.bones[l.lower].parent != l.upper ||
                m.rig.bones[l.ankle].parent != l.lower)
                return Failure("Can't identify both direct leg chains. No settings changed.");
        if (Ancestor(m.rig, legs[0].upper, legs[1].upper) || Ancestor(m.rig, legs[1].upper, legs[0].upper))
            return Failure("The two legs do not form separate chains. No settings changed.");
        if (!basis || Ancestor(m.rig, legs[0].upper, head) || Ancestor(m.rig, legs[1].upper, head))
            return Failure("Can't infer the stance axes from both toes and torso. No settings changed.");
        Name(plan, "pelvis", pelvis);
        for (int i = 0; i < 2; ++i) {
            Name(plan, i == 0 ? "thigh_l" : "thigh_r", legs[i].upper);
            Name(plan, i == 0 ? "shin_l" : "shin_r", legs[i].lower);
            Name(plan, i == 0 ? "foot_l" : "foot_r", legs[i].ankle);
        }
        Name(plan, "stabilize", head);
        Axis(plan, "up", basis->up);
        Axis(plan, "forward", InverseRotate(m.rig.bones[pelvis].worldRotation,basis->forward));
        Message(plan,"Mapped legs, pelvis and stance axes. Connect Look At directly before Planted Turn.");
        return;
    }

    const int upper = rightArm ? m.Match("AE_UpperArm_RE", "Skeleton_arm_joint_R")
                               : m.Match("AE_UpperArm_LE", "Skeleton_arm_joint_L__4_");
    const int lower = rightArm ? m.Match("AE_ForeArm_RE", "Skeleton_arm_joint_R__2_")
                               : m.Match("AE_ForeArm_LE", "Skeleton_arm_joint_L__3_");
    const int hand = rightArm ? m.Match("AE_Hand_RE", "Skeleton_arm_joint_R__3_")
                              : m.Match("AE_Hand_LE", "Skeleton_arm_joint_L__2_");
    if (upper < 0 || lower < 0 || hand < 0 || m.rig.bones[lower].parent != upper)
        return Failure("Can't identify a direct upper-arm and forearm chain. No settings changed.");
    const int tip = Wrist(m, lower, hand, rightArm);
    if (tip < 0)
        return Failure("Can't identify a direct wrist under the forearm. No settings changed.");
    if (kind == QuickSetupKind::HandAnchor && (head < 0 || Ancestor(m.rig, upper, head)))
        return Failure("Can't identify a separate head anchor. No settings changed.");
    Name(plan, "upper", upper);
    Name(plan, "lower", lower);
    Name(plan, "hand", tip);
    if (head >= 0)
        Name(plan, "measure_head", head);
    if (kind == QuickSetupKind::HandAnchor) {
        Name(plan, "anchor", head);
        if (basis) {
            Axis(plan, "aim", InverseRotate(m.rig.bones[head].worldRotation,basis->forward));
        }
    }
    Message(plan,basis || kind == QuickSetupKind::Arm ? "Mapped the arm. Check the preview."
        : "Mapped the arm; head forward was left unchanged. Check that axis manually.");
}

} // namespace AE::MotionRig
