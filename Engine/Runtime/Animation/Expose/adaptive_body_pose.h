// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "quaternion.h"
#include "time_pose_contract.h"
#include "vector3.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string_view>

namespace AE::Scene::AdaptiveBodyPose {

// Rigid, skeleton-component-space animation poses. The supplied character
// solver is adapted to AE's Y-up coordinates and native quaternion math.
enum Joint : std::size_t { Hips, S1, S2, S3, S4, S5, LC, LU, LF, LH, RC, RU, RF, RH, Neck1, Neck2, Head, Count };
inline constexpr std::array<std::string_view, Count> kNames{
    "AE_Hips_CE", "AE_Spine1_CE", "AE_Spine2_CE", "AE_Spine3_CE", "AE_Spine4_CE", "AE_Spine5_CE",
    "AE_Clavicle_LE", "AE_UpperArm_LE", "AE_ForeArm_LE", "AE_Hand_LE",
    "AE_Clavicle_RE", "AE_UpperArm_RE", "AE_ForeArm_RE", "AE_Hand_RE",
    "AE_Neck1_CE", "AE_Neck2_CE", "AE_Head_CE"};
using Frame = Core::TransformPose;
using Pose = std::array<Frame, Count>;

struct Result final {
    Pose pose;
    float leftError{};
    float rightError{};
};

inline bool Rigid(const Frame& t) noexcept {
    Math::Quaternion q{};
    return Math::IsFinite(t.position) && Math::TryNormalize(t.rotation, q) &&
        Math::IsFinite(t.scale) && std::abs(t.scale.x - 1.F) < 1.e-4F &&
        std::abs(t.scale.y - 1.F) < 1.e-4F && std::abs(t.scale.z - 1.F) < 1.e-4F;
}
inline Frame Compose(const Frame& a, const Frame& b) noexcept {
    return {a.position + Math::RotateVector(a.rotation, b.position), Math::Multiply(a.rotation, b.rotation)};
}
inline Frame Inverse(const Frame& t) noexcept {
    const auto r = Math::Conjugate(t.rotation);
    return {Math::RotateVector(r, -t.position), r};
}
inline Math::Quaternion Mix(Math::Quaternion a, Math::Quaternion b, float weight) noexcept {
    Math::Quaternion r{};
    return Math::TrySlerp(a, b, std::clamp(weight,0.F,1.F), r) ? r : a;
}
inline Frame Mix(const Frame& a, const Frame& b, float weight) noexcept {
    return {a.position + (b.position-a.position)*weight, Mix(a.rotation,b.rotation,weight)};
}
inline Math::Vector3 Unit(Math::Vector3 v, Math::Vector3 fallback = {1.F,0.F,0.F}) noexcept {
    return Math::IsFinite(v) && Math::LengthSquared(v)>1.e-12F ? Math::Normalize(v) : fallback;
}
inline Math::Vector3 Ortho(Math::Vector3 n, Math::Vector3 v) noexcept {
    return v - n*Math::Dot(v,n);
}
inline Math::Quaternion FromTo(Math::Vector3 a, Math::Vector3 b, float weight=1.F) noexcept {
    a=Unit(a); b=Unit(b);
    auto axis=Math::Cross(a,b);
    const auto fallback=Math::Cross(a, std::abs(a.y)<.9F ? Math::Vector3{0.F,1.F,0.F}:Math::Vector3{1.F,0.F,0.F});
    const float angle=std::atan2(Math::Length(axis),Math::Dot(a,b));
    Math::Quaternion q{};
    static_cast<void>(Math::TryMakeAxisAngle(Unit(axis,Unit(fallback)), angle*weight, q));
    return q;
}

// The two inputs must be sampled independently. The correction is a generic
// component-space reference-frame delta, never a camera/controller mutation.
// Invalid/non-rigid inputs fail atomically, leaving the caller's base untouched.
inline std::optional<Result> Solve(Pose base, Pose authored, Frame correction,
                                  float blend, float stepWeight=0.F, float phase=0.F) noexcept {
    if (!std::isfinite(blend) || !std::isfinite(stepWeight) || !std::isfinite(phase) || !Rigid(correction)) return {};
    for (std::size_t j=0;j<Count;++j) {
        if (!Rigid(base[j]) || !Rigid(authored[j])) return {};
        static_cast<void>(Math::TryNormalize(base[j].rotation,base[j].rotation));
        static_cast<void>(Math::TryNormalize(authored[j].rotation,authored[j].rotation));
    }
    static_cast<void>(Math::TryNormalize(correction.rotation,correction.rotation));
    blend=std::clamp(blend,0.F,1.F);
    stepWeight=std::clamp(stepWeight,0.F,1.F);
    Pose out=base;

    constexpr std::array weights{.13F,.32F,.52F,.75F,.90F};
    for (std::size_t j=S1;j<=S5;++j) {
        auto p=Compose(Compose(out[j-1],Inverse(base[j-1])),base[j]);
        p.rotation=Mix(p.rotation,Compose(correction,authored[j]).rotation,
                       weights[j-S1]*(.73F+.27F*blend));
        out[j]=p;
    }
    if (blend>0.F) {
        const auto a=out[S5].position-out[S1].position;
        const auto b=Compose(correction,authored[S5]).position-out[S1].position;
        if (Math::LengthSquared(a)<1.e-10F || Math::LengthSquared(b)<1.e-10F) return {};
        const float arc=std::acos(std::clamp(Math::Dot(Unit(a),Unit(b)),-1.F,1.F));
        const float fraction=blend*std::min(1.F,.66F/std::max(arc,1.e-9F));
        const auto original=out;
        constexpr std::array bend{.76F,1.1F,1.15F,.97F};
        for (std::size_t j=S1;j<S5;++j) {
            const auto rot=FromTo(a,b,fraction*bend[j-S1]);
            out[j].rotation=Math::Multiply(rot,original[j].rotation);
            out[j+1].position=out[j].position+Math::RotateVector(rot,original[j+1].position-original[j].position);
        }
    }

    Frame carry=Compose(out[S5],Inverse(authored[S5]));
    // Supplied phase offsets converted from Z-up to the engine's Y-up basis.
    constexpr float tau=6.283185307179586F;
    const float wave=std::remainder(phase,1.F)*tau;
    carry.position += Math::Vector3{.007F*std::sin(wave),-.009F*std::cos(2.F*wave),-.0035F*std::sin(2.F*wave)}*(stepWeight*(1.F-blend));
    const Frame held=Mix(carry,correction,blend);

    const auto solveArm=[&](std::size_t c)->std::optional<float> {
        const std::size_t u=c+1,f=c+2,h=c+3;
        Frame clav=Compose(carry,authored[c]), upper=Compose(carry,authored[u]),
            fore=Compose(carry,authored[f]), hand=Compose(carry,authored[h]);
        const Frame goal=Compose(held,authored[h]);
        const float a=Math::Length(fore.position-upper.position), b=Math::Length(hand.position-fore.position);
        constexpr float pad=.00025F;
        if (!std::isfinite(a)||!std::isfinite(b)||std::min(a,b)<=pad) return {};
        const float reach=a+b-pad;
        const float minimum=std::abs(a-b)+pad;
        if (minimum>reach) return {};
        if (Math::Length(goal.position-upper.position)>reach) {
            const auto old=upper.position-clav.position, direction=goal.position-clav.position;
            const float bend=std::acos(std::clamp(Math::Dot(Unit(old),Unit(direction)),-1.F,1.F));
            const float limit=std::acos(std::clamp((Math::Dot(old,old)+Math::Dot(direction,direction)-reach*reach)/
                std::max(2.F*Math::Length(old)*Math::Length(direction),1.e-12F),-1.F,1.F));
            const auto turn=FromTo(old,direction,std::clamp((bend-limit)/std::max(bend,1.e-9F),0.F,1.F));
            clav.rotation=Math::Multiply(turn,clav.rotation);
            upper.position=clav.position+Math::RotateVector(turn,old);
        }
        const auto v=goal.position-upper.position,d=Unit(v);
        const float length=std::clamp(Math::Length(v),minimum,reach);
        const float x=(length*length+a*a-b*b)/(2.F*length);
        const auto oldElbow=fore.position-Compose(carry,authored[u]).position;
        // The fallback retains a non-degenerate bend even for a straight reference arm.
        auto fallback=Ortho(d,{c==LC?1.F:-1.F,-1.F,-.2F});
        if (Math::LengthSquared(fallback)<1.e-12F)
            fallback=Ortho(d,std::abs(d.y)<.9F ? Math::Vector3{0.F,1.F,0.F}:Math::Vector3{1.F,0.F,0.F});
        const auto pole=Unit(Ortho(d,oldElbow),Unit(fallback));
        const auto elbow=upper.position+d*x+pole*std::sqrt(std::max(0.F,a*a-x*x));
        const auto wrist=upper.position+d*length;
        upper.rotation=Math::Multiply(FromTo(oldElbow,elbow-upper.position),upper.rotation);
        fore.rotation=Math::Multiply(FromTo(hand.position-fore.position,wrist-elbow),fore.rotation);
        fore.position=elbow;
        out[c]=clav;out[u]=upper;out[f]=fore;out[h]={wrist,goal.rotation};
        const float error=Math::Length(goal.position-wrist);
        return std::isfinite(error)?std::optional<float>{error}:std::nullopt;
    };
    const auto left=solveArm(LC),right=solveArm(RC);
    if (!left || !right) return {};
    for (std::size_t j=Neck1;j<=Head;++j) {
        const std::size_t parent=j==Neck1?S5:j-1;
        out[j]=Compose(Compose(out[parent],Inverse(authored[parent])),authored[j]);
        out[j].rotation=Mix(out[j].rotation,Math::Multiply(correction.rotation,authored[j].rotation),
                           blend*(j==Head?1.F:.4F));
    }
    for (auto& frame:out) {
        if (!Rigid(frame) || !Math::TryNormalize(frame.rotation,frame.rotation)) return {};
    }
    out[Hips]=base[Hips];
    return Result{out,*left,*right};
}

} // namespace AE::Scene::AdaptiveBodyPose
