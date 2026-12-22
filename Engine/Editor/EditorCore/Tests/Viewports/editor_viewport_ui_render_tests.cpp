// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "event_system.h"
#include "prism/GlBackend.h"
#include "window_manager.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>

namespace AE::Editor::Tests {
namespace {

TEST(EditorViewportUi, RetainedOverlayMatchesFullRedraw) {
    Events::EventSystem events;
    Window::WindowDesc desc;
    desc.title = "Viewport UI regression";
    desc.width = desc.height = 64;
    desc.glVersionMajor = 3;
    desc.glVersionMinor = 3;
    Window::WindowManager window(events, desc);
    if (!window.IsValid()) {
        GTEST_SKIP() << "A GL display is required for the viewport UI test";
    }
    const auto loader = [](const char* name) { return reinterpret_cast<void*>(glfwGetProcAddress(name)); };
    auto retained = prism::GlBackend::create(loader, {}, false);
    auto reference = prism::GlBackend::create(loader, {}, false);
    ASSERT_TRUE(retained && reference);
    prism::RecordingCanvas canvas;
    std::array<std::uint32_t, 16> icon{};
    icon.fill(0xFF00FF00U);
    for (int frame = 0; frame < 16; ++frame) {
        SCOPED_TRACE(frame);
        const float scale = frame < 8 ? 1.0F : 1.25F;
        retained->setPixelScale(scale);
        reference->setPixelScale(scale);
        canvas.resize(frame < 9 ? 200 : 236, 120);
        canvas.beginFrame();
        canvas.clear(prism::Color(20, 21, 22));
        canvas.fillRect({0, 0, 200, 120}, prism::Color(30, 40, 50));
        // Move each divider in and back out, keeping the backing texture
        // fixed. The edges cross translucent geometry at fractional DPI.
        const float width = frame == 12 ? 95.0F : 144.0F;
        const float height = frame == 14 ? 72.0F : 96.0F;
        canvas.fillRaw({32, 10, width, height}, 0U);
        if (frame == 7) {
            icon[3] ^= 0x00FFFFFFU;
        }
        canvas.pushClip({0, 0, 32, 120});
        canvas.blitBlend(icon.data(), 4, 4, 4, {6, 30, 16, 16});
        // Cross multiple retained blocks inside a clip with a mutable image.
        for (int row = 0; row < 72; ++row) {
            canvas.fillCircle({22, 2.0F + 2.0F * static_cast<float>(row)}, 1, prism::Color(100, 80, 160));
        }
        canvas.popClip();
        canvas.pushClip({32, 10, frame == 5 ? 90.0F : width, height});
        canvas.fillCircle({frame < 2 ? 54.0F : 78.0F, 80}, 16, prism::Color(90, 130, 255, 170));
        if (frame != 4) {
            canvas.fillRect({66, 40, frame == 3 ? 48.0F : 92.0F, 78}, prism::Color(255, 255, 255, 64));
        }
        canvas.popClip();
        if (frame == 10) {
            retained->resize(8, 8); // Same list after replacing its backing texture.
        }
        retained->submit(canvas.list());
        reference->resize(8, 8);
        reference->submit(canvas.list());
        const auto a = retained->readback();
        const auto b = reference->readback();
        ASSERT_TRUE(a && b);
        ASSERT_EQ(a.width, b.width);
        ASSERT_EQ(a.height, b.height);
        for (int y = 0; y < a.height; ++y) {
            const auto* row = a.data + y * a.stride;
            ASSERT_TRUE(std::equal(row, row + a.width, b.data + y * b.stride)) << "row " << y;
        }
        if (frame == 1 || frame == 11) {
            EXPECT_EQ(retained->lastDrawCalls(), 0U);
        } else if (frame == 2 || frame == 3 || frame == 4 || frame == 7) {
            EXPECT_LT(retained->lastDrawCalls(), reference->lastDrawCalls());
        }
    }
}

} // namespace
} // namespace AE::Editor::Tests
