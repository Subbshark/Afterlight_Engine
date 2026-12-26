// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <cmath>
#include <cstdint>
#include <string>

#include "asset_guid.h"

namespace AE::Scene {

enum class VirtualControlKind : std::uint8_t { Joystick, Button, LookRegion };
enum class VirtualButtonShape : std::uint8_t { Circle, RoundedRectangle, CustomImage };

/// Authored settings only. Geometry comes from UIImageComponent and UIAnchorComponent.
struct UIVirtualControlComponent final {
    VirtualControlKind kind = VirtualControlKind::Button;
    VirtualButtonShape shape = VirtualButtonShape::Circle;
    std::string action = "Jump";
    std::string verticalAction;
    float deadzone = 0.12F;
    float lookSensitivity = 1.0F;
    bool enabled = true;
    bool invertX = false;
    bool invertY = false;
    bool blueprintOnly = false;
    bool showActionLabel = true;
    Asset::AssetGuid normalImage = Asset::kInvalidAssetGuid;
    Asset::AssetGuid pressedImage = Asset::kInvalidAssetGuid;
};

[[nodiscard]] inline bool IsUIVirtualControlComponentValid(const UIVirtualControlComponent& control) noexcept {
    return control.kind <= VirtualControlKind::LookRegion && control.shape <= VirtualButtonShape::CustomImage &&
           control.action.size() <= 128U && control.verticalAction.size() <= 128U &&
           !control.action.contains('\0') && !control.verticalAction.contains('\0') &&
           std::isfinite(control.deadzone) && control.deadzone >= 0.0F && control.deadzone <= 0.95F &&
           std::isfinite(control.lookSensitivity) && control.lookSensitivity >= 0.05F && control.lookSensitivity <= 8.0F;
}

} // namespace AE::Scene
