// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "vector3.h"
#include "animation_external_node.h"

#include <array>

#include <cstdint>
#include <optional>
#include <string>

namespace AE::Editor {

/// Current posed bone positions; distinct from the draggable requested target.
struct EditorAnimationTargetGuide final {
    std::array<std::optional<Math::Vector3>,3> points;
    std::vector<Scene::AnimationGuideLine> lines;
    std::string label;
    std::optional<Math::Vector3> rotationPivot;
    bool rotationOnly = false;
    std::optional<Math::Vector3> sphereRadii; // A sphere in skeleton space, transformed by the preview scale.
};

struct EditorRigJointGuide final {
    Math::Vector3 from, to;
    Scene::AnimationOverlayTone tone{};
};

struct EditorLookAtMarker final {
    std::uint32_t node = 0;
    Math::Vector3 bone;
    Math::Vector3 target;
    bool selected = false;
    bool fixed = true;
    bool drawTarget = true;
};

} // namespace AE::Editor
