// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "entity.h"
#include "i_mobile_input_system.h"
#include "rect.h"
#include "ui_virtual_control_component.h"

namespace AE::UI {

/// One eligible control in front-to-back order. rect is the actual layout; clip is the
/// visible part of the containing viewport/scroll areas. Every rectangle and contact uses UI coordinates.
struct VirtualContactTarget {
    Scene::Entity entity = Scene::kInvalidEntity;
    Scene::VirtualControlKind kind = Scene::VirtualControlKind::Button;
    Scene::VirtualButtonShape shape = Scene::VirtualButtonShape::Circle;
    Math::Rect rect{};
    Math::Rect clip{};
    float deadzone = 0.12F;
    float lookSensitivity = 1.0F;
    bool invertX = false;
    bool invertY = false;
    bool blueprintOnly = false;
};

struct VirtualContactOutput {
    Scene::Entity entity = Scene::kInvalidEntity;
    std::uint64_t contact = 0U;
    Math::Vector2 axes{};
    Math::Vector2 look{};
    bool held = false;
    bool pulse = false;
    bool blueprintOnly = false;
};

/// Bounded routing state, one ID per widget and one widget per ID. A touch begun outside a
/// target or while inactive never retargets. Reorder and release are resolved by stable ID.
/// The tick that acquires a camera contact produces no motion.
class VirtualContacts final {
public:
    std::span<const VirtualContactOutput> Update(
        std::span<const VirtualContactTarget> targets,
        const Input::MobileInputSnapshot& current,
        const Input::MobileInputSnapshot& previous, bool active);
    void Reset() noexcept;

private:
    struct Capture {
        Scene::Entity entity = Scene::kInvalidEntity;
        std::uint64_t contact = 0U;
        Math::Vector2 position{};
    };
    std::array<Capture, Input::kMaximumTouchCount> m_captures{};
    std::array<VirtualContactOutput, Input::kMaximumTouchCount> m_output{};
};

} // namespace AE::UI
