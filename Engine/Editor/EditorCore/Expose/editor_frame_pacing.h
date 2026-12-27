// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <chrono>

namespace AE::Editor {

// The Android looper returns early for input and lifecycle events. A finite
// timeout keeps background imports, file changes and UI timers progressing.
inline constexpr int kEditorIdleWaitMs = 100;

class EditorThermalPacing final {
public:
    using Clock = std::chrono::steady_clock;

    // Android AThermalStatus values. Unknown status and normal operation
    // leave pacing to the display driver. Play uses the project's own settings.
    [[nodiscard]] Clock::time_point NextFrame(Clock::time_point now, bool editing, int status) {
        const int fps = !editing || status < 2 ? 0 : status == 2 ? 60 : status == 3 ? 30 : 15;
        if (fps == 0 || fps != m_fps) {
            m_fps = fps;
            m_previous = now;
            return now;
        }
        const auto interval = std::chrono::nanoseconds(1'000'000'000 / fps);
        const auto deadline = m_previous + interval;
        // Never queue a burst of catch-up frames after a pause or a slow draw.
        m_previous = now > deadline ? now : deadline;
        return m_previous;
    }

private:
    Clock::time_point m_previous{};
    int m_fps = 0;
};

} // namespace AE::Editor
