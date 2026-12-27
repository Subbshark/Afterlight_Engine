// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "ui_virtual_contacts.h"

#include <algorithm>
#include <cmath>

namespace AE::UI {
namespace {
using Scene::VirtualControlKind;
using Scene::VirtualButtonShape;

[[nodiscard]] bool Finite(Math::Vector2 value) noexcept {
    return std::isfinite(value.x) && std::isfinite(value.y);
}

[[nodiscard]] bool ValidRect(const Math::Rect& rect) noexcept {
    return Finite(rect.position) && Finite(rect.size) && rect.size.x > 0.0F && rect.size.y > 0.0F;
}

[[nodiscard]] bool ContainsHalfOpen(const Math::Rect& rect, Math::Vector2 at) noexcept {
    return at.x >= rect.position.x && at.y >= rect.position.y &&
           at.x - rect.position.x < rect.size.x && at.y - rect.position.y < rect.size.y;
}

[[nodiscard]] Math::Vector2 NormalizedOffset(const Math::Rect& rect, Math::Vector2 at) noexcept {
    const float radius = std::min(rect.size.x, rect.size.y) * 0.5F;
    if (radius < 0.5F) return {};
    return {(at.x - rect.position.x - rect.size.x * 0.5F) / radius,
            (at.y - rect.position.y - rect.size.y * 0.5F) / radius};
}

[[nodiscard]] bool CanCapture(const VirtualContactTarget& target, Math::Vector2 at) noexcept {
    if (!ValidRect(target.rect) || !ValidRect(target.clip) || !ContainsHalfOpen(target.rect, at) || !ContainsHalfOpen(target.clip, at)) return false;
    if (target.kind == VirtualControlKind::Joystick ||
        (target.kind == VirtualControlKind::Button && target.shape == VirtualButtonShape::Circle)) {
        const Math::Vector2 offset = NormalizedOffset(target.rect, at);
        return std::min(target.rect.size.x, target.rect.size.y) >= 1.0F && std::hypot(offset.x, offset.y) <= 1.0F;
    }
    return true;
}

[[nodiscard]] const Input::TouchPointState* FindTouch(const Input::MobileInputSnapshot& snapshot, std::uint64_t id) {
    const auto found = std::ranges::find_if(snapshot.touches, [id](const Input::TouchPointState& point) {
        return id != 0U && point.active && point.identifier == id && Finite(point.position);
    });
    return found == snapshot.touches.end() ? nullptr : &*found;
}
} // namespace

void VirtualContacts::Reset() noexcept {
    m_captures.fill({});
    m_output.fill({});
}

std::span<const VirtualContactOutput> VirtualContacts::Update(
    std::span<const VirtualContactTarget> targets,
    const Input::MobileInputSnapshot& current,
    const Input::MobileInputSnapshot& previous, const bool active) {
    if (!active || targets.empty()) {
        Reset();
        return {};
    }
    // Release missing or no-longer-visible targets before admitting any new contacts.
    for (auto& capture : m_captures) {
        if (capture.contact == 0U) continue;
        const auto target = std::ranges::find(targets, capture.entity, &VirtualContactTarget::entity);
        if (!FindTouch(current, capture.contact) || target == targets.end() || !ValidRect(target->rect) || !ValidRect(target->clip)) {
            capture = {};
        }
    }

    std::size_t count = 0U;
    for (const auto& point : current.touches) {
        const auto emitted = std::span(m_output).first(count);
        if (!point.active || point.identifier == 0U || !Finite(point.position) ||
            std::ranges::find(emitted, point.identifier, &VirtualContactOutput::contact) != emitted.end()) {
            continue;
        }
        auto capture = std::ranges::find(m_captures, point.identifier, &Capture::contact);
        auto target = targets.end();
        bool acquired = false;
        if (capture != m_captures.end()) {
            target = std::ranges::find(targets, capture->entity, &VirtualContactTarget::entity);
        } else if (!FindTouch(previous, point.identifier)) {
            // A visible control wins over an invisible look region, even if the region draws later.
            for (const bool look : {false, true}) {
                target = std::ranges::find_if(targets, [&](const VirtualContactTarget& candidate) {
                    return candidate.entity != Scene::kInvalidEntity &&
                           (candidate.kind == VirtualControlKind::LookRegion) == look &&
                           CanCapture(candidate, point.position);
                });
                if (target != targets.end()) break;
            }
            if (target != targets.end() &&
                std::ranges::find(m_captures, target->entity, &Capture::entity) == m_captures.end()) {
                capture = std::ranges::find(m_captures, 0U, &Capture::contact);
                if (capture != m_captures.end()) {
                    *capture = {target->entity, point.identifier, point.position};
                    acquired = true;
                }
            }
        }
        if (capture == m_captures.end() || target == targets.end()) continue;

        VirtualContactOutput result{};
        result.entity = target->entity;
        result.contact = point.identifier;
        result.held = true;
        result.blueprintOnly = target->blueprintOnly;
        const float signX = target->invertX ? -1.0F : 1.0F;
        const float signY = target->invertY ? -1.0F : 1.0F;
        if (target->kind == VirtualControlKind::Joystick) {
            const Math::Vector2 offset = NormalizedOffset(target->rect, point.position);
            const float length = std::hypot(offset.x, offset.y);
            const float deadzone = std::isfinite(target->deadzone) ? std::clamp(target->deadzone, 0.0F, 0.95F) : 0.12F;
            if (std::isfinite(length) && length > deadzone) {
                const float scale = ((std::min(1.0F, length) - deadzone) / (1.0F - deadzone)) / length;
                result.axes = {offset.x * scale * signX, -offset.y * scale * signY};
            }
        } else if (target->kind == VirtualControlKind::LookRegion && !acquired) {
            const float sensitivity = std::isfinite(target->lookSensitivity) ? std::clamp(target->lookSensitivity, 0.05F, 8.0F) : 1.0F;
            const Math::Vector2 delta = point.position - capture->position;
            if (Finite(delta)) {
                result.look = {std::clamp(delta.x, -240.0F, 240.0F) * signX * sensitivity,
                               std::clamp(delta.y, -240.0F, 240.0F) * signY * sensitivity};
            }
        }
        capture->position = point.position;
        m_output[count++] = result;
    }
    // Resolve taps only after held controls. A short touch is a button edge, not axis motion
    // or camera drag, and cannot override a button already held by a different finger.
    for (const auto& tap : current.completedTaps) {
        if (count >= m_output.size()) break;
        if (!tap.active || tap.identifier == 0U || !Finite(tap.position)) continue;
        const auto target = std::ranges::find_if(targets, [&](const VirtualContactTarget& candidate) {
            return candidate.kind != VirtualControlKind::LookRegion && CanCapture(candidate, tap.position);
        });
        if (target == targets.end() || target->kind != VirtualControlKind::Button ||
            std::ranges::find(m_captures, target->entity, &Capture::entity) != m_captures.end()) continue;
        m_output[count++] = {target->entity, tap.identifier, {}, {}, false, true, false};
    }
    return std::span(m_output).first(count);
}

} // namespace AE::UI
