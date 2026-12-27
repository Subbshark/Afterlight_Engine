// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <chrono>
#include <array>
#include <string_view>
#if defined(__ANDROID__)
#include <android_glfw.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#endif

namespace AE::Editor {

/// Use the compositor's active period, including refresh-mode changes. Never wait
/// on a fence or count a frame-start timestamp as an actual presentation.
class EditorDisplayTiming final {
public:
    float RefreshHz() const { return m_refreshHz; }
    double PresentMs() const { return m_presentMs; }
    unsigned PresentCount() const { return m_presentCount; }

    void Poll([[maybe_unused]] bool measuring) {
#if defined(__ANDROID__)
        const auto now = std::chrono::steady_clock::now();
        if (!measuring && !m_enabled && now < m_nextCheck) return;
        const auto display = eglGetCurrentDisplay();
        const auto surface = eglGetCurrentSurface(EGL_DRAW);
        if (display != m_display || surface != m_surface) {
            *this = {};
            m_display = display;
            m_surface = surface;
            if (display == EGL_NO_DISPLAY || surface == EGL_NO_SURFACE) return;
            const char* extensions = eglQueryString(display, EGL_EXTENSIONS);
            if (!extensions || std::string_view(extensions).find("EGL_ANDROID_get_frame_timestamps") ==
                                   std::string_view::npos) {
                if (const auto* mode = glfwGetVideoMode(glfwGetPrimaryMonitor())) {
                    m_refreshHz = static_cast<float>(mode->refreshRate);
                }
                m_nextCheck = now + std::chrono::milliseconds(500);
                return;
            }
            const auto supports = reinterpret_cast<PFNEGLGETCOMPOSITORTIMINGSUPPORTEDANDROIDPROC>(
                eglGetProcAddress("eglGetCompositorTimingSupportedANDROID"));
            if (supports && supports(display, surface, EGL_COMPOSITE_INTERVAL_ANDROID)) {
                m_timing = reinterpret_cast<PFNEGLGETCOMPOSITORTIMINGANDROIDPROC>(
                    eglGetProcAddress("eglGetCompositorTimingANDROID"));
            }
            const auto stamps = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC>(
                eglGetProcAddress("eglGetFrameTimestampSupportedANDROID"));
            if (stamps && stamps(display, surface, EGL_DISPLAY_PRESENT_TIME_ANDROID)) {
                m_id = reinterpret_cast<PFNEGLGETNEXTFRAMEIDANDROIDPROC>(eglGetProcAddress("eglGetNextFrameIdANDROID"));
                m_read = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSANDROIDPROC>(
                    eglGetProcAddress("eglGetFrameTimestampsANDROID"));
            }
        }
        if (now >= m_nextCheck) {
            m_nextCheck = now + std::chrono::milliseconds(500);
            const EGLint name = EGL_COMPOSITE_INTERVAL_ANDROID;
            EGLnsecsANDROID ns{};
            if (m_timing && m_timing(display, surface, 1, &name, &ns) && ns > 0) {
                m_refreshHz = static_cast<float>(1.0e9 / static_cast<double>(ns));
            } else if (const auto* mode = glfwGetVideoMode(glfwGetPrimaryMonitor())) {
                m_refreshHz = static_cast<float>(mode->refreshRate);
            }
        }
        m_presentMs = 0;
        m_presentCount = 0;
        if (!m_id || !m_read) return;
        if (!measuring) {
            if (m_enabled && m_ownsEnable) eglSurfaceAttrib(display, surface, EGL_TIMESTAMPS_ANDROID, EGL_FALSE);
            m_enabled = false;
            m_count = m_first = 0;
            m_last = 0;
            return;
        }
        if (!m_enabled) {
            EGLint enabled = EGL_FALSE;
            const bool queried = eglQuerySurface(display, surface, EGL_TIMESTAMPS_ANDROID, &enabled);
            m_ownsEnable = enabled != EGL_TRUE;
            if (!queried || (m_ownsEnable && !eglSurfaceAttrib(display, surface, EGL_TIMESTAMPS_ANDROID, EGL_TRUE))) {
                m_read = nullptr; // Do not retry an unsupported operation every frame.
                return;
            }
            m_enabled = true;
        }
        while (m_count > 0) {
            EGLnsecsANDROID stamp{};
            const EGLint name = EGL_DISPLAY_PRESENT_TIME_ANDROID;
            const bool ok = m_read(display, surface, m_ids[m_first], 1, &name, &stamp);
            if (ok && stamp == EGL_TIMESTAMP_PENDING_ANDROID && m_count < m_ids.size()) break;
            m_first = (m_first + 1) % m_ids.size();
            --m_count;
            if (ok && stamp > m_last) {
                if (m_last > 0) {
                    m_presentMs += static_cast<double>(stamp - m_last) / 1.0e6;
                    ++m_presentCount;
                }
                m_last = stamp;
            }
        }
        EGLuint64KHR id{};
        if (m_id(display, surface, &id)) {
            m_ids[(m_first + m_count) % m_ids.size()] = id;
            ++m_count;
        }
#endif
    }

private:
    float m_refreshHz = 0;
    double m_presentMs = 0;
    unsigned m_presentCount = 0;
#if defined(__ANDROID__)
    EGLDisplay m_display = EGL_NO_DISPLAY;
    EGLSurface m_surface = EGL_NO_SURFACE;
    std::chrono::steady_clock::time_point m_nextCheck{};
    PFNEGLGETCOMPOSITORTIMINGANDROIDPROC m_timing = nullptr;
    PFNEGLGETNEXTFRAMEIDANDROIDPROC m_id = nullptr;
    PFNEGLGETFRAMETIMESTAMPSANDROIDPROC m_read = nullptr;
    std::array<EGLuint64KHR, 16> m_ids{};
    std::size_t m_count = 0, m_first = 0;
    EGLnsecsANDROID m_last = 0;
    bool m_enabled = false, m_ownsEnable = false;
#endif
};

} // namespace AE::Editor
