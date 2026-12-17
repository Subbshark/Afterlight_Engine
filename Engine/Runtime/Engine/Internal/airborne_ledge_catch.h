// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "mantle_contact.h"

namespace AE::Core::AirborneLedgeCatch {
inline constexpr std::string_view kHoldMarker = "Catch Hold";
inline constexpr float kStandoff = .035F;
inline constexpr float kMaxCorrection = .36F;
inline constexpr float kArrivalSeconds = .20F;
inline constexpr float kLipInset = .035F;
inline constexpr float kWristLift = .027F;

[[nodiscard]] inline bool CanAttempt(bool grounded, float verticalSpeed) noexcept {
    return !grounded && std::isfinite(verticalSpeed) && verticalSpeed <= 0.F;
}

template<class Events>
[[nodiscard]] std::optional<float> HoldSeconds(const Events& events, double duration) {
    if (!(duration > 0 && duration <= 30) || events.size() > 4096) return std::nullopt;
    std::optional<float> result;
    for (const auto& e : events) {
        if (e.eventId != kHoldMarker) continue;
        if (result || !(e.timeSeconds > 0 && e.timeSeconds < duration)) return std::nullopt;
        result = static_cast<float>(e.timeSeconds);
    }
    return result;
}

[[nodiscard]] inline Math::Vector3 CenterAt(const Scene::AnimationLowVault& v,float phase) {
    const float t=std::clamp(phase,0.F,1.F);
    // A bounded Hermite tangent preserves part of the arriving velocity when it
    // points toward the hold. The straight swept segment is never overshot.
    const float slope=std::clamp(v.catchEntrySlope,0.F,2.5F);
    const float weight=LowVault::Ease(t)+slope*t*(1.F-t)*(1.F-t);
    return v.start+(v.landing-v.start)*weight;
}

// Use the swept capsule's measured shape and the authored contact height. A target
// beyond this short reach is a normal miss, not a teleport or a grounded landing.
[[nodiscard]] inline std::optional<Math::Vector3> FitCenter(
    Math::Vector3 start, Math::Vector3 forward, Math::Vector3 face, float radius,
    float top, float wristAboveCenter) {
    if (!Math::IsFinite(start) || !Math::IsFinite(forward) || !Math::IsFinite(face) ||
        !(radius > 0.F) || !(wristAboveCenter >= .30F && wristAboveCenter <= 1.45F)) return {};
    const auto distance = Math::Dot(face-start,forward);
    auto end = start + forward*(distance - radius - kStandoff);
    end.y = top + kWristLift - wristAboveCenter;
    if (!Math::IsFinite(end) || distance < radius - LowVault::kSkin ||
        Math::LengthSquared(end-start) > kMaxCorrection*kMaxCorrection) return {};
    return end;
}

[[nodiscard]] inline bool ApplyPose(Scene::Skeleton3DComponent& skeleton,
    const Scene::ObjectWorldFrame& world, const Scene::AnimationLowVault& v) {
    if (!(v.duration > 0) || v.catchPose.size()!=skeleton.pose.size() ||
        v.catchEntryPose.size()!=skeleton.pose.size()) return false;
    const float alpha=LowVault::Ease(v.time/v.duration);
    for (std::size_t i=0; i<skeleton.pose.size(); ++i) {
        const auto& a=v.catchEntryPose[i];
        const auto& b=v.catchPose[i];
        auto& target=skeleton.pose[i];
        target.position=a.position+(b.position-a.position)*alpha;
        target.scale=a.scale+(b.scale-a.scale)*alpha;
        if (!Math::TrySlerp(a.rotation,b.rotation,alpha,target.rotation)) return false;
    }
    std::array<PoseContact::Lock,2> locks;
    for (std::size_t i=0;i<locks.size();++i) {
        const auto& h=v.gripHands[i];
        locks[i]={h.shoulder,h.elbow,h.wrist,h.position,h.rotation};
    }
    // Lock progressively only once the authored reach is nearly in place.
    return PoseContact::Apply(skeleton,world,locks,LowVault::Ease((alpha-.70F)/.30F));
}
} // namespace AE::Core::AirborneLedgeCatch
