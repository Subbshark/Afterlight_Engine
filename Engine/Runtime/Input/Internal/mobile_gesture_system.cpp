// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "mobile_gesture_system.h"

#include <algorithm>

namespace AE::Input {

MobileGestureSystem::MobileGestureSystem(IMobileInputSystem& mobileInput,
                                               const MobileGestureRecognizerConfig config) noexcept
    : m_mobileInput(mobileInput), m_recognizer(config) {}

void MobileGestureSystem::Update(const float frameDeltaSeconds) {
    UpdateExcluding(frameDeltaSeconds, {});
}

void MobileGestureSystem::UpdateExcluding(const float frameDeltaSeconds, std::span<const std::uint64_t> contacts) {
    auto snapshot = m_mobileInput.GetSnapshot();
    for (auto& touch : snapshot.touches) {
        if (touch.active && std::ranges::find(contacts, touch.identifier) != contacts.end()) touch = {};
    }
    m_lastReport = m_recognizer.ConsumeSnapshot(snapshot, frameDeltaSeconds);
}

MobileGestureReport MobileGestureSystem::GetLastReport() const noexcept {
    return m_lastReport;
}

void MobileGestureSystem::Reset() noexcept {
    m_recognizer.Reset();
    m_lastReport = MobileGestureReport{};
}

} // namespace AE::Input
