// Copyright (c) 2026 Westward Studio. All Rights Reserved.
// The Details panel's material section: a material file's settings, edited in place under the slot
// that uses it - the same fields, presets and save path as the previous Inspector's inline material
// editor (DrawMaterialPbrEditorInline).
#include "editor_details.h"
#include "editor_touch_controls.h"

#include "texture_asset.h"

#include "editor_asset_thumbnail.h"

#include "asset_guid.h"
#include "camera_component.h"
#include "color.h"
#include "editor_internal_entity_component.h"
#include "scene_capture_component.h"
#include "scene_component_metadata.h"
#include "i_project_file_index.h"
#include "material_asset.h"
#include "material_graph_asset.h"

#include "prism/BlueprintGraph.h"
#include "prism/Containers.h"
#include "prism/Controls.h"
#include "prism/Layouts.h"
#include "prism/Menu.h"
#include "prism/TextInput.h"
#include "prism/Theme.h"
#include "prism/Views.h"

#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <system_error>

namespace AE::Editor {
namespace {

using Material = Asset::MaterialAsset;

// The slider is a convenient range, not a constraint on a shader parameter.
// Authors can still type a precise value outside it, including a negative value.
[[nodiscard]] std::pair<float, float> GraphSliderRange(const float defaultValue, const float value) {
    const float initial = std::isfinite(defaultValue) ? std::clamp(defaultValue, -1.0e9F, 1.0e9F) : 0.0F;
    const float lo = initial < 0.0F ? -std::max(1.0F, -2.0F * initial) : 0.0F;
    const float hi = initial < 0.0F ? 0.0F : (initial <= 1.0F ? 1.0F : 2.0F * initial);
    return {std::min(lo, value), std::max(hi, value)};
}

class MaterialCommitSlider final : public prism::Slider {
public:
    using prism::Slider::Slider;

    // Accessibility changes have no mouse-up. Commit them too.
    bool accessSetValue(const std::string& text) override {
        char* end = nullptr;
        const float requested = std::strtof(text.c_str(), &end);
        if (!enabled() || end == text.c_str() || !std::isfinite(requested)) {
            return false;
        }
        const float previous = value();
        setValue(requested, true);
        if (value() != previous && onCommit) {
            onCommit(value());
        }
        return true;
    }
};

[[nodiscard]] prism::Color ToColor(const Math::Color& c, const float alpha = 1.0F) {
    const auto toByte = [](const float v) {
        return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0F, 1.0F) * 255.0F));
    };
    return prism::Color(toByte(Math::LinearToDisplay(c.r)), toByte(Math::LinearToDisplay(c.g)),
                        toByte(Math::LinearToDisplay(c.b)), toByte(alpha));
}

[[nodiscard]] Math::Color FromColor(const prism::Color c) {
    return Math::Color{Math::DisplayToLinear(static_cast<float>(c.r) / 255.0F),
                          Math::DisplayToLinear(static_cast<float>(c.g) / 255.0F),
                          Math::DisplayToLinear(static_cast<float>(c.b) / 255.0F)};
}

} // namespace

/// The separate Metallic and Roughness maps (and the Occlusion map) packed into the one ORM texture
/// the lit shader samples, kept beside the material as <material>_ORM.aorm. An ORM the author
/// picked themselves supplies any channel a separate map does not. Picking a first map sets its
/// value to 1, since the shader multiplies the map by it (a 0 Metallic would hide the map).
void EditorDetails::PackSeparateMaps(Asset::MaterialAsset& material, const std::filesystem::path& materialPath,
                                           const bool metallicPicked, const bool roughnessPicked) {
    Editor& editor = m_editor;
    Asset::IAssetDatabase& database = editor.m_services->GetAssetDatabase();
    if (material.metallicTexture == Asset::AssetGuid{} && material.roughnessTexture == Asset::AssetGuid{}) {
        return;
    }
    if (metallicPicked && material.metallicTexture != Asset::AssetGuid{}) {
        material.metallic = 1.0F;
    }
    if (roughnessPicked && material.roughnessTexture != Asset::AssetGuid{}) {
        material.roughness = 1.0F;
    }
    const std::filesystem::path ormPath = materialPath.parent_path() / (materialPath.stem().string() + "_ORM.aorm");
    const auto load = [&database](const Asset::AssetGuid guid, Asset::TextureAsset& out) {
        if (guid == Asset::AssetGuid{}) {
            return false;
        }
        const std::filesystem::path path = database.Resolve(guid);
        return !path.empty() && Asset::LoadTextureAssetSource(path, out);
    };
    // A hand-picked ORM (not the one made here) gives the channels no separate map replaces.
    Asset::TextureAsset ownOrm;
    const bool hasOwnOrm = material.metallicRoughnessTexture != Asset::AssetGuid{} &&
                           database.Resolve(material.metallicRoughnessTexture) != ormPath &&
                           load(material.metallicRoughnessTexture, ownOrm);
    Asset::TextureAsset metallic;
    Asset::TextureAsset roughness;
    const bool hasMetallic = load(material.metallicTexture, metallic);
    const bool hasRoughness = load(material.roughnessTexture, roughness);
    // A separate map's own reading (its channel, invert and strength) is baked into the grey value
    // the packer takes from red; its tiling and offset are the ORM map's, which the shader applies.
    const auto applySettings = [](Asset::TextureAsset& map, const Asset::MaterialMapSettings& settings) {
        const std::size_t source = settings.channel == Asset::MaterialTextureChannel::Rgb
                                       ? 0U
                                       : static_cast<std::size_t>(settings.channel);
        const float strength = std::clamp(settings.strength, 0.0F, 1.0F);
        for (std::size_t at = 0U; at + 3U < map.pixels.size(); at += 4U) {
            float value = static_cast<float>(std::to_integer<int>(map.pixels[at + source])) / 255.0F;
            if (settings.invert) {
                value = 1.0F - value;
            }
            value = 1.0F + (value - 1.0F) * strength;
            map.pixels[at] = static_cast<std::byte>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
        }
    };
    if (hasMetallic) {
        applySettings(metallic, material.Map(Asset::MaterialMap::Metallic));
    }
    if (hasRoughness) {
        applySettings(roughness, material.Map(Asset::MaterialMap::Roughness));
    }
    // A channel of the hand-picked ORM as a grey map of its own.
    const auto channelOf = [&ownOrm](const std::size_t channel) {
        Asset::TextureAsset grey = ownOrm;
        grey.mipLevels.clear();
        for (std::size_t at = 0U; at + 3U < grey.pixels.size(); at += 4U) {
            grey.pixels[at] = ownOrm.pixels[at + channel];
        }
        return grey;
    };
    Asset::TextureAsset roughnessFromOrm;
    Asset::TextureAsset metallicFromOrm;
    if (hasOwnOrm) {
        roughnessFromOrm = channelOf(1U);
        metallicFromOrm = channelOf(2U);
    }
    Asset::TextureAsset orm;
    if (!Asset::PackOrmTexture(nullptr, hasRoughness ? &roughness : (hasOwnOrm ? &roughnessFromOrm : nullptr),
                                  hasMetallic ? &metallic : (hasOwnOrm ? &metallicFromOrm : nullptr), orm) ||
        !Asset::SaveTextureAsset(orm, ormPath)) {
        editor.m_contentStatusMessage = "Could not pack the Metallic and Roughness maps (they must be images the editor can read).";
        return;
    }
    editor.RefreshProjectFileIndex();
    const Asset::AssetGuid guid = database.Register(ormPath);
    if (guid != Asset::AssetGuid{}) {
        material.metallicRoughnessTexture = guid;
    }
}

void EditorDetails::AddMaterialSection(const std::filesystem::path& absolutePath, const std::string& slotLabel) {
    Material loaded{};
    std::error_code ec;
    if (absolutePath.empty() || !std::filesystem::is_regular_file(absolutePath, ec) ||
        !Asset::LoadMaterialAsset(absolutePath, loaded)) {
        return;
    }
    const bool writable = m_editor.IsAuthoringCommandAllowed();
    static_cast<void>(slotLabel);
    const std::string title = absolutePath.stem().string();

    // Read the current file at commit, so widgets cannot overwrite another
    // control's changes. Continuous controls keep their UI preview local until
    // the gesture is accepted; only then is the live scene notified.
    Editor& editor = m_editor;
    const auto commit = [&editor, absolutePath](const std::function<bool(Material&)>& change) {
        return editor.IsAuthoringCommandAllowed() && editor.CommitInspectorMaterialEdit(absolutePath, change);
    };
    const auto edit = [commit](const std::function<void(Material&)>& change) {
        return commit([&](Material& material) {
            change(material);
            return true;
        });
    };

    const auto applyValue = [](auto& property, const auto value) {
        if (property == value) return false;
        property = value;
        return true;
    };

    int category = -1;
    const auto section = [&](const char* name) { category = m_grid->addCategory(title + " / " + name, true); };
    const auto add = [&](const char* label, prism::Ref<prism::Widget> w, const char* tip = "") {
        w->setEnabled(writable);
        if (tip[0] != '\0') {
            w->setTooltip(tip);
        }
        m_grid->addRow(category, label, std::move(w), tip);
    };
    const auto slider = [&](const char* label, float Material::*field, const float lo, const float hi,
                            const char* tip = "") {
        auto s = prism::make<MaterialCommitSlider>(lo, hi, loaded.*field, 0.0F);
        s->setDecimals(2);
        s->onCommit = [commit, field, applyValue](const float v) {
            if (std::isfinite(v)) commit([&](Material& m) { return applyValue(m.*field, v); });
        };
        add(label, s, tip);
    };
    const auto check = [&](const char* label, bool Material::*field, const char* tip = "") {
        auto c = prism::make<prism::CheckBox>("", loaded.*field);
        c->onChange = [commit, field, applyValue](const bool v) {
            commit([&](Material& m) { return applyValue(m.*field, v); });
        };
        add(label, c, tip);
    };
    using Preview = Render::MaterialColorPreview;
    const Asset::AssetGuid materialGuid = editor.m_services != nullptr
        ? editor.m_services->GetAssetDatabase().Register(absolutePath) : Asset::kInvalidAssetGuid;
    const auto bindPreview = [&editor, materialGuid](const auto& swatch, Preview::Channel channel,
                                                      Asset::AssetGuid graph = {}, std::string parameter = {}) {
        if (materialGuid == Asset::kInvalidAssetGuid) return;
        auto sample = std::make_shared<Preview>(Preview{materialGuid, channel, graph, std::move(parameter), {}});
        swatch->onColorPreview = [&editor, sample](const std::optional<prism::Color> color) {
            if (color && editor.IsAuthoringCommandAllowed()) {
                const auto rgb = FromColor(*color);
                sample->rgb = {rgb.r, rgb.g, rgb.b};
                editor.m_materialColorPreview = sample;
            } else if (editor.m_materialColorPreview.lock() == sample) {
                editor.m_materialColorPreview.reset();
            }
        };
    };
    const auto reportColorSaveError = [] {
        auto message = prism::make<prism::Label>("The material color was not saved. Check that the material is writable and still available.");
        prism::showDialog("Color not saved", message, {{"OK", true, nullptr}});
    };
    const auto color = [&](const char* label, Math::Color Material::*field, const char* tip = "") {
        auto f = prism::make<prism::ColorField>(ToColor(loaded.*field));
        f->setRgbOnly(true);
        if (field == &Material::albedoColor) f->setAccessName("Albedo Color");
        else if (field == &Material::emissiveColor) f->setAccessName("Emission Color");
        bindPreview(f, field == &Material::albedoColor ? Preview::Channel::Albedo :
                       field == &Material::emissiveColor ? Preview::Channel::Emission : Preview::Channel::Rim);
        const std::weak_ptr<prism::ColorField> weak = f;
        const auto saved = std::make_shared<prism::Color>(f->color());
        f->onCommit = [commit, field, weak, saved, reportColorSaveError] {
            if (const auto swatch = weak.lock()) {
                const prism::Color selected = swatch->color();
                if (selected == *saved) return;
                const Math::Color value = FromColor(selected);
                if (commit([&](Material& m) {
                        auto& current = m.*field;
                        if (current.r == value.r && current.g == value.g && current.b == value.b) return false;
                        current = value;
                        return true;
                    })) {
                    *saved = selected;
                } else {
                    swatch->setColor(*saved);
                    reportColorSaveError();
                }
            }
        };
        add(label, f, tip);
    };
    const auto vec2 = [&](const char* label, Math::Vector2 Material::*field, const float step) {
        auto row = prism::hbox(4.0F);
        for (int axis = 0; axis < 2; ++axis) {
            const float value = axis == 0 ? (loaded.*field).x : (loaded.*field).y;
            auto n = prism::make<prism::NumberField>(value, step, 3);
            n->setAxisLabel(axis == 0 ? "X" : "Y", axis == 0 ? prism::theme().axisX : prism::theme().axisY);
            n->onCommit = [commit, field, axis, applyValue](const float v) {
                if (std::isfinite(v)) commit([&](Material& m) {
                    return applyValue(axis == 0 ? (m.*field).x : (m.*field).y, v);
                });
            };
            n->setEnabled(writable);
            row->add(n, prism::Slot{1.0F});
        }
        m_grid->addRow(category, label, row);
    };
    const auto combo = [&](const char* label, std::vector<std::string> items, const int current,
                           std::function<void(Material&, int)> apply, const char* tip = "") {
        auto c = prism::make<prism::ComboBox>(std::move(items), current);
        c->onChange = [edit, apply](const int i) { edit([&](Material& m) { apply(m, i); }); };
        add(label, c, tip);
    };
    // A texture slot: the map's own preview and name beside its picker (any image of the project, a
    // published .asset or a source image, which is published on use), a drop target for the Asset
    // Library, and under it how the map is read (MaterialMapSettings) once it holds one.
    constexpr Asset::MaterialMap kNoMap = Asset::MaterialMap::Count;
    const auto texture = [&](const char* label, Asset::AssetGuid Material::*field, const Asset::MaterialMap map,
                             const char* tip = "") {
        const bool packed = map == Asset::MaterialMap::Metallic || map == Asset::MaterialMap::Roughness;
        const auto nameOf = [this](const Asset::AssetGuid guid) {
            if (guid == Asset::AssetGuid{}) {
                return std::string("Empty");
            }
            const std::filesystem::path path = PathOfGuid(guid);
            return path.empty() ? std::string("Missing texture") : path.stem().string();
        };
        auto b = prism::make<prism::Button>(nameOf(loaded.*field), prism::Icon::None, prism::ButtonStyle::Default);
        auto thumb = prism::make<AssetThumbnail>(m_editor, AssetThumbnail::Kind::Texture);
        thumb->setAsset(PathOfGuid(loaded.*field));
        std::weak_ptr<prism::Button> weak = b;
        std::weak_ptr<AssetThumbnail> weakThumb = thumb;
        // What the slot shows, right away: the name and the picture of the map it now holds.
        const auto show = [this, weak, weakThumb, nameOf](const Asset::AssetGuid guid) {
            if (auto button = weak.lock()) {
                button->setText(nameOf(guid));
            }
            if (auto t = weakThumb.lock()) {
                t->setAsset(PathOfGuid(guid));
            }
            // A slot that gains or loses its map gains or loses its settings rows.
            m_rebuildRequested = true;
        };
        const std::function<void(const std::filesystem::path&)> useFile = [this, edit, field, show, path = absolutePath](
                                                                              const std::filesystem::path& absolute) {
            const Asset::AssetGuid guid = PublishPicked(absolute);
            if (guid == Asset::AssetGuid{}) {
                m_editor.m_contentStatusMessage = "Could not read " + absolute.filename().string() + " as a texture.";
                return;
            }
            edit([&](Material& m) {
                const bool metallicPicked = field == &Material::metallicTexture && m.metallicTexture == Asset::AssetGuid{};
                const bool roughnessPicked = field == &Material::roughnessTexture && m.roughnessTexture == Asset::AssetGuid{};
                m.*field = guid;
                if (field == &Material::metallicTexture || field == &Material::roughnessTexture ||
                    field == &Material::metallicRoughnessTexture) {
                    PackSeparateMaps(m, path, metallicPicked, roughnessPicked);
                }
            });
            show(guid);
        };
        b->onClick = [this, edit, field, weak, show, useFile, current = loaded.*field, absolutePath] {
            PickerActions actions;
            actions.current = PathOfGuid(current);
            actions.empty = [edit, field, show, path = absolutePath, this] {
                edit([&](Material& m) {
                    m.*field = Asset::AssetGuid{};
                    PackSeparateMaps(m, path, false, false);
                });
                show(Asset::AssetGuid{});
            };
            actions.file = useFile;
            if (current != Asset::AssetGuid{}) {
                actions.extras.emplace_back("Texture Settings...", [this, current] { ShowTextureSettings(PathOfGuid(current)); });
            }
            if (auto button = weak.lock()) {
                ShowPicker(PickerSpecFor({".texture", ".png"}), std::move(actions), button->rect());
            }
        };
        auto slot=BuildAssetReference(thumb,b,PickerSpecFor({".texture",".png"}),useFile,
            [this,edit,field,show,path=absolutePath] {
                edit([&](Material& m){m.*field=Asset::AssetGuid{};PackSeparateMaps(m,path,false,false);});
                show(Asset::AssetGuid{});
            });
        auto row = std::make_shared<Row>();
        row->sync = [weakThumb](const void*) {
            // A preview still being made shows up as soon as it is ready.
            if (auto t = weakThumb.lock()) {
                t->refresh();
            }
        };
        row->editor = slot.get();
        m_rows.push_back(row);
        b->setEnabled(writable);
        if (tip[0] != '\0') {
            b->setTooltip(tip);
        }
        const PickerSpec pickerSpec = PickerSpecFor({".texture", ".png"});
        const prism::Ref<prism::Widget> dropTarget =
            WithAssetDrop([this] { return m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot; }, slot,
                             pickerSpec.loadable, pickerSpec.assetKinds, useFile);
        m_grid->addRow(category, label, dropTarget, tip);

        // How the map is read, once the slot holds one.
        if (map == kNoMap || loaded.*field == Asset::AssetGuid{}) {
            return;
        }
        const Asset::MaterialMapSettings settings = loaded.Map(map);
        // A setting of a separate Metallic / Roughness map is baked into the ORM map it is packed into.
        const auto editMap = [commit, map, packed, this, path = absolutePath](const std::function<void(Asset::MaterialMapSettings&)>& change) {
            commit([&](Material& m) {
                auto& current = m.Map(map);
                const auto before = current;
                change(current);
                if (before == current) return false;
                if (packed) {
                    PackSeparateMaps(m, path, false, false);
                }
                return true;
            });
        };
        const std::string prefix = std::string("  ");
        if (!packed) {
            auto tiling = prism::hbox(4.0F);
            auto offset = prism::hbox(4.0F);
            for (int axis = 0; axis < 2; ++axis) {
                const auto field2 = [&](const Math::Vector2 value, const float step, const bool isTiling) {
                    auto n = prism::make<prism::NumberField>(axis == 0 ? value.x : value.y, step, 3);
                    n->setAxisLabel(axis == 0 ? "X" : "Y", axis == 0 ? prism::theme().axisX : prism::theme().axisY);
                    n->onCommit = [editMap, axis, isTiling](const float v) {
                        editMap([&](Asset::MaterialMapSettings& s) {
                            Math::Vector2& target = isTiling ? s.tiling : s.offset;
                            (axis == 0 ? target.x : target.y) = v;
                        });
                    };
                    n->setEnabled(writable);
                    return n;
                };
                tiling->add(field2(settings.tiling, 0.05F, true), prism::Slot{1.0F});
                offset->add(field2(settings.offset, 0.01F, false), prism::Slot{1.0F});
            }
            m_grid->addRow(category, prefix + "Tiling", tiling, "How many times the map repeats across the surface (on top of the material's UV scale).");
            m_grid->addRow(category, prefix + "Offset", offset, "Slides the map across the surface.");
            auto uv2 = prism::make<prism::CheckBox>("", settings.onUv2);
            uv2->onChange = [editMap](const bool v) { editMap([&](Asset::MaterialMapSettings& s) { s.onUv2 = v; }); };
            add((prefix + "On UV2").c_str(), uv2, "Read this map with the UV2 set instead of UV1.");
        }
        auto channel = prism::make<prism::ComboBox>(std::vector<std::string>{"Red", "Green", "Blue", "Alpha", "RGB"},
                                                    static_cast<int>(settings.channel));
        channel->onChange = [editMap](const int i) {
            editMap([&](Asset::MaterialMapSettings& s) { s.channel = static_cast<Asset::MaterialTextureChannel>(std::clamp(i, 0, 4)); });
        };
        add((prefix + "Channel").c_str(), channel, "RGB reads the map as it is; a single channel reads it as grey (a packed or mask map).");
        auto invert = prism::make<prism::CheckBox>("", settings.invert);
        invert->onChange = [editMap](const bool v) { editMap([&](Asset::MaterialMapSettings& s) { s.invert = v; }); };
        add((prefix + "Invert").c_str(), invert, "Reads the map inverted (white becomes black).");
        auto strength = prism::make<MaterialCommitSlider>(0.0F, 1.0F, settings.strength, 0.0F);
        strength->setDecimals(2);
        strength->onCommit = [editMap](const float v) {
            if (std::isfinite(v)) editMap([&](Asset::MaterialMapSettings& s) { s.strength = v; });
        };
        add((prefix + "Strength").c_str(), strength, "How strongly the map acts: 0 is as if there were no map, 1 the map as authored.");
    };

    section("Albedo");
    color("Color", &Material::albedoColor, "The surface's base colour (multiplies the albedo texture).");
    slider("Alpha", &Material::albedoAlpha, 0.0F, 1.0F, "Opacity, used by the alpha blend modes and the cutoff.");
    texture("Texture", &Material::albedoTexture, Asset::MaterialMap::Albedo);
    check("Vertex Color", &Material::useVertexColorAsAlbedo, "Use the mesh's vertex colours as albedo.");

    section("Normal");
    texture("Normal Map", &Material::normalTexture, Asset::MaterialMap::Normal);
    slider("Strength", &Material::normalScale, 0.0F, 4.0F, "1 is the map as authored; 0 flattens it.");
    check("Flip Green", &Material::normalFlipGreen, "For maps authored with the other green-channel convention.");

    section("Surface");
    slider("Metallic", &Material::metallic, 0.0F, 1.0F);
    slider("Roughness", &Material::roughness, 0.0F, 1.0F);
    slider("Specular", &Material::dielectricSpecular, 0.0F, 1.0F, "Reflectance of non-metals (0.5 is about 4%).");
    texture("ORM / Metal-Rough", &Material::metallicRoughnessTexture, Asset::MaterialMap::MetallicRoughness, "Packed map: G roughness, B metallic.");
    texture("Metallic Map", &Material::metallicTexture, Asset::MaterialMap::Metallic, "A grey map (white = metal), packed into the ORM map the shader reads.");
    texture("Roughness Map", &Material::roughnessTexture, Asset::MaterialMap::Roughness, "A grey map (white = rough), packed into the ORM map the shader reads.");
    texture("Occlusion Map", &Material::aoTexture, Asset::MaterialMap::Occlusion);
    slider("Occlusion", &Material::occlusionStrength, 0.0F, 1.0F, "How much the occlusion map darkens cavities.");

    section("Emission");
    color("Color", &Material::emissiveColor);
    slider("Energy", &Material::emissiveEnergy, 0.0F, 16.0F);
    texture("Texture", &Material::emissiveTexture, Asset::MaterialMap::Emissive);

    section("Rendering");
    combo("Blend", {"Opaque", "Alpha Blend", "Premultiplied Alpha", "Additive", "Subtractive", "Multiply"},
          static_cast<int>(loaded.blendMode), [](Material& m, const int i) {
              m.blendMode = static_cast<Asset::MaterialBlendMode>(std::clamp(i, 0, 5));
              m.isTransparent = m.blendMode != Asset::MaterialBlendMode::Opaque;
          });
    combo("Cull", {"Back", "Front", "Disabled (two-sided)"}, static_cast<int>(loaded.cullMode), [](Material& m, const int i) {
        m.cullMode = static_cast<Asset::MaterialCullMode>(std::clamp(i, 0, 2));
    });
    combo("Depth Draw", {"Opaque Only", "Always", "Never", "Depth Pre-Pass"}, static_cast<int>(loaded.depthDrawMode),
          [](Material& m, const int i) { m.depthDrawMode = static_cast<Asset::MaterialDepthDrawMode>(std::clamp(i, 0, 3)); });
    combo("Billboard", {"Disabled", "Enabled", "Y Axis"}, static_cast<int>(loaded.billboardMode), [](Material& m, const int i) {
        m.billboardMode = static_cast<Asset::MaterialBillboardMode>(std::clamp(i, 0, 2));
    });
    slider("Alpha Cutoff", &Material::alphaCutoff, 0.0F, 1.0F, "Discard pixels whose alpha is below this (0 never).");
    check("Unshaded", &Material::unshaded, "Albedo only, no lighting.");
    check("Depth Test", &Material::depthTestEnabled);
    check("Depth Write", &Material::depthWriteEnabled);
    check("No Ambient Light", &Material::disableAmbientLight);
    check("No Fog", &Material::disableFog);
    {
        auto n = prism::make<prism::NumberField>(static_cast<float>(loaded.renderPriority), 1.0F, 0);
        n->onCommit = [commit, applyValue](const float v) {
            if (std::isfinite(v)) commit([&](Material& m) {
                return applyValue(m.renderPriority, static_cast<std::int32_t>(std::lround(v)));
            });
        };
        add("Render Priority", n, "Draw order among transparent materials.");
    }

    // Godot's two UV sets. UV1 drives every map; UV2 is the same coordinates with their own
    // transform, read by AO and Emission when they are "On UV2". Either can be triplanar instead:
    // projected along the object's (or with World Triplanar, the world's) three axes.
    section("UV1");
    vec2("Scale", &Material::uvScale, 0.05F);
    vec2("Offset", &Material::uvOffset, 0.01F);
    check("Triplanar", &Material::triplanarEnabled, "Project the maps along the object's three axes instead of the mesh UVs.");
    check("World Triplanar", &Material::worldSpaceTriplanar, "Project along the world's axes: the pattern stays put as the object moves.");
    slider("Sharpness", &Material::triplanarBlendSharpness, 0.0F, 16.0F, "How hard the three projections meet at the edges.");

    section("UV2");
    vec2("Scale", &Material::uv2Scale, 0.05F);
    vec2("Offset", &Material::uv2Offset, 0.01F);
    check("Triplanar", &Material::uv2Triplanar, "Project the UV2 maps along the object's three axes.");
    check("World Triplanar", &Material::uv2WorldTriplanar, "Project along the world's axes.");
    slider("Sharpness", &Material::uv2TriplanarSharpness, 0.0F, 16.0F, "How hard the three projections meet at the edges.");
    check("AO On UV2", &Material::aoOnUv2, "The occlusion map reads UV2.");
    check("Emission On UV2", &Material::emissionOnUv2, "The emission map reads UV2.");

    section("Advanced");
    slider("Rim", &Material::rimAmount, 0.0F, 1.0F);
    color("Rim Tint", &Material::rimTint);
    slider("Clearcoat", &Material::clearcoatAmount, 0.0F, 1.0F);
    slider("Clearcoat Roughness", &Material::clearcoatRoughness, 0.0F, 1.0F);
    slider("Anisotropy", &Material::anisotropyAmount, -1.0F, 1.0F);
    slider("Subsurface", &Material::subsurfaceStrength, 0.0F, 1.0F);
    slider("Refraction", &Material::refractionAmount, 0.0F, 1.0F);
    texture("Height Map", &Material::heightTexture, kNoMap);
    slider("Height Scale", &Material::heightScale, 0.0F, 0.25F);

    if (loaded.kind != Asset::MaterialKind::Shader && Asset::MaterialUsesShaderGraph(loaded)) {
        auto convert = prism::make<prism::Button>("Convert to Shader Material", prism::Icon::Material,
                                                  prism::ButtonStyle::Default);
        convert->onClick = [this, commit] {
            if (!m_editor.IsAuthoringCommandAllowed()) return;
            if (!commit([](Material& m) {
                if (m.kind == Asset::MaterialKind::Shader || !Asset::MaterialUsesShaderGraph(m)) return false;
                m.kind = Asset::MaterialKind::Shader;
                m.legacyShaderGraphBinding = false;
                return true;
            })) {
                m_editor.m_contentStatusMessage = "Could not save the Shader Material conversion.";
            }
            m_rebuildRequested = true;
        };
        add("Legacy shader binding", convert,
            "This material still renders its older graph. Convert explicitly to edit the graph; the asset and references stay the same.");
    }
    if (Asset::MaterialCanAuthorShaderGraph(loaded)) {
        // The material's graph is any .ashd of the project: picked here (like a texture slot), made new
        // beside the material (<name>.ashd, only ever written by the Material Graph Editor's Save, so a
        // material never ends up with a second one), cleared, or opened in its editor.
        const auto graphName = [this](const Asset::AssetGuid guid) {
            if (guid == Asset::AssetGuid{}) {
                return std::string("Empty");
            }
            const std::filesystem::path path = PathOfGuid(guid);
            return path.empty() ? std::string("Missing graph") : path.stem().string();
        };
        auto pickBtn = prism::make<prism::Button>(graphName(loaded.shaderGraph), prism::Icon::Material, prism::ButtonStyle::Default);
        auto openBtn = prism::make<prism::Button>("Open", prism::Icon::None, prism::ButtonStyle::Default);
        pickBtn->setAccessName("Shader Graph");
        openBtn->setAccessName("Open Shader Graph");
        std::weak_ptr<prism::Button> weakPick = pickBtn;
        const auto useGraph = [this, commit, weakPick, graphName](const std::filesystem::path& graphPath) {
            if (m_editor.m_services == nullptr || !m_editor.IsAuthoringCommandAllowed()) return;
            Asset::MaterialGraphAsset graph;
            if (!Asset::LoadMaterialGraphAsset(graphPath, graph)) return;
            const Asset::AssetGuid graphGuid = m_editor.m_services->GetAssetDatabase().Register(graphPath);
            if (graphGuid == Asset::kInvalidAssetGuid || !commit([graphGuid](Material& m) {
                if (!Asset::MaterialCanAuthorShaderGraph(m) || m.shaderGraph == graphGuid) return false;
                m.shaderGraph = graphGuid;
                m.autoGraphMaterial = false;
                return true;
            })) {
                m_editor.m_contentStatusMessage = "Could not save the Shader Graph assignment.";
                return;
            }
            if (auto button = weakPick.lock()) {
                button->setText(graphName(graphGuid));
            }
            m_rebuildRequested = true;   // the row (and its Open button) is made again for the graph it now holds
        };
        const auto createBesideMaterial = [this, materialPath = absolutePath, useGraph] {
            const std::filesystem::path graphPath = materialPath.parent_path() / (materialPath.stem().string() + ".ashd");
            std::error_code existsError;
            Material current;
            if (!m_editor.IsAuthoringCommandAllowed() || !Asset::LoadMaterialAsset(materialPath, current) ||
                !Asset::MaterialCanAuthorShaderGraph(current)) return;
            if (!std::filesystem::exists(graphPath, existsError)) {
                Asset::MaterialGraphAsset fresh = Asset::CreateDefaultPbrMaterialGraph();
                fresh.name = materialPath.stem().string();
                if (!Asset::SaveMaterialGraphAsset(fresh, graphPath)) {
                    m_editor.m_contentStatusMessage = "Could not create " + graphPath.filename().string() + ".";
                    return;
                }
                m_editor.m_projectFileSnapshotInitialized = false;
                m_editor.RefreshProjectFileIndex();
            }
            useGraph(graphPath);
            static_cast<void>(m_editor.OpenMaterialGraphEditor(graphPath));
        };
        pickBtn->onClick = [this, commit, weakPick, useGraph, createBesideMaterial, current = loaded.shaderGraph, graphName] {
            PickerActions actions;
            actions.current = PathOfGuid(current);
            actions.empty = [this, commit, weakPick, graphName] {
                if (!m_editor.IsAuthoringCommandAllowed()) return;
                if (!commit([](Material& m) {
                    if (!Asset::MaterialCanAuthorShaderGraph(m) || m.shaderGraph == Asset::kInvalidAssetGuid) return false;
                    m.shaderGraph = Asset::kInvalidAssetGuid;
                    m.autoGraphMaterial = false;
                    return true;
                })) {
                    m_editor.m_contentStatusMessage = "Could not clear the Shader Graph.";
                    return;
                }
                if (auto button = weakPick.lock()) {
                    button->setText(graphName(Asset::AssetGuid{}));
                }
                m_rebuildRequested = true;
            };
            actions.file = useGraph;
            actions.extras.emplace_back("New Graph", createBesideMaterial);
            if (auto button = weakPick.lock()) {
                ShowPicker(PickerSpecFor({".shader"}), std::move(actions), button->rect());
            }
        };
        openBtn->onClick = [this, current = loaded.shaderGraph, createBesideMaterial] {
            const std::filesystem::path path = PathOfGuid(current);
            if (path.empty()) {
                createBesideMaterial();
                return;
            }
            static_cast<void>(m_editor.OpenMaterialGraphEditor(path));
        };
        auto graphRow = prism::hbox(6.0F);
        graphRow->add(pickBtn, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Top});
        graphRow->add(openBtn, prism::Slot{0.0F, {}, prism::HAlign::Right, prism::VAlign::Top});
        add("Shader Graph", graphRow, "The material's surface as a node graph: pick any .ashd of the project, make a new one beside the material, or open it in its editor.");
    }

    // Graph parameters live on the material. A custom texture slot may also read an
    // explicitly assigned camera in the active document; the image is its fallback.
    if (Asset::MaterialCanAuthorShaderGraph(loaded) && Asset::MaterialUsesShaderGraph(loaded) &&
        m_editor.m_services != nullptr) {
        const std::filesystem::path graphPath = m_editor.m_services->GetAssetDatabase().Resolve(loaded.shaderGraph);
        Asset::MaterialGraphAsset graph;
        if (!graphPath.empty() && Asset::LoadMaterialGraphAsset(graphPath, graph)) {
            const Asset::MaterialGraphCompileResult compiled = Asset::CompileMaterialGraphToGlsl(graph);
            if (compiled.ok && (!compiled.parameters.empty() || std::ranges::any_of(compiled.textureSlots, [](const auto& slot) { return !slot.standard; }))) {
                section("Graph Settings");
                for (const Asset::MaterialGraphParameter& parameter : compiled.parameters) {
                    const std::string name = parameter.name;
                    const auto own = loaded.graphParameters.find(name);
                    const std::array<float, 4> shown = own != loaded.graphParameters.end() ? own->second : parameter.defaultValue;
                    if (parameter.type == Asset::MaterialPinType::Float) {
                        const float initial = std::isfinite(shown[0]) ? shown[0] : 0.0F;
                        const float defaultValue = parameter.defaultValue[0];
                        const auto [lo, hi] = GraphSliderRange(defaultValue, initial);
                        auto bar = prism::make<MaterialCommitSlider>(lo, hi, initial);
                        bar->setDecimals(4);
                        bar->setAccessName(name + " slider");
                        auto number = prism::make<prism::NumberField>(initial, 0.01F, 4);
                        number->setScrubbable(false);
                        number->setAccessName(name + " exact value");
                        bar->setEnabled(writable);
                        number->setEnabled(writable);

                        // Keep the fields in sync while dragging, but don't rewrite the
                        // material and invalidate its thumbnail for each pointer event.
                        const auto saved = std::make_shared<float>(initial);
                        const auto commitGraph = [&editor, absolutePath, name, saved, graph = loaded.shaderGraph](const float v) {
                            if (std::isfinite(v) && v != *saved &&
                                editor.SetMaterialGraphParameter(absolutePath, name, {v, 0.0F, 0.0F, 0.0F}, graph)) {
                                *saved = v;
                            }
                        };
                        const std::weak_ptr<prism::NumberField> weakNumber = number;
                        const std::weak_ptr<MaterialCommitSlider> weakBar = bar;
                        bar->onChange = [weakNumber](const float v) {
                            if (const auto field = weakNumber.lock()) {
                                field->setValue(v);
                            }
                        };
                        bar->onCommit = commitGraph;
                        number->onCommit = [weakBar, weakNumber, defaultValue, commitGraph, saved](const float v) {
                            if (!std::isfinite(v)) {
                                if (const auto field = weakNumber.lock()) {
                                    field->setValue(*saved);
                                }
                                return;
                            }
                            if (const auto sliderField = weakBar.lock()) {
                                const auto [min, max] = GraphSliderRange(defaultValue, v);
                                sliderField->setRange(min, max);
                                sliderField->setValue(v);
                            }
                            commitGraph(v);
                        };
                        auto row = prism::hbox(4.0F);
                        row->add(bar, prism::Slot{1.0F});
                        row->add(number);
                        add(name.c_str(), row, "Drag the slider or type an exact value. Applies when you release or confirm.");
                    } else {
                        auto field = prism::make<prism::ColorField>(ToColor(Math::Color{shown[0], shown[1], shown[2]}));
                        field->setRgbOnly(true);
                        field->setAccessName(name);
                        bindPreview(field, Preview::Channel::GraphParameter, loaded.shaderGraph, name);
                        const std::weak_ptr<prism::ColorField> weak = field;
                        const auto saved = std::make_shared<prism::Color>(field->color());
                        field->onCommit = [&editor, absolutePath, name, graphGuid = loaded.shaderGraph, weak, saved, reportColorSaveError] {
                            if (const auto swatch = weak.lock()) {
                                const prism::Color selected = swatch->color();
                                if (selected == *saved) return;
                                const Math::Color v = FromColor(selected);
                                if (editor.SetMaterialGraphParameter(absolutePath, name, {v.r, v.g, v.b, 1.0F}, graphGuid)) {
                                    *saved = selected;
                                } else {
                                    swatch->setColor(*saved);
                                    reportColorSaveError();
                                }
                            }
                        };
                        add(name.c_str(), field, "A value of the graph: this material's own colour for it");
                    }
                }
                for (const Asset::MaterialGraphTextureSlot& slot : compiled.textureSlots) {
                    if (slot.standard) {
                        continue;   // the material's own maps above answer these
                    }
                    const std::string slotName = slot.name;
                    const auto named = loaded.graphTextures.find(slotName);
                    const Asset::AssetGuid current = named != loaded.graphTextures.end() ? named->second : Asset::AssetGuid{};
                    auto pick = prism::make<prism::Button>("Choose Camera...", prism::Icon::None, prism::ButtonStyle::Default);
                    std::weak_ptr<prism::Button> weak = pick;
                    const std::string fallback = current == Asset::AssetGuid{} ? "" : PathOfGuid(current).stem().string();
                    // Query only the small set of live captures on refresh. Walk the Outliner
                    // only when the author opens the picker or applies a camera choice.
                    struct Sources final {
                        std::size_t enabledCount = 0U;
                        Scene::Entity live = Scene::kInvalidEntity;
                        Scene::Entity disabled = Scene::kInvalidEntity;
                        bool main = false;
                    };
                    const auto providers = [this, slotName] {
                        Sources found;
                        auto& em = m_editor.m_services->GetEntityManager();
                        em.ForEach<Scene::SceneCaptureComponent>([&](Scene::Entity entity, const Scene::SceneCaptureComponent& capture) {
                            if (capture.slotName == slotName && Scene::IsSceneCaptureComponentValid(capture) &&
                                !em.HasComponent<Scene::EditorInternalEntityComponent>(entity) &&
                                em.HasComponent<Scene::CameraComponent>(entity) && em.HasComponent<Scene::WorldTransformComponent>(entity)) {
                                if (capture.enabled) {
                                    found.live = entity;
                                    found.main = em.GetComponent<Scene::CameraComponent>(entity).current;
                                    ++found.enabledCount;
                                } else {
                                    found.disabled = entity;
                                }
                            }
                        });
                        return found;
                    };
                    auto state = std::make_shared<Row>();
                    state->editor = pick.get();
                    state->sync = [this, weak, providers, fallback](const void*) {
                        if (auto button = weak.lock()) {
                            const auto sources = providers();
                            std::string label = fallback.empty() ? "Choose Camera..." : fallback + " (texture)";
                            if (sources.enabledCount == 1U) {
                                label = sources.main ? "Main camera (not live)" : "Camera: " + m_editor.GetEntityDisplayLabel(sources.live);
                            } else if (sources.enabledCount > 1U) {
                                label = "Choose one camera";
                            } else if (sources.disabled != Scene::kInvalidEntity) {
                                label = fallback.empty() ? "Camera disabled" : fallback + " (camera off)";
                            }
                            if (button->text() != label) {
                                button->setText(label);
                            }
                        }
                    };
                    state->sync(nullptr);
                    m_rows.push_back(std::move(state));

                    pick->onClick = [this, edit, slotName, weak, current, providers] {
                        const auto button = weak.lock();
                        if (!button || !m_editor.IsAuthoringCommandAllowed()) {
                            return;
                        }
                        const auto outliner = m_editor.GetEntityReferenceCandidates();
                        const auto& em = m_editor.m_services->GetEntityManager();
                        const auto sources = providers();
                        const auto cannotUse = [slotName](const Scene::IEntityManager& entities, Scene::Entity camera) -> std::string {
                            if (!entities.HasComponent<Scene::WorldTransformComponent>(camera) ||
                                !entities.HasComponent<Scene::CameraComponent>(camera)) {
                                return "No camera transform";
                            }
                            const auto& lens = entities.GetComponent<Scene::CameraComponent>(camera);
                            if (lens.current) {
                                return "Main camera";
                            }
                            if (lens.projection != Scene::CameraProjectionMode::Perspective) {
                                return "Perspective needed";
                            }
                            if (entities.HasComponent<Scene::SceneCaptureComponent>(camera)) {
                                const auto& old = entities.GetComponent<Scene::SceneCaptureComponent>(camera);
                                if (old.enabled && old.slotName != slotName) {
                                    return "Already feeds " + old.slotName;
                                }
                            }
                            return {};
                        };
                        const auto setSource = [this, slotName, cannotUse](Scene::Entity chosen) {
                            if (!m_editor.IsAuthoringCommandAllowed()) {
                                return;
                            }
                            const auto outlinerNow = m_editor.GetEntityReferenceCandidates();
                            const auto& entities = m_editor.m_services->GetEntityManager();
                            const bool choosing = chosen != Scene::kInvalidEntity;
                            if (choosing && (std::find(outlinerNow.begin(), outlinerNow.end(), chosen) == outlinerNow.end() ||
                                             !cannotUse(entities, chosen).empty())) {
                                m_editor.m_contentStatusMessage = "That camera is no longer available for " + slotName + ".";
                                return;
                            }
                            const Entry* metadata = Scene::GetSceneComponentMetadataRegistry().FindType("component.scene_capture");
                            std::vector<std::pair<Scene::Entity, Scene::SceneCaptureComponent>> changes;
                            for (const Scene::Entity entity : outlinerNow) {
                                if (!entities.HasComponent<Scene::SceneCaptureComponent>(entity)) {
                                    continue;
                                }
                                const auto& old = entities.GetComponent<Scene::SceneCaptureComponent>(entity);
                                if (entity != chosen && old.enabled && old.slotName == slotName) {
                                    auto& disabled = changes.emplace_back(entity, old).second;
                                    disabled.enabled = false;
                                }
                            }
                            if (choosing) {
                                if (entities.HasComponent<Scene::SceneCaptureComponent>(chosen)) {
                                    const auto& old = entities.GetComponent<Scene::SceneCaptureComponent>(chosen);
                                    if (!old.enabled || old.slotName != slotName) {
                                        auto& capture = changes.emplace_back(chosen, old).second;
                                        capture.enabled = true;
                                        capture.slotName = slotName;
                                    }
                                } else {
                                    // Live feeds cost another render. Start with a square,
                                    // modest resolution, editable on Scene Capture later.
                                    changes.emplace_back(chosen, Scene::SceneCaptureComponent{true, slotName, 256U, 256U, false});
                                }
                            }
                            if (changes.empty()) {
                                return;
                            }
                            std::vector<Editor::ComponentValueEdit> edits;
                            for (const auto& [entity, capture] : changes) {
                                edits.push_back({entity, metadata, &capture, true});
                            }
                            // Changing which camera owns a slot is one scene edit and
                            // does not rewrite the shared material or its thumbnail.
                            if (m_editor.SetDocumentComponentValues(edits)) {
                                m_editor.m_contentStatusMessage = choosing
                                    ? "Camera set for " + slotName + ". Save the active document."
                                    : "Live camera disabled for " + slotName + ". Save the active document.";
                            } else {
                                m_editor.m_contentStatusMessage = "Could not assign the camera for " + slotName + ".";
                            }
                        };

                        std::vector<prism::MenuItem> items;
                        std::vector<prism::MenuItem> cameras;
                        std::vector<Scene::Entity> available;
                        for (const Scene::Entity camera : outliner) {
                            if (!em.HasComponent<Scene::CameraComponent>(camera)) {
                                continue;
                            }
                            const std::string problem = cannotUse(em, camera);
                            std::string label = m_editor.GetEntityDisplayLabel(camera);
                            if (problem.empty()) {
                                available.push_back(camera);
                                bool checked = false;
                                if (em.HasComponent<Scene::SceneCaptureComponent>(camera)) {
                                    const auto& capture = em.GetComponent<Scene::SceneCaptureComponent>(camera);
                                    checked = capture.enabled && capture.slotName == slotName;
                                    if (!capture.enabled && capture.slotName == slotName) {
                                        label += " (disabled)";
                                    }
                                }
                                cameras.push_back(prism::MenuItem::Check(std::move(label), checked,
                                                                        [setSource, camera] { setSource(camera); }));
                            } else {
                                cameras.push_back(prism::MenuItem::Item(label + " (" + problem + ")", {}).disabled());
                            }
                        }
                        Scene::SceneCaptureComponent request{};
                        request.slotName = slotName;
                        // Auto-pick on an explicit click only if there is just one compatible
                        // camera and neither a live source nor a fallback to replace.
                        if (Scene::IsSceneCaptureComponentValid(request) && sources.enabledCount == 0U && available.size() == 1U &&
                            current == Asset::AssetGuid{}) {
                            setSource(available.front());
                            return;
                        }
                        if (!Scene::IsSceneCaptureComponentValid(request)) {
                            items.push_back(prism::MenuItem::Header("Camera slot name must be 1–64 bytes"));
                        } else {
                            items.push_back(prism::MenuItem::Header(cameras.empty() ? "Add a Camera3D to the Outliner"
                                                                                 : "Cameras in the Outliner"));
                            items.insert(items.end(), std::make_move_iterator(cameras.begin()), std::make_move_iterator(cameras.end()));
                            if (sources.enabledCount != 0U) {
                                items.push_back(prism::MenuItem::Item("Disable live camera", [setSource] { setSource(Scene::kInvalidEntity); }));
                            }
                        }
                        items.push_back(prism::MenuItem::Sep());
                        items.push_back(prism::MenuItem::Item("Fallback texture...", [this, edit, slotName, weak, current] {
                            PickerActions actions;
                            actions.current = PathOfGuid(current);
                            actions.empty = [this, edit, slotName] {
                                edit([&](Material& m) { m.graphTextures.erase(slotName); });
                                m_rebuildRequested = true;
                            };
                            actions.file = [this, edit, slotName](const std::filesystem::path& absolute) {
                                const Asset::AssetGuid guid = PublishPicked(absolute);
                                if (guid == Asset::AssetGuid{}) {
                                    m_editor.m_contentStatusMessage = "Could not read " + absolute.filename().string() + " as a texture.";
                                    return;
                                }
                                edit([&](Material& m) { m.graphTextures[slotName] = guid; });
                                m_rebuildRequested = true;
                            };
                            if (auto anchor = weak.lock()) {
                                ShowPicker(PickerSpecFor({".texture", ".png"}), std::move(actions), anchor->rect());
                            }
                        }));
                        prism::showMenu(std::move(items), button->rect(), prism::PopupPlacement::Below);
                    };
                    add(slotName.c_str(), pick,
                        "Choose a Camera3D for this slot in the current document. Other materials using this slot share "
                        "the live picture. The fallback texture is used when no live picture is available.");
                }
            }
        }
    }
}

} // namespace AE::Editor

namespace AE::Editor {

/// The texture's import, edited and applied by importing its source image again: colour space and
/// usage (a colour map, a normal map or a data mask), mipmaps and their filter, the largest size it
/// is kept at, compression, and the per-image fixes (invert green for the other normal-map
/// convention, premultiplied alpha). The choice is kept in the source's `.aeimport` sidecar, so a
/// later re-import (or a fresh pick of the same image) imports it the same way.
void EditorDetails::ShowTextureSettings(const std::filesystem::path& texturePath) {
    const std::filesystem::path source = Editor::FindTextureSource(texturePath);
    if (source.empty()) {
        auto note = prism::make<prism::Label>("'" + texturePath.filename().string() +
                                              "' has no source image beside it, so it cannot be imported again.");
        prism::showDialog("Texture Settings", note, {{"Close", true, nullptr}});
        return;
    }
    auto settings = std::make_shared<Asset::TextureImportSettings>(Editor::LoadTextureImportSettings(source));
    auto body = prism::vbox(6.0F);
    const auto row = [&body](const char* label, prism::Ref<prism::Widget> control, const char* tip) {
        auto line = prism::hbox(8.0F);
        auto name = prism::make<prism::Label>(label);
        auto nameBox = prism::make<prism::SizeBox>();
        nameBox->setWidthOverride(150.0F);
        nameBox->setContent(name);
        line->add(nameBox, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
        control->setTooltip(tip);
        line->add(control, prism::Slot{1.0F});
        body->add(line);
    };
    auto heading = prism::make<prism::Label>(source.filename().string());
    heading->setColor(prism::ThemeColor(&prism::Theme::textDim));
    body->add(heading);

    auto memEstimateLabel = prism::make<prism::Label>("");
    memEstimateLabel->setColor(prism::ThemeColor(&prism::Theme::textDim));
    const auto updateMemEstimate = [settings, weakMem = std::weak_ptr<prism::Label>(memEstimateLabel)] {
        if (auto lbl = weakMem.lock()) {
            const std::size_t bytes = Asset::EstimateImportedTextureMemoryBytes(
                settings->maxResolutionClamp, settings->maxResolutionClamp, *settings);
            char buf[64];
            if (bytes >= 1024U * 1024U) {
                std::snprintf(buf, sizeof(buf), "%.2f MiB (at max size)",
                              static_cast<double>(bytes) / (1024.0 * 1024.0));
            } else {
                std::snprintf(buf, sizeof(buf), "%.1f KiB (at max size)", static_cast<double>(bytes) / 1024.0);
            }
            lbl->setText(buf);
        }
    };
    updateMemEstimate();

    auto colorSpace = prism::make<prism::ComboBox>(std::vector<std::string>{"sRGB (colour)", "Linear (data)"},
                                                   settings->colorSpace == Asset::TextureAssetColorSpace::Linear ? 1 : 0);
    colorSpace->onChange = [settings](const int i) {
        settings->colorSpace = i == 1 ? Asset::TextureAssetColorSpace::Linear : Asset::TextureAssetColorSpace::Srgb;
    };
    row("Color Space", colorSpace, "sRGB for pictures and albedo; Linear for normal, roughness, metallic and other data maps.");
    const int usageIndex = settings->usage == Asset::TextureUsage::Normal ? 1 : settings->usage == Asset::TextureUsage::Data ? 2 : 0;
    auto usage = prism::make<prism::ComboBox>(std::vector<std::string>{"Color", "Normal Map", "Mask / Data"}, usageIndex);
    usage->onChange = [settings, weakSpace = std::weak_ptr<prism::ComboBox>(colorSpace)](const int i) {
        settings->usage = i == 1 ? Asset::TextureUsage::Normal : i == 2 ? Asset::TextureUsage::Data : Asset::TextureUsage::Color;
        // A normal map or a mask is data: read linear.
        if (i != 0) {
            settings->colorSpace = Asset::TextureAssetColorSpace::Linear;
            if (auto space = weakSpace.lock()) {
                space->setSelected(1);
            }
        }
    };
    row("Usage", usage, "What the image holds: a picture, a tangent-space normal map, or a mask of values.");
    auto mipmaps = prism::make<prism::CheckBox>("", settings->generateMipmaps);
    mipmaps->onChange = [settings, updateMemEstimate](const bool v) {
        settings->generateMipmaps = v;
        updateMemEstimate();
    };
    row("Generate Mipmaps", mipmaps, "Smaller copies for distant surfaces: no shimmering, faster sampling.");
    auto mipFilter = prism::make<prism::ComboBox>(std::vector<std::string>{"Smooth (box)", "Sharp (nearest)"},
                                                  settings->mipFilter == Asset::TextureMipmapFilter::Nearest ? 1 : 0);
    mipFilter->onChange = [settings](const int i) {
        settings->mipFilter = i == 1 ? Asset::TextureMipmapFilter::Nearest : Asset::TextureMipmapFilter::Box;
    };
    row("Mipmap Filter", mipFilter, "Sharp keeps hard pixel edges (pixel art); Smooth averages.");
    static const std::vector<std::uint32_t> kSizes{256U, 512U, 1024U, 2048U, 4096U, 8192U};
    int sizeIndex = 4;
    for (std::size_t i = 0U; i < kSizes.size(); ++i) {
        if (kSizes[i] == settings->maxResolutionClamp) {
            sizeIndex = static_cast<int>(i);
        }
    }
    auto maxSize = prism::make<prism::ComboBox>(std::vector<std::string>{"256", "512", "1024", "2048", "4096", "8192"}, sizeIndex);
    maxSize->onChange = [settings, updateMemEstimate](const int i) {
        settings->maxResolutionClamp = kSizes[static_cast<std::size_t>(std::clamp(i, 0, 5))];
        updateMemEstimate();
    };
    row("Max Size", maxSize, "A larger image is scaled down to this on import (memory and download size).");
    const int compressionIndex = settings->compressionMode == Asset::TextureCompressionMode::BasisETC1S   ? 1
                                 : settings->compressionMode == Asset::TextureCompressionMode::BasisUASTC ? 2
                                                                                                              : 0;
    auto compression = prism::make<prism::ComboBox>(std::vector<std::string>{"None", "Small (ETC1S)", "High Quality (UASTC)"},
                                                    compressionIndex);
    compression->onChange = [settings, updateMemEstimate](const int i) {
        settings->compressionMode = i == 1 ? Asset::TextureCompressionMode::BasisETC1S
                                    : i == 2 ? Asset::TextureCompressionMode::BasisUASTC
                                             : Asset::TextureCompressionMode::None;
        updateMemEstimate();
    };
    row("Compression", compression, "Stored compressed: far smaller on disk and in memory, at some quality.");
    row("Est. Memory", memEstimateLabel, "Estimated GPU/asset memory budget for the chosen resolution, mipmaps, and compression.");
    auto invertGreen = prism::make<prism::CheckBox>("", settings->invertGreenChannel);
    invertGreen->onChange = [settings](const bool v) { settings->invertGreenChannel = v; };
    row("Invert Green", invertGreen, "For normal maps made with the other green-channel convention.");
    auto premultiply = prism::make<prism::CheckBox>("", settings->premultiplyAlpha);
    premultiply->onChange = [settings](const bool v) { settings->premultiplyAlpha = v; };
    row("Premultiply Alpha", premultiply, "Multiplies colour by alpha on import (no dark fringes on cut-out edges).");

    prism::showDialog("Texture Settings", body,
                      {{"Cancel", false, nullptr},
                       {"Apply", true, [this, source, settings] {
                            if (!m_editor.ReimportTexture(source, *settings)) {
                                m_editor.m_contentStatusMessage = "Could not import " + source.filename().string() + " with these settings.";
                                return;
                            }
                            m_editor.m_contentStatusMessage = "Imported " + source.filename().string() + " again.";
                            m_rebuildRequested = true;
                        }}},
                      460.0F);
}

} // namespace AE::Editor
