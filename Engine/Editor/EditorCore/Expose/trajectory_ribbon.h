// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "animation_graph_component.h"

#include <functional>
#include <optional>
#include <vector>

namespace AE::Editor {

struct TrajectoryFloorHit {
    Math::Vector3 point;
    Math::Vector3 normal;
};

struct TrajectoryRibbonTriangle {
    Math::Vector3 a,b,c,color;
};

using TrajectoryFloorProbe = std::function<std::optional<TrajectoryFloorHit>(Math::Vector3)>;

// Append only world geometry. The path and the scored query remain untouched.
void AppendTrajectoryRibbon(const AE::Scene::SwingFloorOverlay& path,
                            const TrajectoryFloorProbe& probe, std::vector<TrajectoryRibbonTriangle>& triangles);

} // namespace AE::Editor
