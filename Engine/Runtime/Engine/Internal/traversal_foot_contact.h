// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <cmath>
#include <optional>
#include <string_view>

#include "pose_contact.h"

namespace AE::Core::TraversalFootContact {
struct Window {
    double begin{}, end{};

    [[nodiscard]] bool operator==(const Window&) const noexcept = default;
};

// Time is measured in the source clip, not the normalized route clock.
// A final unpaired plant can hold through the authored end.
template<class Events>
[[nodiscard]] std::optional<Window> WindowAt(const Events& events, double duration, double sample,
    std::string_view plant, std::string_view release) {
    if (!(duration > 0 && std::isfinite(duration) && sample >= 0 && sample <= duration) ||
        plant.empty() || release.empty() || plant == release || events.size() > 4096) return {};
    std::optional<Window> selected;
    double begin = -1.0;
    double last = -1.0;
    for (const auto& event : events) {
        const bool opens = event.eventId == plant;
        if (!opens && event.eventId != release) continue;
        const double time = event.timeSeconds;
        if (!(time >= 0 && time <= duration && time > last)) return {};
        last = time;
        if (opens) {
            if (begin >= 0 || time == duration) return {};
            begin = time;
        } else {
            if (begin < 0) return {};
            if (sample >= begin && sample < time) selected = Window{begin,time};
            begin = -1;
        }
    }
    if (begin >= 0 && sample >= begin) selected = Window{begin,duration};
    return selected;
}

struct Chain {
    std::uint32_t hip{}, knee{}, ankle{}, toe{};
};

struct State {
    Window window{};
    Math::Vector3 anchor{};
    std::optional<double> previousSample;
    float surfaceY{};
    Scene::Entity support = Scene::kInvalidEntity;
    bool released = false;
};

struct SupportHit {
    Scene::Entity entity = Scene::kInvalidEntity;
    Math::Vector3 position{}, normal{};
};

// One State per foot per traversal activation. Reset on change of clip, actor,
// route or skeleton. The caller must use the route collision mask and must
// return only valid, stationary support hits (no moving-platform prediction).
template<class FindSupport>
[[nodiscard]] bool Apply(Scene::Skeleton3DComponent& skeleton, const Scene::ObjectWorldFrame& root,
    const Chain& leg, State& state, std::optional<Window> stance, double sample,
    Scene::Entity support, bool enabled, FindSupport&& findSupport) {
    // Preserve a negative latch for a captured window. Otherwise a single
    // missed probe could record the (already sliding) authored toe as a new
    // anchor on the next frame. Before acquisition, missing contact is normal.
    const bool withinPlant = !std::isfinite(sample) ||
        (sample >= state.window.begin && sample <= state.window.end);
    const bool samePlant = state.previousSample &&
        (stance ? state.window == *stance : withinPlant);
    if (!samePlant) state = {};
    const auto release = [&]() {
        if (samePlant) state.released = true;
        return false;
    };
    if (state.released || !enabled || !stance || support == Scene::kInvalidEntity ||
        !(sample >= stance->begin && sample <= stance->end) || !std::isfinite(sample) ||
        (samePlant && (sample < *state.previousSample || state.support != support)) ||
        leg.toe >= skeleton.bones.size() ||
        leg.ankle >= skeleton.bones.size() ||
        leg.hip >= skeleton.bones.size() || leg.knee >= skeleton.bones.size() ||
        skeleton.bones[leg.ankle].parentIndex != static_cast<int>(leg.knee) ||
        skeleton.bones[leg.knee].parentIndex != static_cast<int>(leg.hip) ||
        skeleton.bones[leg.toe].parentIndex != static_cast<int>(leg.ankle)) return release();
    Scene::ObjectWorldFrame toe, ankle;
    if (!Scene::TryResolveSkeletonBoneWorldFrame(skeleton,leg.toe,root,toe) ||
        !Scene::TryResolveSkeletonBoneWorldFrame(skeleton,leg.ankle,root,ankle) ||
        !Math::IsFinite(toe.position)) return release();
    constexpr float probeRadius = .12F;
    constexpr float maxCorrection = .34F;
    constexpr float maxSupportDrift = .02F;
    constexpr float maxRegistrationGap = .04F; // allows a small retargeted toe-to-sole offset
    const bool continuing = samePlant;
    const auto anchor = continuing ? state.anchor : toe.position;
    const auto hit = findSupport(anchor + Math::Vector3{0,probeRadius,0},2 * probeRadius);
    if (!hit || hit->entity != support || !Math::IsFinite(hit->position) ||
        !Math::IsFinite(hit->normal) || hit->normal.y < .97F ||
        Math::LengthSquared(hit->position-anchor) > maxRegistrationGap*maxRegistrationGap) return release();
    // Record the measured surface independently of the authored toe offset.
    // If the floor changes underneath, unlock instead of chasing it.
    if (continuing && std::abs(hit->position.y - state.surfaceY) > maxSupportDrift)
        return release();
    if (Math::LengthSquared(anchor-toe.position) > maxCorrection*maxCorrection)
        return release();
    if (continuing) {
        const std::array locks{PoseContact::Lock{leg.hip,leg.knee,leg.ankle,
            ankle.position + (anchor-toe.position),ankle.rotation}};
        if (!PoseContact::Apply(skeleton,root,locks,1.F)) return release();
    }
    state = {*stance,anchor,sample,continuing ? state.surfaceY : hit->position.y,support};
    return true;
}
} // namespace AE::Core::TraversalFootContact
