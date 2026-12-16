// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "root_route_solver.h"
#include <algorithm>
#include <cmath>

namespace AE::MotionWarping {
bool FitRootRoute(const AeGraphRootRouteRequest& r, float maxScale, AeGraphRootRouteKey* out) noexcept {
    constexpr float verticalTolerance = .001F, minTravel = .02F;
    if (r.structSize < sizeof(r) || !r.authored || !out || r.count < 2 ||
        r.count > AE_GRAPH_MAX_ROOT_ROUTE_KEYS || !(maxScale >= 1.F && maxScale <= 3.F)) return false;
    const auto& first = r.authored[0];
    const auto& last = r.authored[r.count-1];
    if (first.phase != 0.F || last.phase != 1.F) return false;
    const auto forward = [&](const float* p) {
        return (p[0]-first.position[0])*r.forward[0] + (p[2]-first.position[2])*r.forward[2];
    };
    const auto side = [&](const float* p) {
        return -(p[0]-first.position[0])*r.forward[2] + (p[2]-first.position[2])*r.forward[0];
    };
    const float rise = r.landing[1]-r.start[1], rawRise = last.position[1]-first.position[1];
    const float rawForward = forward(last.position);
    if (!(rawRise >= minTravel && rawForward >= minTravel)) return false;
    const float yFit = rise/rawRise;
    const float fFit = ((r.landing[0]-r.start[0])*r.forward[0]+(r.landing[2]-r.start[2])*r.forward[2])/rawForward;
    if (!(yFit >= 1.F/maxScale && yFit <= maxScale && fFit >= 1.F/maxScale && fFit <= maxScale)) return false;
    float phase = -1.F;
    for (uint32_t i=0; i<r.count; ++i) {
        const auto& key = r.authored[i];
        const float y = (key.position[1]-first.position[1])*yFit;
        const float f = forward(key.position)*fFit;
        const float s = side(key.position)-key.phase*side(last.position);
        if (!std::isfinite(f) || !std::isfinite(s) || !std::isfinite(y) || !std::isfinite(key.phase) ||
            key.phase <= phase || y < -verticalTolerance || y > rise+verticalTolerance) return false;
        phase = key.phase;
        out[i] = {phase, {r.start[0]+r.forward[0]*f-r.forward[2]*s, r.start[1]+std::clamp(y,0.F,rise),
                         r.start[2]+r.forward[2]*f+r.forward[0]*s}};
    }
    std::copy_n(r.start,3,out[0].position);
    std::copy_n(r.landing,3,out[r.count-1].position);
    return true;
}
} // namespace AE::MotionWarping
