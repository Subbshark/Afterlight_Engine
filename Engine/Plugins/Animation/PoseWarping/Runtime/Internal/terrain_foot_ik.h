// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "leg_ik.h"
#include <numbers>
#include <optional>

namespace AE::PoseWarping::TerrainIK {
using namespace LegIK;

struct Support {
    Vector point, normal;
    std::uint64_t surface;
};

inline std::optional<Support> Cast(const AeGraphFootContact& f, Vector p, float up, float down) noexcept {
    const float from[]{p.x,p.y+up,p.z};
    AeGraphTerrainHit hit{};
    if (!f.terrainDown(f.terrainContext, from, up+down, &hit)) return {};
    Vector point{hit.position[0],hit.position[1],hit.position[2]};
    Vector normal{hit.normal[0],hit.normal[1],hit.normal[2]};
    if (!Finite(point) || !Normalize(normal) || std::abs(point.x-p.x)>kEpsilon ||
        std::abs(point.z-p.z)>kEpsilon || point.y>p.y+up+kEpsilon || point.y<p.y-down-kEpsilon)
        return {};
    return Support{point,normal,hit.surface};
}

// Sample independent heel, toe and side support. Never invent a sole plane
// across a step edge, neighbouring collider, gap, or near-vertical wall.
inline std::optional<Support> Footprint(const AeGraphFootContact& f, const TerrainFootSettings& s,
        Vector centre, Vector heading, float footScale) noexcept {
    const float up = s.maxRise*f.scale, down = s.maxDrop*f.scale;
    const float minY = std::cos(s.maxSlopeDegrees * std::numbers::pi_v<float>/180.F);
    auto middle = Cast(f,centre,up,down);
    if (!middle || middle->normal.y < minY) return {};
    const auto forward = heading * (s.halfLength*footScale);
    const Vector side{heading.z*s.halfWidth*footScale,0.F,-heading.x*s.halfWidth*footScale};
    for (const auto offset : {forward, forward * -1.F, side, side * -1.F}) {
        const auto hit = Cast(f,centre+offset,up,down);
        if (!hit || hit->surface != middle->surface || hit->normal.y < minY ||
            Dot(hit->normal,middle->normal) < .94F ||
            std::abs(Dot(hit->point-middle->point,middle->normal)) > s.surfaceTolerance*f.scale)
            return {};
    }
    return middle;
}

inline Quaternion Partial(Quaternion q, float weight) noexcept {
    const float sign = q.w < 0 ? -1.F : 1.F;
    Quaternion r{q.x*sign*weight,q.y*sign*weight,q.z*sign*weight,1.F - weight + q.w*sign*weight};
    if (!Normalize(r)) return {};
    return r;
}
}
