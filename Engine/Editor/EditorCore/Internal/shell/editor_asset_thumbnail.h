// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "prism/Widget.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace AE::Editor {

class Editor;

/// Reads width by height mip-zero pixels into ARGB, using the extent supplied by the producer.
/// Set bottomUp when the texture's first row is its visual bottom (material previews).
/// Returns false without replacing pixels if no thumbnail can be read.
bool ReadTexturePixels(std::uintptr_t texture, int width, int height, bool bottomUp,
                       std::vector<std::uint32_t>& pixels);

/// The thumbnail beside an asset slot in Details, as editors show one: the engine's own preview of
/// the asset in the slot - a material on its lit PBR sphere, a model, a texture - small, and a click
/// shows it large in a popup. It follows the slot: a new asset, or the material saved again, shows at once.
class AssetThumbnail final : public prism::Widget {
public:
    enum class Kind : std::uint8_t { Material, Mesh, Texture };
    AssetThumbnail(Editor& editor, Kind kind, float side = 48.0F);
    /// The asset shown (absolute path, empty for none); re-reads the preview when it changed.
    void setAsset(const std::filesystem::path& absolute);
    /// Picks up a preview that was rendered or re-rendered since the last call.
    void refresh();
    [[nodiscard]] const std::filesystem::path& relativePath() const { return m_relative; }
    [[nodiscard]] const std::string& assetTypeLabel() const { return m_typeLabel; }
    prism::Vec2 measure(prism::Vec2) override;
    void paint(prism::Canvas& c) override;
    bool onMouseDown(const prism::MouseEvent& e) override;

private:
    Editor& m_editor;
    Kind m_kind;
    float m_side = 64.0F;
    std::filesystem::path m_relative;
    std::string m_typeLabel;
    bool m_hasAsset = false;
    std::uintptr_t m_texture = 0U;
    std::uint64_t m_generation = 0U;
    int m_width = 0;
    int m_height = 0;
    std::vector<std::uint32_t> m_pixels;
};

} // namespace AE::Editor
