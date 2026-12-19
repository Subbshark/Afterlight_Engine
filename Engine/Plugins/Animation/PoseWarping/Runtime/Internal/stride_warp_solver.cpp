// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "stride_warp_solver.h"
#include "leg_ik.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace AE::PoseWarping {
namespace {

using namespace LegIK;
constexpr float kMinScale = 0.25F;
constexpr float kMaxScale = 2.5F;
constexpr float kMaxRate = 100.F;
constexpr float kDegToRad = std::numbers::pi_v<float> / 180.F;

// Scale the ankle displacement along travel only. When reach is exceeded, constrain
// the requested displacement along that same line rather than dragging the ankle up
// or toward the other leg to reach a point on a sphere.
bool SolveLeg(const AeGraphPose& pose, const Leg& leg, const Frames& frames, const Vector forward,
              const float factor, LegWrite& out, bool& limited) noexcept {
    const auto& upper = frames[leg[0]];
    const auto& lower = frames[leg[1]];
    const auto& foot = frames[leg[2]];
    const Vector oldUpper = lower.position - upper.position;
    const Vector oldLower = foot.position - lower.position;
    const Vector reach = foot.position - upper.position;
    const float a = Length(oldUpper), b = Length(oldLower);
    if (!(a > kEpsilon && b > kEpsilon && std::isfinite(a+b))) return false;
    const float along = Dot(reach, forward);
    const auto side = Perpendicular(reach, forward);
    const float sideSquared = Dot(side, side);
    const float desired = along * factor;
    if (!std::isfinite(sideSquared) || !std::isfinite(desired)) return false;

    // A small relative inset keeps the two circles well-conditioned. Positivity of
    // stride factors means clamping never changes the sign of the ankle projection.
    const float inset = std::min(a,b) * kPoleTolerance;
    const float outer = a + b - inset, inner = std::abs(a - b) + inset;
    const float upperBound = std::sqrt(std::max(0.F, outer*outer - sideSquared));
    const float lowerBound = std::sqrt(std::max(0.F, inner*inner - sideSquared));
    const float corrected = std::copysign(std::clamp(std::abs(desired), lowerBound, upperBound), desired);
    if (std::abs(corrected - desired) > kEpsilon) limited = true;
    if (std::abs(corrected - along) <= kEpsilon) return true;
    const Vector newReach = side + forward * corrected;
    return SolveReach(pose, leg, frames, newReach, forward, out, limited);
}

} // namespace

bool ValidStrideSettings(const StrideSettings& s) noexcept {
    if (!(s.minScale >= kMinScale && s.minScale <= 1.F && s.maxScale >= 1.F && s.maxScale <= kMaxScale &&
          s.blendRate >= 0.F && s.blendRate <= kMaxRate)) return false;
    const std::array names{s.legs[0][0],s.legs[0][1],s.legs[0][2],s.legs[1][0],s.legs[1][1],s.legs[1][2]};
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i].empty() || std::find(names.begin(), names.begin()+i, names[i]) != names.begin()+i) return false;
    }
    return true;
}

StrideStatus ApplyStrideWarp(AeGraphPose& pose, const StrideSettings& s, const StrideInput& input,
                             StrideState& state, const float dt) noexcept {
    if (!(ValidStrideSettings(s) && std::isfinite(input.scale) && input.scale >= 0.F &&
          std::isfinite(input.heading) && input.weight >= 0.F && input.weight <= 1.F &&
          std::isfinite(dt) && dt >= 0.F)) return StrideStatus::InvalidInput;
    const float target = std::clamp(input.scale, s.minScale, s.maxScale);
    const float current = std::isfinite(state.scale) ? std::clamp(state.scale, s.minScale, s.maxScale) : 1.F;
    const float scale = dt == 0.F || s.blendRate == 0.F ? target :
                        current + std::clamp(target-current, -s.blendRate*dt, s.blendRate*dt);
    const float factor = 1.F + (scale-1.F)*input.weight;
    if (std::abs(factor-1.F) <= kEpsilon) {
        state.scale = scale;
        return StrideStatus::Disabled;
    }
    std::array<Leg, 2> legs{};
    Frames frames{};
    if (!ResolveLegs(pose, s.legs, legs, frames)) return StrideStatus::InvalidRig;
    const float angle = std::remainder(input.heading, 360.F)*kDegToRad;
    const Vector forward{std::sin(angle), 0.F, std::cos(angle)};
    bool limited = target != input.scale;
    std::array<LegWrite, 2> writes{};
    for (std::size_t i = 0; i < legs.size(); ++i) {
        if (!SolveLeg(pose, legs[i], frames, forward, factor, writes[i], limited))
            return StrideStatus::InvalidRig;
    }
    // Commit both legs atomically after every chain, transform and result is known valid.
    Commit(pose, legs, writes);
    state.scale = scale;
    return limited ? StrideStatus::Limited : StrideStatus::Applied;
}

} // namespace AE::PoseWarping
