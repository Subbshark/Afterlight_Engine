// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_graph.h"

#include <array>
#include <cstdint>
#include <string_view>

namespace AE::PoseWarping {

struct TerrainFootSettings {
    bool enabled = false;
    float halfLength = .09F, halfWidth = .035F; // foot-local footprint, centred on the calibrated sole
    float maxRise = .13F, maxDrop = .10F;       // world metres (scaled by rig size)
    float maxSlopeDegrees = 32.F, surfaceTolerance = .018F;
};

struct FootPlantSettings {
    std::array<std::array<std::string_view, 3>, 2> legs{};
    std::array<std::array<float, 3>, 2> sole{}; // foot-local metres
    TerrainFootSettings terrain{};
    bool pivotLock = false; // flat ground, authored pivot contacts
    float blendIn = .045F, release = .09F, maxCorrection = .12F, tolerance = .025F;
};

struct FootLock {
    enum class Phase { Swing, Locked, Releasing, WaitForSwing };
    Phase phase = Phase::Swing;
    std::array<float, 3> anchor{}, facing{}, correction{}, lastSolvedSole{};
    float elapsed{};
};
struct TerrainFootLock {
    FootLock::Phase phase{};
    std::uint64_t surface{};
    std::array<float,3> anchor{}, normal{}, facing{}, lastCorrection{};
    std::array<float,3> previousSole{};
    bool hasPreviousSole = false;
    float elapsed{}, lastTilt{}, swingLift{};
};
struct FootPlantState {
    std::array<FootLock, 2> feet{};
    std::array<TerrainFootLock, 2> terrainFeet{};
    std::uint64_t owner{}, skeleton{}, support{};
    std::array<float, 3> position{};
    float scale{}, groundY{};
    std::array<float, 4> bounds{};
};
enum class FootPlantStatus { Disabled, Unavailable, MissingTiming, InvalidRig, Swing, Applied, Releasing, Limited };

[[nodiscard]] bool ValidFootPlantSettings(const FootPlantSettings& settings) noexcept;
[[nodiscard]] FootPlantStatus ApplyFootPlant(AeGraphPose& pose, const FootPlantSettings& settings,
                                              FootPlantState& state, float weight) noexcept;

} // namespace AE::PoseWarping
