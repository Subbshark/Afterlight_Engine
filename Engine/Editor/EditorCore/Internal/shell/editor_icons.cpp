// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_icons.h"

#include "editor_icon_set.h"

#include "prism/Canvas.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <string>
#include <cstddef>
#include <string_view>
#include <utility>
#include <vector>

namespace AE::Editor {

EditorIcons::Image EditorIcons::Object(const Scene::Objects::SceneObjectKind kind, const int size) {
    if (kind == Scene::Objects::SceneObjectKind::Folder) {
        return Folder(size);
    }
    const Scene::Objects::SceneObjectDescriptor* const descriptor = Scene::Objects::FindSceneObjectDescriptor(kind);
    if (descriptor == nullptr) {
        return {};
    }
    if (Image image = Get(static_cast<int>(EditorIconGroup::Object), descriptor->typeId, size)) {
        return image;
    }
    // Keep the same type-specific fallback for Outliner, the inspector and menus.
    using Kind = Scene::Objects::SceneObjectKind;
    switch (kind) {
        case Kind::BoxMesh3D: return Glyph(prism::Icon::Cube, size);
        case Kind::SphereMesh3D: return Glyph(prism::Icon::Sphere, size);
        case Kind::PlaneMesh3D: return Glyph(prism::Icon::Plane, size);
        case Kind::MeshInstance3D: return Glyph(prism::Icon::MeshInstance, size);
        case Kind::Camera3D: return Glyph(prism::Icon::Camera, size);
        case Kind::Light3D: return Glyph(prism::Icon::Light, size);
        case Kind::DirectionalLight3D: return Glyph(prism::Icon::DirectionalLight, size);
        case Kind::Collider3D: case Kind::Area3D: case Kind::InteractionArea3D:
            return Glyph(prism::Icon::Collider, size);
        case Kind::Rigid3D: return Glyph(prism::Icon::Rigid3D, size);
        case Kind::Static3D: return Glyph(prism::Icon::Static3D, size);
        case Kind::AnimationGraph: return Glyph(prism::Icon::AnimGraph, size);
        case Kind::AnimationSequencer: return Glyph(prism::Icon::AnimSequencer, size);
        case Kind::MontageSequencer: return Glyph(prism::Icon::MontageSequencer, size);
        case Kind::Skeleton3D: case Kind::Ragdoll3D: return Glyph(prism::Icon::Skeleton, size);
        case Kind::LocalSocketBinding3D: return Glyph(prism::Icon::LocalSocketBinding, size);
        case Kind::BoneAttachment3D: return Glyph(prism::Icon::BoneAttachment, size);
        case Kind::Character3D: case Kind::Player3D: return Glyph(prism::Icon::PreviewCharacter, size);
        case Kind::WorldEnvironment3D: case Kind::Sky: return Glyph(prism::Icon::Environment, size);
        case Kind::Viewport3D: return Glyph(prism::Icon::LayoutViewport, size);
        case Kind::AudioSource3D: return Glyph(prism::Icon::NodeSound, size);
        case Kind::ParticleEmitter3D: return Glyph(prism::Icon::NodeEmitter, size);
        case Kind::Script: return Glyph(prism::Icon::Script, size);
        case Kind::Canvas: return Glyph(prism::Icon::WidgetGraph, size);
        case Kind::UIText: return Glyph(prism::Icon::NodeText, size);
        case Kind::UIImage: return Glyph(prism::Icon::NodeTexture, size);
        case Kind::UIButton: return Glyph(prism::Icon::NodeInput, size);
        default: return Glyph(prism::Icon::EntityAsset, size);
    }
}

EditorIcons::Image EditorIcons::ContentType(const std::string_view typeLabel, const int size, const prism::Icon fallback) {
    // Viewport3D is the label of a scene asset; its icon source keeps the identifier spelling.
    const std::string_view name = typeLabel == "Viewport3D" ? std::string_view{"viewport_3d"} : typeLabel;
    std::string lower(name);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower == "folder" || lower == "folder_open") return Folder(size, lower == "folder_open");
    Image image = Get(static_cast<int>(EditorIconGroup::ContentType), name, size);
    if (!image && fallback != prism::Icon::None) {
        image = Glyph(fallback, size);
    }
    if (!image) {
        image = Get(static_cast<int>(EditorIconGroup::ContentType), "file", size);
    }
    return image;
}

EditorIcons::Image EditorIcons::Glyph(const prism::Icon icon, const int size) {
    if (icon == prism::Icon::None || size <= 0) {
        return {};
    }
    const std::string key = "glyph/" + std::to_string(static_cast<int>(icon)) + "/" + std::to_string(size);
    if (const auto it = m_cache.find(key); it != m_cache.end()) {
        return it->second.empty() ? Image{} : Image{it->second.data(), size};
    }
    // White on black, then the brightness becomes the alpha of a light grey glyph.
    prism::Canvas canvas;
    canvas.resize(size, size);
    canvas.clear(prism::Color(0, 0, 0));
    const float pad = static_cast<float>(size) * 0.12F;
    prism::drawIcon(canvas, icon, prism::Rect{pad, pad, static_cast<float>(size) - 2.0F * pad, static_cast<float>(size) - 2.0F * pad},
                    prism::Color(255, 255, 255), std::max(1.0F, static_cast<float>(size) / 16.0F * 1.2F));
    std::vector<std::uint32_t>& out = m_cache[key];
    out.resize(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
    for (std::size_t i = 0U; i < out.size(); ++i) {
        const std::uint32_t pixel = canvas.pixels()[i];
        const std::uint32_t a = std::max({(pixel >> 16U) & 0xFFU, (pixel >> 8U) & 0xFFU, pixel & 0xFFU});
        out[i] = (a << 24U) | 0x00D8DCE4U;
    }
    return Image{out.data(), size};
}

namespace {

// Distances in a 24-unit icon viewbox. Radius and front separation stay proportional
// from a 16 px tree marker to a large Asset Table tile.
bool InRoundedBox(float x, float y, float left, float top, float right, float bottom, float radius) {
    if (x < left || x > right || y < top || y > bottom) return false;
    const float dx = x - std::clamp(x, left + radius, right - radius);
    const float dy = y - std::clamp(y, top + radius, bottom - radius);
    return dx * dx + dy * dy <= radius * radius;
}

int FolderShade(const float x, const float y, const bool open) {
    // Classic folder with a rounded tab aligned with the back edge. The open
    // version has an angled front and a dark mouth, visible even at 16 px.
    if (!open) {
        if (InRoundedBox(x, y, 1.7F, 7.0F, 22.3F, 20.2F, 1.45F)) {
            return 208 - static_cast<int>((y - 7.0F) * 1.03F);
        }
        if (InRoundedBox(x, y, 1.7F, 4.15F, 10.4F, 9.55F, 1.65F)) return 178;
    } else {
        const float frontY = y - std::clamp((x - 7.0F) * 0.075F, 0.0F, 1.0F);
        const float frontX = x - std::max(0.0F, 20.0F - y) * 0.36F;
        if (InRoundedBox(frontX, frontY, 1.7F, 10.6F, 20.5F, 19.9F, 1.45F)) {
            return 207 - static_cast<int>((frontY - 10.6F) * 1.2F);
        }
        if (InRoundedBox(x, y, 2.0F, 4.0F, 10.5F, 9.75F, 1.6F) ||
            InRoundedBox(x, y, 2.0F, 6.75F, 21.1F, 19.15F, 1.4F)) {
            return y < 9.15F ? 176 : 104;
        }
    }
    return -1;
}

std::vector<std::uint32_t> RasterFolder(const int size, const bool open) {
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
    constexpr int samples = 4;
    const float scale = 24.0F / static_cast<float>(size);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            int coverage = 0;
            int sum = 0;
            for (int sy = 0; sy < samples; ++sy) {
                for (int sx = 0; sx < samples; ++sx) {
                    const int shade = FolderShade((x + (sx + 0.5F) / samples) * scale,
                                                  (y + (sy + 0.5F) / samples) * scale, open);
                    if (shade >= 0) { ++coverage; sum += shade; }
                }
            }
            if (coverage == 0) continue;
            const auto alpha = static_cast<std::uint32_t>((coverage * 255 + 8) / (samples * samples));
            const auto shade = static_cast<std::uint32_t>((sum + coverage / 2) / coverage);
            const auto green = (shade * 74U + 50U) / 100U;
            const auto blue = (shade * 38U + 50U) / 100U;
            pixels[static_cast<std::size_t>(y) * size + x] =
                (alpha << 24U) | (shade << 16U) | (green << 8U) | blue;
        }
    }
    return pixels;
}

} // namespace

EditorIcons::Image EditorIcons::Folder(const int size, const bool open) {
    if (size <= 0) return {};
    const std::string key = std::string(open ? "folder/open/" : "folder/closed/") + std::to_string(size);
    auto [it, fresh] = m_cache.try_emplace(key);
    if (fresh) it->second = RasterFolder(size, open);
    return Image{it->second.data(), size};
}

EditorIcons::Image EditorIcons::Get(const int group, const std::string_view name, const int size) {
    const std::string key = std::to_string(group) + "/" + std::string(name) + "/" + std::to_string(size);
    if (const auto it = m_cache.find(key); it != m_cache.end()) {
        return it->second.empty() ? Image{} : Image{it->second.data(), size};
    }
    std::vector<std::uint32_t>& out = m_cache[key];
    const EditorIconSource* const source = FindEditorIconSource(static_cast<EditorIconGroup>(group), name);
    if (source == nullptr) {
        return {};
    }
    std::vector<EditorIconLevel> levels;
    try {
        levels = DecodeEditorIcon(source->png);
    } catch (...) {
        return {};
    }
    // The mip level whose size matches (the chain halves down to 1x1); else the nearest larger one.
    const EditorIconLevel* level = nullptr;
    for (const EditorIconLevel& candidate : levels) {
        if (candidate.size >= size && (level == nullptr || candidate.size < level->size)) {
            level = &candidate;
        }
    }
    if (level == nullptr || level->size <= 0) {
        return {};
    }
    // Resample straight-alpha artwork with premultiplied coverage. Nearest sampling
    // dropped thin strokes at intermediate scales such as the 20 px inspector badge.
    const int src = level->size;
    std::vector<std::uint32_t> packed(static_cast<std::size_t>(src) * static_cast<std::size_t>(src));
    for (std::size_t i = 0; i < packed.size(); ++i) {
        const std::uint32_t r = level->rgba[i * 4U];
        const std::uint32_t g = level->rgba[i * 4U + 1U];
        const std::uint32_t b = level->rgba[i * 4U + 2U];
        const std::uint32_t a = level->rgba[i * 4U + 3U];
        packed[i] = (a << 24U) | (r << 16U) | (g << 8U) | b;
    }
    if (src == size) out = std::move(packed);
    else prism::Canvas::resample(packed.data(), src, src, src, size, size, out);
    return Image{out.data(), size};
}

} // namespace AE::Editor
