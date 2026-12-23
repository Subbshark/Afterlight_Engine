// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "vector2.h"

namespace AE::Input {

/// One frame of single-pointer input for authored UI only. Native touch contacts and
/// game mouse bindings continue through their own input channels.
struct TouchPointerFrame final {
    Math::Vector2 position{};
    bool down = false;
    bool pressed = false;
};

/// Turns a platform's primary touch into UI pointer frames. The host pumps native events
/// before ticking the engine; retaining both edges prevents a fast tap from disappearing
/// when down and up are dispatched in the same engine frame.
class PrimaryTouchPointer final {
public:
    /// Start from the platform's first contact only, never a secondary finger.
    void Down(const std::int32_t id, const Math::Vector2 position) noexcept {
        if (id < 0 || !IsFinite(position)) return;
        if (m_contactId >= 0) Cancel();
        if (Queue({position, true, true})) {
            m_contactId = id;
            m_position = position;
        }
    }

    void Move(const std::int32_t id, const Math::Vector2 position) noexcept {
        if (m_contactId >= 0 && id == m_contactId && IsFinite(position)) m_position = position;
    }

    void Up(const std::int32_t id, const Math::Vector2 position) noexcept {
        if (m_contactId < 0 || id != m_contactId) return;
        Move(id, position);
        static_cast<void>(Queue({m_position, false, false}));
        m_contactId = -1;
    }

    /// Drop undispatched presses on gesture cancellation or surface/focus loss. A press
    /// already delivered to the UI can't be undone, but an active drag is released.
    void Cancel() noexcept {
        m_count = 0U;
        m_head = 0U;
        m_contactId = -1;
        if (m_deliveredDown) {
            m_pending[0] = {m_position, false, false};
            m_count = 1U;
        }
    }

    [[nodiscard]] std::optional<TouchPointerFrame> NextFrame() noexcept {
        if (m_count > 0U) {
            const TouchPointerFrame frame = m_pending[m_head];
            m_head = (m_head + 1U) % m_pending.size();
            --m_count;
            m_deliveredDown = frame.down;
            return frame;
        }
        if (m_contactId >= 0 && m_deliveredDown) return TouchPointerFrame{m_position, true, false};
        return std::nullopt;
    }

private:
    [[nodiscard]] static bool IsFinite(const Math::Vector2 position) noexcept {
        return std::isfinite(position.x) && std::isfinite(position.y);
    }

    [[nodiscard]] bool Queue(const TouchPointerFrame frame) noexcept {
        if (m_count == m_pending.size()) {
            // A stalled UI must not replay an arbitrarily long backlog of stale presses.
            Cancel();
            return false;
        }
        m_pending[(m_head + m_count) % m_pending.size()] = frame;
        ++m_count;
        return true;
    }

    std::array<TouchPointerFrame, 16U> m_pending{};
    std::size_t m_head = 0U;
    std::size_t m_count = 0U;
    std::int32_t m_contactId = -1;
    Math::Vector2 m_position{};
    bool m_deliveredDown = false;
};

} // namespace AE::Input
