// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "key_code.h"
#include "mouse_button.h"

namespace AE::Window {
inline constexpr int ToGlfwKey(const Input::KeyCode key) noexcept {
    using Input::KeyCode;
    const int value = static_cast<int>(key);
    if (value >= static_cast<int>(KeyCode::A) && value <= static_cast<int>(KeyCode::Z)) {
        return GLFW_KEY_A + value - static_cast<int>(KeyCode::A);
    }
    if (value >= static_cast<int>(KeyCode::Num0) && value <= static_cast<int>(KeyCode::Num9)) {
        return GLFW_KEY_0 + value - static_cast<int>(KeyCode::Num0);
    }
    if (value >= static_cast<int>(KeyCode::F1) && value <= static_cast<int>(KeyCode::F12)) {
        return GLFW_KEY_F1 + value - static_cast<int>(KeyCode::F1);
    }
    switch (key) {
    case KeyCode::Up: return GLFW_KEY_UP;
    case KeyCode::Down: return GLFW_KEY_DOWN;
    case KeyCode::Left: return GLFW_KEY_LEFT;
    case KeyCode::Right: return GLFW_KEY_RIGHT;
    case KeyCode::Space: return GLFW_KEY_SPACE;
    case KeyCode::Enter: return GLFW_KEY_ENTER;
    case KeyCode::Escape: return GLFW_KEY_ESCAPE;
    case KeyCode::Tab: return GLFW_KEY_TAB;
    case KeyCode::Backspace: return GLFW_KEY_BACKSPACE;
    case KeyCode::LeftShift: return GLFW_KEY_LEFT_SHIFT;
    case KeyCode::RightShift: return GLFW_KEY_RIGHT_SHIFT;
    case KeyCode::LeftCtrl: return GLFW_KEY_LEFT_CONTROL;
    case KeyCode::RightCtrl: return GLFW_KEY_RIGHT_CONTROL;
    case KeyCode::LeftAlt: return GLFW_KEY_LEFT_ALT;
    case KeyCode::RightAlt: return GLFW_KEY_RIGHT_ALT;
    default: return GLFW_KEY_UNKNOWN;
    }
}

inline constexpr int ToGlfwMouseButton(const Input::MouseButton button) noexcept {
    switch (button) {
    case Input::MouseButton::Left: return GLFW_MOUSE_BUTTON_LEFT;
    case Input::MouseButton::Right: return GLFW_MOUSE_BUTTON_RIGHT;
    case Input::MouseButton::Middle: return GLFW_MOUSE_BUTTON_MIDDLE;
    default: return -1;
    }
}

} // namespace AE::Window
