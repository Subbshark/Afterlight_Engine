// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "mobile_gesture_recognizer.h"

#include <span>

namespace AE::Input {

/// EngineServices boundary for bounded mobile gesture classification. The service borrows the
/// caller-owned mobile snapshot service, retains only the latest copied report and recognizer state,
/// and never owns platform callbacks, lifecycle, touch polling, or ECS state.
class IMobileGestureSystem {
public:
    virtual ~IMobileGestureSystem() = default;

    /// Consumes the mobile service's current copied snapshot once for the frame. Must run after
    /// IMobileInputSystem::Update() on the main thread.
    virtual void Update(float frameDeltaSeconds) = 0;
    /// Touch controls own these contacts; do not classify them as taps, swipes or pinches.
    virtual void UpdateExcluding(float frameDeltaSeconds, std::span<const std::uint64_t> contacts) {
        static_cast<void>(contacts);
        Update(frameDeltaSeconds);
    }
    [[nodiscard]] virtual MobileGestureReport GetLastReport() const noexcept = 0;
    virtual void Reset() noexcept = 0;
};

} // namespace AE::Input
