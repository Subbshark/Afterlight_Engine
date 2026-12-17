// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "prism/Widget.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace AE::Editor {

// UI-thread bridge. The Level shell owns layout and decides when Play can be observed.
// No plugin ABI or plugin function pointer is retained by a PRISM widget.
struct LevelPanelFrame {
    enum class Input { Waiting, Blocked, Live };
    Input input = Input::Waiting;
    prism::Rect viewportPixels{};
};

struct LevelPanel {
    const void* owner = nullptr;
    std::string title;
    prism::Ref<prism::Widget> body;
    bool reveal = true;
    bool shown = false;
    std::vector<prism::Vec2> markers;
    std::function<void(const LevelPanelFrame&, LevelPanel&)> frame;
};

inline auto& LevelPanels() {
    static std::vector<std::shared_ptr<LevelPanel>> panels;
    return panels;
}

} // namespace AE::Editor
