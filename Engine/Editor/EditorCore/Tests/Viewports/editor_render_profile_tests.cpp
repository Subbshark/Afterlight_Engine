// Copyright (c) 2026 Westward Studio. All Rights Reserved.
// Repeatable component measurements on a real GL context. No system-wide FPS claims.
// Run with --gtest_filter=EditorRenderProfile.* under Xvfb or a local GL display.
#include "event_system.h"
#include "window_manager.h"
#include "gl_render_device.h"
#include "renderer_3d.h"
#include "asset_bundle.h"
#include "asset_database.h"
#include "asset_manager.h"
#include "file_system.h"
#include "memory_manager.h"
#include "camera_system.h"
#include "light_system.h"
#include "mesh_renderer.h"
#include "render_system.h"
#include "shader_manager.h"
#include "camera_component.h"
#include "light_component.h"
#include "primitive_mesh_component.h"
#include "transform_component.h"
#include "world_transform_component.h"
#include "entity_manager.h"
#include "scene_graph.h"
#include "thread_pool.h"
#include "prism/GlBackend.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <thread>

namespace AE::Render::Tests {
namespace {

struct UiTransfers {
    std::size_t bytes = 0;
    std::size_t allocations = 0;
    std::size_t blits = 0;
};
thread_local UiTransfers uploads;

// Observe the backend's real buffer calls. Never install a hook in a production context.
using Allocate = void (*)(unsigned, std::ptrdiff_t, const void*, unsigned);
using Update = void (*)(unsigned, std::ptrdiff_t, std::ptrdiff_t, const void*);
using Blit = void (*)(int, int, int, int, int, int, int, int, unsigned, unsigned);
thread_local Blit blitFramebuffer = nullptr;
thread_local Allocate allocateBuffer = nullptr;
thread_local Update updateBuffer = nullptr;

void AllocateStorage(unsigned target, std::ptrdiff_t bytes, const void* data, unsigned usage) {
    ++uploads.allocations;
    if (data) uploads.bytes += static_cast<std::size_t>(bytes);
    allocateBuffer(target, bytes, data, usage);
}

void UpdateStorage(unsigned target, std::ptrdiff_t offset, std::ptrdiff_t bytes, const void* data) {
    uploads.bytes += static_cast<std::size_t>(bytes);
    updateBuffer(target, offset, bytes, data);
}

void BlitFramebuffer(int srcX0, int srcY0, int srcX1, int srcY1,
                     int dstX0, int dstY0, int dstX1, int dstY1, unsigned mask, unsigned filter) {
    ++uploads.blits;
    blitFramebuffer(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);
}

void* LoadUi(const char* name) {
    auto* proc = reinterpret_cast<void*>(glfwGetProcAddress(name));
    if (proc && std::string_view(name) == "glBlitFramebuffer") {
        blitFramebuffer = reinterpret_cast<Blit>(proc);
        return reinterpret_cast<void*>(&BlitFramebuffer);
    }
    if (proc && std::string_view(name) == "glBufferData") {
        allocateBuffer = reinterpret_cast<Allocate>(proc);
        return reinterpret_cast<void*>(&AllocateStorage);
    }
    if (proc && std::string_view(name) == "glBufferSubData") {
        updateBuffer = reinterpret_cast<Update>(proc);
        return reinterpret_cast<void*>(&UpdateStorage);
    }
    return proc;
}

struct Work {
    std::size_t draws;
    std::size_t passes;
    std::size_t transformBytes = 0;
    std::size_t reusedBytes = 0;
    std::size_t directionalBatches = 0;
};

// Serialise between samples ONLY in the benchmark. The CPU interval excludes
// query retrieval. GPU elapsed includes possible bubbles during CPU submission.
template<class Frame>
void Sample(const char* name, Frame frame) {
    using Clock = std::chrono::steady_clock;
    using Query = void (*)(int, unsigned*);
    using Get = void (*)(unsigned, unsigned, std::uint64_t*);
    auto gen = reinterpret_cast<Query>(LoadUi("glGenQueries"));
    auto destroy = reinterpret_cast<void (*)(int, const unsigned*)>(LoadUi("glDeleteQueries"));
    auto begin = reinterpret_cast<void (*)(unsigned, unsigned)>(LoadUi("glBeginQuery"));
    auto end = reinterpret_cast<void (*)(unsigned)>(LoadUi("glEndQuery"));
    auto get = reinterpret_cast<Get>(LoadUi("glGetQueryObjectui64v"));
    auto finish = reinterpret_cast<void (*)()>(LoadUi("glFinish"));
    ASSERT_TRUE(gen && destroy && begin && end && get && finish);
    unsigned query = 0;
    gen(1, &query);
    for (int i = 0; i < 5; ++i) frame(i);
    finish();
    uploads = {};
    std::array<double, 31> cpu{}, gpu{};
    Work total{};
    for (std::size_t i = 0; i < cpu.size(); ++i) {
        constexpr unsigned elapsed = 0x88BF; // GL_TIME_ELAPSED
        begin(elapsed, query);
        const auto start = Clock::now();
        const Work work = frame(static_cast<int>(i));
        cpu[i] = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        end(elapsed);
        std::uint64_t ns = 0;
        get(query, 0x8866, &ns); // GL_QUERY_RESULT
        gpu[i] = static_cast<double>(ns) / 1.0e6;
        total.draws += work.draws;
        total.passes += work.passes;
        total.transformBytes += work.transformBytes;
        total.reusedBytes += work.reusedBytes;
        total.directionalBatches += work.directionalBatches;
    }
    destroy(1, &query);
    std::sort(cpu.begin(), cpu.end());
    std::sort(gpu.begin(), gpu.end());
    std::printf("AE_PROFILE %s n=31 cpu_ms=%.4f/%.4f gl_ms=%.4f/%.4f draws=%zu passes=%zu ui_bytes=%zu ui_storage=%zu ui_blits=%zu\n",
                name, cpu[15], cpu[29], gpu[15], gpu[29], total.draws, total.passes,
                uploads.bytes, uploads.allocations, uploads.blits);
    if (total.transformBytes || total.reusedBytes) {
        std::printf("AE_INSTANCES %s ssbo_upload=%zu ssbo_reuse=%zu directional_batches=%zu\n",
                    name, total.transformBytes, total.reusedBytes, total.directionalBatches);
    }
}

Window::WindowDesc ProfileWindow() {
    Window::WindowDesc desc;
    desc.title = "Editor rendering test";
    desc.width = 640;
    desc.height = 360;
    desc.glVersionMajor = 4;
    desc.glVersionMinor = 5;
    return desc;
}

TEST(EditorRenderProfile, PrismSubmission) {
    Events::EventSystem events;
    Window::WindowManager window(events, ProfileWindow());
    if (!window.IsValid()) GTEST_SKIP() << "Needs a GL display";
    auto backend = prism::GlBackend::create(&LoadUi, {}, false);
    ASSERT_TRUE(backend);
    prism::RecordingCanvas ui;
    ui.resize(1280, 720);
    for (const std::string_view mode : {"ui", "pad", "resize", "scroll"}) {
        Sample(mode.data(), [&](int frame) {
            const float shift = static_cast<float>(frame % 12);
            ui.beginFrame();
            ui.clear(prism::Color(24, 25, 30));
            ui.fillRaw({250, 40, mode == "resize" ? 780 + shift : 780, 620}, 0U);
            for (const float x : {0.0F, 1040.0F}) {
                ui.pushClip({x, 40, 240, 620});
                for (int row = 0; row < 96; ++row) {
                    const float y = 42 + 24 * static_cast<float>(row) - (mode == "scroll" ? shift * 4 : 0);
                    ui.fillRoundRect({x + 4, y, 220, 21}, 4, prism::Color(38, 40, 48));
                    ui.fillCircle({x + 16, y + 10}, 6, prism::Color(180, 183, 195));
                }
                ui.popClip();
            }
            ui.pushClip({250, 40, 780, 620});
            ui.fillCircle({340 + (mode == "pad" ? shift : 0), 580}, 22, prism::Color(180, 210, 255, 150));
            ui.popClip();
            backend->submit(ui.list());
            const auto calls = backend->lastDrawCalls();
            return Work{calls, calls ? 1U : 0U};
        });
    }
}

TEST(EditorRenderProfile, ViewportSubmission) {
    Events::EventSystem events;
    Window::WindowManager window(events, ProfileWindow());
    if (!window.IsValid()) GTEST_SKIP() << "Needs a GL display";
    GlRenderDevice device(window);
    ASSERT_TRUE(device.IsUsable());
    Memory::MemoryManager memory;
    Scene::EntityManager entities(memory.GetDefaultAllocator(), events);
    Scene::SceneGraph graph;
    Threading::ThreadPool pool{2};
    Asset::AssetDatabase database;
    Asset::AssetManager assets(pool, events);
    Asset::AssetBundle bundle;
    Asset::FileSystem files{bundle};
    Shader::ShaderManager shaders(pool, events, device, files, Shader::ShaderManagerConfig{});
    RenderSystem renderSystem(device);
    CameraSystem cameras;
    MeshRenderer meshes;
    LightSystem lights;
    Renderer3D renderer(device, renderSystem, meshes, cameras, lights, shaders, assets, database, events,
                        640U, 360U, Math::Vector3{0.1F, 0.2F, 0.3F}, 512U, 20.0F,
                        0.1F, 100.0F, 1.0F, 0.5F, 0.1F, 1U);
    renderer.SetRendererProfile(Platform::RendererProfile::Mobile);
    ASSERT_TRUE(renderer.ResizeTargets(640U, 360U));
    const auto camera = entities.CreateEntity();
    graph.AttachTransform(entities, camera, Scene::TransformComponent{});
    entities.AddComponent<Scene::CameraComponent>(camera);
    int count = 0;
    auto run = [&](const char* label, float z, bool moving, int shading) {
        renderer.SetShadingMode(shading);
        auto render = [&](int i) {
            Scene::TransformComponent pose;
            pose.localPosition = Math::Vector3{moving ? static_cast<float>(i) * 0.005F : 0.0F, 0.0F, z};
            graph.SetLocalTransform(entities, camera, pose);
            graph.Update(entities);
            renderer.RenderFrame(entities, camera);
            device.Present();
            const auto& d = renderer.GetLastFrameDiagnostics();
            return Work{d.glDrawCallsIssued, static_cast<std::size_t>(d.mainPassRecorded) +
                                             static_cast<std::size_t>(d.toneMappingPassRecorded),
                        d.instanceTransformBytesUploaded, d.instanceTransformBytesReused, d.directionalPrimitiveBatches};
        };
        for (int j = 0; j < 3; ++j) {
            render(0);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            while (shaders.GetPendingJobCount() && std::chrono::steady_clock::now() < deadline) {
                shaders.Update(0.0);
                std::this_thread::yield();
            }
            shaders.Update(0.0);
        }
        Sample(label, render);
        if (count) EXPECT_GT(renderer.GetLastFrameDiagnostics().primitiveDrawCallsRecorded, 0U) << label;
    };
    run("empty", 0, false, 0);
    const auto sun = entities.CreateEntity();
    graph.AttachTransform(entities, sun, Scene::TransformComponent{});
    entities.AddComponent<Scene::LightComponent>(sun, Scene::LightComponent{Math::Color{1.0F, 1.0F, 1.0F}, 2.0F});
    Scene::Entity lastCube{};
    auto addCube = [&](float x, float y) {
        const auto cube = entities.CreateEntity();
        lastCube = cube;
        Scene::TransformComponent pose;
        pose.localPosition = Math::Vector3{x, y, -8.0F};
        graph.AttachTransform(entities, cube, pose);
        entities.AddComponent<Scene::PrimitiveMeshComponent>(cube, Scene::PrimitiveMeshComponent{});
        ++count;
    };
    addCube(0, 0);
    run("one-far", 0, false, 0);
    run("one-near", -6.5F, false, 0);
    run("one-near-unshaded", -6.5F, false, 1);
    addCube(1.2F, 0);
    run("two", 0, false, 0);
    for (int y = -2; y <= 2; ++y) {
        for (int x = -3; x <= 3; ++x) {
            if (y || (x != 0 && x != 1)) addCube(1.2F * static_cast<float>(x), 1.2F * static_cast<float>(y));
        }
    }
    run("many", 0, false, 0);
    run("many-moving", 0, true, 0);

    renderer.SetLevelShadowPreview(LevelShadowPreview::Sand);
    run("level-sand", 0, false, 0);
    if (device.GetCapabilities().storageBuffers != RenderFeatureSupport::Unsupported) {
        const auto& steady = renderer.GetLastFrameDiagnostics();
        EXPECT_GT(steady.instanceTransformBytesReused, 0U);
        EXPECT_GT(steady.directionalPrimitiveBatches, 0U);
        Scene::TransformComponent moved;
        moved.localPosition = Math::Vector3{0.4F, 0.4F, -8.0F};
        graph.SetLocalTransform(entities, lastCube, moved);
        graph.Update(entities);
        renderer.RenderFrame(entities, camera);
        device.Present();
        EXPECT_GT(renderer.GetLastFrameDiagnostics().instanceTransformBytesUploaded, 0U);
        moved.localPosition = Math::Vector3{3.6F, 2.4F, -8.0F};
        graph.SetLocalTransform(entities, lastCube, moved);
    }
    renderer.SetLevelShadowPreview(LevelShadowPreview::Inactive);
    renderer.SetRendererProfile(Platform::RendererProfile::Compatibility);
    ASSERT_TRUE(renderer.ResizeTargets(640U, 360U));
    run("compatibility", 0, true, 0);
}
} // namespace
} // namespace AE::Render::Tests
