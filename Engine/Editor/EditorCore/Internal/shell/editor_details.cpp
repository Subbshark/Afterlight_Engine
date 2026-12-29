// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "asset_type_registry.h"
#include "particle_system_asset.h"
#include "prism/EditorSurface.h"
#include "prism/InspectorControls.h"
#include "editor_details.h"
#include "editor_transform_fields.h"
#include "hierarchy_component.h"
#include "world_transform_component.h"
#include "editor_icons.h"
#include "editor_prefab_overrides.h"
#include "editor_collision_inspector_registration.h"
#include "model_animations.h"

#include "editor_asset_thumbnail.h"
#include "editor_asset_table.h"

#include "color.h"
#include "rect.h"
#include "engine_project_settings.h"
#include "scene_component_metadata.h"
#include "scene_object_type.h"
#include "ui_virtual_control_component.h"
#include "transform_component.h"
#include "vector2.h"
#include "vector3.h"
#include "asset_guid.h"
#include "i_project_file_index.h"
#include "i_asset_database.h"
#include "mesh_asset.h"
#include "mesh_component.h"
#include "terrain_3d.h"
#include "ragdoll_3d.h"
#include "skeleton_3d.h"
#include "camera_component.h"
#include "bone_attachment_3d.h"
#include "two_bone_ik_3d.h"
#include "core_variant.h"
#include "object_metadata_component.h"
#include "blueprint_value.h"

#include "prism/Cards.h"
#include "prism/Application.h"
#include "prism/Containers.h"
#include "prism/Controls.h"
#include "prism/Menu.h"
#include "prism/SearchMenu.h"
#include "prism/TextInput.h"
#include "prism/Theme.h"
#include "prism/Views.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include <cstddef>

namespace AE::Editor {
namespace {

using TypeFlags = Core::TypeMetadataPropertyFlags;

constexpr float kRadToDeg = 57.29577951F;
constexpr float kDegToRad = 0.01745329252F;

/// The component types whose authoring is not a field write (see the Inspector's own list): the
/// name routes through SetSelectedEntityName, the transform through the gesture API, and the
/// parent through reparenting in the Outliner.
constexpr std::array<std::string_view, 3> kCustomDrawn{"component.name", "component.transform",
                                                          "component.hierarchy"};

/// The object-wide engine settings every object carries (how it is processed, threaded,
/// interpolated, translated, described): kept, but collapsed, as the standard Advanced, so what the object
/// is comes first.
[[nodiscard]] bool IsAdvancedSection(const std::string_view title) {
    static constexpr std::array<std::string_view, 5> kAdvanced{"Process", "Thread Group", "Physics Interpolation", "Auto Translate",
                                                               "Editor Description"};
    return std::find(kAdvanced.begin(), kAdvanced.end(), title) != kAdvanced.end();
}

[[nodiscard]] bool IsCustomDrawn(const std::string_view typeId) {
    return std::find(kCustomDrawn.begin(), kCustomDrawn.end(), typeId) != kCustomDrawn.end();
}

/// The preview a slot of these file kinds shows beside its picker, if any.
/// An asset slot's drop target: a Asset Table item of the slot's kinds dropped on it is used
/// as if it were picked (in the document of the window it is dropped in).
class AssetSlotDrop final : public prism::Border {
public:
    AssetSlotDrop(std::function<std::filesystem::path()> contentRoot, std::vector<std::string> kinds, std::vector<Asset::AssetKind> assetKinds,
                     std::function<void(const std::filesystem::path&)> use)
        : m_contentRoot(std::move(contentRoot)), m_kinds(std::move(kinds)), m_assetKinds(std::move(assetKinds)), m_use(std::move(use)) {}
    bool onDragEnter(const prism::DragDropEvent& e) override { return Hot(Accepts(e).has_value()); }
    bool onDragOver(const prism::DragDropEvent& e) override { return Hot(Accepts(e).has_value()); }
    void onDragLeave() override { static_cast<void>(Hot(false)); }
    bool onDrop(const prism::DragDropEvent& e) override {
        static_cast<void>(Hot(false));
        const std::optional<std::filesystem::path> path = Accepts(e);
        if (!path.has_value() || !m_use) {
            return false;
        }
        m_use(*path);
        return true;
    }
    void paint(prism::Canvas& c) override {
        prism::Border::paint(c);
        if (m_hot) {
            c.strokeRoundRect(rect(), 3.0F, prism::theme().highlight, 2);
        }
    }

private:
    [[nodiscard]] bool Hot(const bool hot) {
        if (hot != m_hot) {
            m_hot = hot;
            invalidate();
        }
        return hot;
    }
    [[nodiscard]] std::optional<std::filesystem::path> Accepts(const prism::DragDropEvent& e) const {
        if (!e.operation || e.operation->tag() != EditorAssetTable::kDragTag) {
            return std::nullopt;
        }
        const std::string* relative = e.operation->getPayload<std::string>();
        if (relative == nullptr || relative->empty()) {
            return std::nullopt;
        }
        std::string extension = std::filesystem::path{*relative}.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](const unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        const std::filesystem::path candidate =
            (m_contentRoot ? m_contentRoot() : std::filesystem::path{}) / std::filesystem::path{*relative};
        const auto allowsKind = [&](const Asset::AssetKind kind) {
            return std::find(m_assetKinds.begin(), m_assetKinds.end(), kind) != m_assetKinds.end();
        };
        if (extension == ".asset" || extension == ".acast" || extension == ".arig" ||
            extension == ".astd" || extension == ".aorm" || extension == ".ashd" || extension == ".acpp") {
            const auto kind = Asset::ExpectedAssetKindForPath(candidate);
            return kind.has_value() && allowsKind(*kind) ? std::optional<std::filesystem::path>{candidate} : std::nullopt;
        }
        if (std::find(m_kinds.begin(), m_kinds.end(), extension) == m_kinds.end()) return std::nullopt;
        return candidate;
    }
    std::function<std::filesystem::path()> m_contentRoot;
    std::vector<std::string> m_kinds;
    std::vector<Asset::AssetKind> m_assetKinds;
    std::function<void(const std::filesystem::path&)> m_use;
    bool m_hot = false;
};

[[nodiscard]] prism::Ref<prism::Widget> MakeAssetDrop(std::function<std::filesystem::path()> contentRoot, prism::Ref<prism::Widget> slot,
                                                         std::vector<std::string> kinds, std::vector<Asset::AssetKind> assetKinds,
                                                         std::function<void(const std::filesystem::path&)> use) {
    auto drop = prism::make<AssetSlotDrop>(std::move(contentRoot), std::move(kinds), std::move(assetKinds), std::move(use));
    drop->setChild(std::move(slot));
    return drop;
}

[[nodiscard]] std::optional<AssetThumbnail::Kind> ThumbnailKindFor(const std::vector<std::string>& extensions) {
    const auto has = [&](const char* kind) {
        return std::find(extensions.begin(), extensions.end(), std::string(kind)) != extensions.end();
    };
    if (has(".material")) {
        return AssetThumbnail::Kind::Material;
    }
    if (has(".mesh")) {
        return AssetThumbnail::Kind::Mesh;
    }
    if (has(".texture") || has(".aorm") || has(".png")) {
        return AssetThumbnail::Kind::Texture;
    }
    return std::nullopt;
}

[[nodiscard]] std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

void Hash(std::uint64_t& h, const std::uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
}

void Hash(std::uint64_t& h, const std::string_view s) {
    for (const char c : s) {
        Hash(h, static_cast<std::uint64_t>(static_cast<unsigned char>(c)));
    }
}

[[nodiscard]] float Step(const Core::TypeMetadataProperty& property, const float fallback) {
    return property.range.enabled && property.range.step > 0.0 ? static_cast<float>(property.range.step) : fallback;
}

[[nodiscard]] prism::Color ToPrismColor(const float r, const float g, const float b) {
    const auto c = [](const float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0F, 1.0F) * 255.0F)); };
    return prism::Color(c(r), c(g), c(b), 255);
}

[[nodiscard]] Math::Vector3 FromPrismColor(const prism::Color c) {
    return Math::Vector3{static_cast<float>(c.r) / 255.0F, static_cast<float>(c.g) / 255.0F,
                            static_cast<float>(c.b) / 255.0F};
}

/// Two NumberFields side by side for a Vector2.
class Vec2Field final : public prism::Widget {
public:
    Vec2Field(const float step, const int decimals) {
        for (auto& field : m_fields) {
            field = prism::make<prism::NumberField>(0.0F, step, decimals);
            addChild(field);
        }
    }
    prism::Vec2 measure(prism::Vec2) override { return m_desired = constrain({120.0F, prism::theme().controlH}); }
    void arrange(prism::Rect r) override {
        prism::Widget::arrange(r);
        const float w = std::floor((r.w - 4.0F) * 0.5F);
        m_fields[0]->arrange(prism::Rect{r.x, r.y, w, r.h});
        m_fields[1]->arrange(prism::Rect{r.x + w + 4.0F, r.y, r.w - w - 4.0F, r.h});
    }
    bool hitSelf() const override { return false; }
    std::array<std::shared_ptr<prism::NumberField>, 2> m_fields;
};

/// A rectangle as two rows: position (X, Y) above size (W, H), in pixels.
class RectField final : public prism::Widget {
public:
    RectField() {
        const std::array<const char*, 4> labels{"X", "Y", "W", "H"};
        const prism::Theme& theme = prism::theme();
        const std::array<prism::Color, 4> colours{theme.axisX, theme.axisY, theme.textDim, theme.textDim};
        for (std::size_t i = 0; i < m_fields.size(); ++i) {
            m_fields[i] = prism::make<prism::NumberField>(0.0F, 1.0F, 0);
            m_fields[i]->setAxisLabel(labels[i], colours[i]);
            m_fields[i]->setDragSpeed(1.0F);
            addChild(m_fields[i]);
        }
        m_fields[2]->setRange(0.0F, 100000.0F);
        m_fields[3]->setRange(0.0F, 100000.0F);
    }
    prism::Vec2 measure(prism::Vec2) override { return m_desired = constrain({120.0F, prism::theme().controlH * 2.0F + 4.0F}); }
    void arrange(prism::Rect r) override {
        prism::Widget::arrange(r);
        const float w = std::floor((r.w - 4.0F) * 0.5F);
        const float h = prism::theme().controlH;
        for (std::size_t i = 0; i < m_fields.size(); ++i) {
            const float x = (i % 2U == 0U) ? r.x : r.x + w + 4.0F;
            const float y = (i < 2U) ? r.y : r.y + h + 4.0F;
            m_fields[i]->arrange(prism::Rect{x, y, i % 2U == 0U ? w : r.w - w - 4.0F, h});
        }
    }
    bool hitSelf() const override { return false; }
    [[nodiscard]] Math::Rect Value() const {
        return Math::Rect{Math::Vector2{m_fields[0]->value(), m_fields[1]->value()},
                             Math::Vector2{m_fields[2]->value(), m_fields[3]->value()}};
    }
    std::array<std::shared_ptr<prism::NumberField>, 4> m_fields;
};

class InspectorBackdrop final : public prism::Border {
public:
    void paint(prism::Canvas& canvas) override {
        const auto& theme = prism::theme();
        canvas.fillRect(rect(), prism::editor_surface::backdrop(theme));
        Border::paint(canvas);
    }
};

class InspectorIdentityMark final : public prism::Widget {
public:
    using Kind = Scene::Objects::SceneObjectKind;
    explicit InspectorIdentityMark(std::function<std::optional<Kind>()> objectKind)
        : m_objectKind(std::move(objectKind)) {}
    prism::Vec2 measure(prism::Vec2) override { return m_desired = constrain({30.0F, 30.0F}); }
    void paint(prism::Canvas& canvas) override {
        const auto& theme = prism::theme();
        const auto box = rect();
        const auto mid = box.center();
        const prism::Rect mark{std::round(mid.x - 10.0F), std::round(mid.y - 10.0F), 20.0F, 20.0F};
        if (const auto kind = m_objectKind()) {
            if (const auto icon = m_icons.Object(*kind, 20); icon) {
                canvas.blitBlend(icon.pixels, icon.size, icon.size, icon.size, mark);
                return;
            }
        }
        prism::drawIcon(canvas, prism::Icon::Properties, mark, theme.textBright);
    }
    bool hitSelf() const override { return false; }
private:
    std::function<std::optional<Kind>()> m_objectKind;
    EditorIcons m_icons;
};

} // namespace

prism::Ref<prism::Widget> WithAssetDrop(std::function<std::filesystem::path()> contentRoot, prism::Ref<prism::Widget> slot,
                                           std::vector<std::string> kinds, std::vector<Asset::AssetKind> assetKinds,
                                           std::function<void(const std::filesystem::path&)> use) {
    return MakeAssetDrop(std::move(contentRoot), std::move(slot), std::move(kinds), std::move(assetKinds), std::move(use));
}

EditorDetails::EditorDetails(Editor& editor) : m_editor(editor) {}

EditorDetails::~EditorDetails() = default;

prism::Ref<prism::Widget> EditorDetails::Build() {
    auto page = prism::vbox(4.0F);
    page->setPadding(prism::Margin(8.0F, 5.0F, 8.0F, 6.0F));

    m_title = prism::make<prism::Label>("Nothing selected", prism::FontRole::Semibold);
    m_title->setColor(prism::ThemeColor(&prism::Theme::textBright));
    m_subtitle = prism::make<prism::Label>("Select an object in the Outliner or the Viewport.", prism::FontRole::Small);
    m_subtitle->setColor(prism::ThemeColor(&prism::Theme::textDim));
    auto identityText = prism::vbox(1.0F);
    identityText->add(m_title);
    identityText->add(m_subtitle);
    auto identity = prism::hbox(8.0F);
    identity->add(prism::make<InspectorIdentityMark>([this]() -> std::optional<Scene::Objects::SceneObjectKind> {
        if (!m_editor.HasSingleDocumentSelection() || !m_editor.IsDocumentEntity(m_entity)) return std::nullopt;
        return Scene::ResolveSceneObjectKind(m_editor.m_services->GetEntityManager(), m_entity);
    }), prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    identity->add(identityText, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});
    auto header = prism::make<prism::Border>();
    header->setChild(identity).setPadding(prism::Margin(3.0F, 6.0F, 3.0F, 8.0F));
    page->add(header);

    m_search = prism::makeSearchField("Search properties");
    m_search->setText(m_filter);
    m_search->onChanged = [this](const std::string& value) {
        m_filter = Lower(value);
        m_signature = 0;
    };
    const std::weak_ptr<prism::TextInput> search = m_search;
    auto browse = prism::makeInspectorSearchOptionsButton();
    const std::weak_ptr<prism::Button> anchor = browse;
    browse->onClick = [this, search, anchor] {
        const auto button = anchor.lock();
        if (!button) return;
        std::vector<prism::MenuItem> items;
        const auto add = [&](std::string label, std::string query) {
            const bool selected = Lower(query) == m_filter;
            items.push_back(prism::MenuItem::Check(std::move(label), selected,
                [search, query = std::move(query)] {
                    if (auto field = search.lock()) field->setText(query, true);
                }));
        };
        add("All properties", "");
        if (m_grid) {
            items.push_back(prism::MenuItem::Sep());
            items.push_back(prism::MenuItem::Item("Expand All", [this] { if (m_grid) m_grid->setAllExpanded(true); }));
            items.push_back(prism::MenuItem::Item("Collapse All", [this] { if (m_grid) m_grid->setAllExpanded(false); }));
            items.push_back(prism::MenuItem::Item("Reset Layout", [this] { if (m_grid) m_grid->resetExpansion(); }));
        }
        const Scene::Entity entity = m_editor.GetSelectedEntity();
        if (m_editor.HasSingleDocumentSelection() && m_editor.IsDocumentEntity(entity)) {
            items.push_back(prism::MenuItem::Sep());
            items.push_back(prism::MenuItem::Header("OBJECT SECTIONS"));
            add("Object", "Name");
            const auto& em = m_editor.m_services->GetEntityManager();
            const auto snapshot = Scene::GetSceneComponentMetadataRegistry().GetSnapshot();
            const bool widget = std::any_of(snapshot.entries.begin(), snapshot.entries.end(), [&](const Entry& entry) {
                return entry.typeId.ToString().starts_with("component.ui_") && em.HasComponent(entity, entry.typeIndex);
            });
            if (!widget && em.HasComponent<Scene::TransformComponent>(entity)) add("Transform", "Transform");
            std::vector<std::string> titles;
            for (const Entry& entry : snapshot.entries) {
                if (IsCustomDrawn(entry.typeId.ToString()) || !em.HasComponent(entity, entry.typeIndex)) continue;
                const void* instance = em.GetComponentPointer(entity, entry.typeIndex);
                const std::string title = entry.sectionTitle ? std::string(entry.sectionTitle(instance)) : entry.displayName;
                if (!title.empty() && !IsAdvancedSection(title)) titles.push_back(title);
            }
            std::sort(titles.begin(), titles.end());
            titles.erase(std::unique(titles.begin(), titles.end()), titles.end());
            for (const auto& title : titles) add(title, title);
        }
        prism::showMenu(std::move(items), button->rect(), prism::PopupPlacement::Below);
    };
    auto tools = prism::hbox(6.0F);
    tools->add(m_search, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Fill});
    tools->add(browse, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Fill});
    page->add(tools);

    m_grid = prism::make<prism::PropertyGrid>();
    m_grid->setStackNarrow(true);
    m_grid->setSectionCards(true);
    auto scroll = prism::make<prism::ScrollView>();
    scroll->setContent(m_grid);
    page->add(scroll, prism::Slot{1.0F});
    auto backdrop = prism::make<InspectorBackdrop>();
    backdrop->setChild(page);
    return backdrop;
}

prism::Ref<prism::Widget> EditorDetails::BuildAssetReference(
    prism::Ref<AssetThumbnail> thumbnail, prism::Ref<prism::Button> picker, PickerSpec spec,
    std::function<void(const std::filesystem::path&)> assign, std::function<void()> clear) {
    const auto target=m_editor.GetSelectedEntity();
    const auto targetValid=[this,target] { return m_editor.GetSelectedEntity()==target; };
    // The existing picker retains all import, shape, and custom-material actions.
    picker->setIcon(prism::Icon::ChevronDown);
    // The owning property already identifies the asset category. Keep the slot compact:
    // thumbnail + picker above the three commands; no repeated type/placeholder line.
    auto selected=prism::make<prism::Button>("",prism::Icon::ChevronLeft,prism::ButtonStyle::Flat);
    selected->setTooltip("Use Selected Asset");
    selected->onClick=[this,spec,assign,targetValid] {
        if(!targetValid() || !m_editor.m_selectedProjectFile || !assign)return;
        const auto& item=*m_editor.m_selectedProjectFile;
        if(item.kind==Asset::ProjectFileEntryKind::Directory)return;
        auto path=m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot/item.relativePath;
        const auto kind=Asset::ExpectedAssetKindForPath(path);
        if(kind && !spec.assetKinds.empty() && std::find(spec.assetKinds.begin(),spec.assetKinds.end(),*kind)==spec.assetKinds.end())return;
        std::string ext=Lower(path.extension().string());
        if(std::find(spec.loadable.begin(),spec.loadable.end(),ext)==spec.loadable.end() && !kind)return;
        assign(path);
    };
    auto find=prism::make<prism::Button>("",prism::Icon::Search,prism::ButtonStyle::Flat);
    find->setTooltip("Find in Asset Table");
    std::weak_ptr<AssetThumbnail> weak=thumbnail;
    find->onClick=[this,weak] {
        auto thumb=weak.lock();if(!thumb || thumb->relativePath().empty())return;
        const auto snapshot=m_editor.m_services->GetProjectFileIndex().GetSnapshot();
        for(const auto& file:snapshot.entries) if(file.relativePath==thumb->relativePath()) {
            m_editor.m_assetTableDirectory=file.relativePath.parent_path();
            m_editor.m_assetTableShelf.clear();m_editor.m_contentSelection.Clear();
            m_editor.m_selectedProjectFile=file;break;
        }
    };
    auto reset=prism::make<prism::Button>("",prism::Icon::Undo,prism::ButtonStyle::Flat);
    reset->setTooltip("Reset to Default");
    reset->onClick=[clear,targetValid]{if(clear && targetValid())clear();};
    return prism::make<prism::CompactAssetReference>(thumbnail,picker,
        std::array<prism::Ref<prism::Button>,3>{selected,find,reset});
}

bool EditorDetails::MatchesFilter(const std::string& text) const {
    return m_filter.empty() || Lower(text).find(m_filter) != std::string::npos;
}

std::uint64_t EditorDetails::StructureSignature(const Scene::Entity entity) const {
    std::uint64_t h = 1469598103934665603ULL;
    Hash(h, (static_cast<std::uint64_t>(entity.index) << 32U) | entity.generation);
    Hash(h, m_filter);
    Hash(h, static_cast<std::uint64_t>(PrefabOverridesInspector().fields));
    Hash(h, CollisionInspectorOwner() ? 1U : 0U);
    Hash(h, static_cast<std::uint64_t>(m_editor.m_selectedEntities.size()));
    Hash(h, static_cast<std::uint64_t>(m_editor.m_playModeState));
    Hash(h, m_editor.IsAuthoringCommandAllowed() ? 1U : 0U);
    if (!m_editor.IsDocumentEntity(entity)) {
        if (m_editor.m_selectedProjectFile.has_value()) {
            Hash(h, m_editor.m_selectedProjectFile->relativePath.generic_string());
        }
        return h;
    }
    const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
    // The registry is copied (and sorted) only when it changed, not every frame.
    static std::uint64_t s_registryGeneration = ~0ULL;
    static Core::TypeMetadataSnapshot s_registry;
    const auto& registry = Scene::GetSceneComponentMetadataRegistry();
    if (registry.GetGeneration() != s_registryGeneration) {
        s_registry = registry.GetSnapshot();
        s_registryGeneration = registry.GetGeneration();
    }
    for (const Entry& snapshot : s_registry.entries) {
        if (!em.HasComponent(entity, snapshot.typeIndex)) {
            continue;
        }
        Hash(h, static_cast<std::uint64_t>(std::hash<std::type_index>{}(snapshot.typeIndex)));
        // Visibility rules read values (a field shown only for one mode): a change re-lays the rows.
        const void* const instance = em.GetComponentPointer(entity, snapshot.typeIndex);
        for (const Property& property : snapshot.properties) {
            const bool visible = !property.flags.Has(TypeFlags::Hidden) &&
                                 (property.isVisible == nullptr || property.isVisible(instance));
            Hash(h, visible ? 1U : 0U);
            // An asset slot's value decides which material section follows it.
            if (property.typeId == Scene::kPropertyTypeAssetGuid && instance != nullptr) {
                Asset::AssetGuid value{};
                property.getValue(instance, &value);
                Hash(h, value.value);
            } else if (property.typeId == Scene::kPropertyTypeString && instance != nullptr &&
                       (property.customDrawerId == "file:material" || property.customDrawerId == "file:particle-system")) {
                std::string value;
                property.getValue(instance, &value);
                Hash(h, value);
            }
            if(property.customDrawerId=="vfx-parameters" && instance!=nullptr && visible) {
                const auto& emitter=*static_cast<const Scene::ParticleEmitterComponent*>(instance);
                const auto path=m_editor.m_services->GetProjectFileIndex().GetContentRoot()/emitter.systemAssetPath;
                const auto now=std::chrono::steady_clock::now();
                const bool changedPath=path!=m_vfxSchemaPath;
                if(changedPath || now>=m_vfxSchemaCheck) {
                    std::error_code ec;
                    const auto stamp=std::filesystem::last_write_time(path,ec);
                    bool exists=!ec;
                    const auto size=exists?std::filesystem::file_size(path,ec):0U;
                    exists=exists&&!ec;
                    if(changedPath || exists!=m_vfxSchemaExists ||
                       (exists && (stamp!=m_vfxSchemaWrite || size!=m_vfxSchemaSize)))
                        ++m_vfxSchemaRevision;
                    m_vfxSchemaPath=path;m_vfxSchemaWrite=stamp;m_vfxSchemaSize=size;
                    m_vfxSchemaExists=exists;m_vfxSchemaCheck=now+std::chrono::milliseconds(500);
                }
                Hash(h,m_vfxSchemaRevision);
                Hash(h,static_cast<std::uint64_t>(emitter.parameterOverrides.size()));
                for(const auto& value:emitter.parameterOverrides) {
                    Hash(h,value.name);
                    Hash(h,static_cast<std::uint64_t>(value.type));
                    Hash(h,std::bit_cast<std::uint32_t>(value.value.x));
                    Hash(h,std::bit_cast<std::uint32_t>(value.value.y));
                    Hash(h,std::bit_cast<std::uint32_t>(value.value.z));
                    Hash(h,std::bit_cast<std::uint32_t>(value.alpha));
                }
            }
            // A skeleton's bones are drawn as a tree: a new source re-lays it.
            if (property.customDrawerId == "skeleton-source" && instance != nullptr) {
                const auto& skeleton = *static_cast<const Scene::Skeleton3DComponent*>(instance);
                Hash(h, skeleton.skeletonAssetPath);
                Hash(h, static_cast<std::uint64_t>(skeleton.bones.size()));
            }
        }
        if (snapshot.typeIndex == std::type_index(typeid(Scene::Ragdoll3DComponent)) && instance != nullptr) {
            const auto& ragdoll = *static_cast<const Scene::Ragdoll3DComponent*>(instance);
            Hash(h, static_cast<std::uint64_t>(ragdoll.bones.size()));
            Hash(h, ragdoll.initialized ? 1U : 0U);
            Hash(h, ragdoll.editorPreviewSimulating ? 1U : 0U);
            Hash(h, static_cast<std::uint64_t>(m_selectedRagdollBoneIndex));
        }
    }
    return h;
}

bool EditorDetails::IsBeingEdited(const Row& row) const {
    if (row.editing) {
        return true;
    }
    if (row.editor == nullptr || !prism::Application::exists()) {
        return false;
    }
    const prism::Widget* const focus = prism::Application::get().focus();
    return focus != nullptr && focus->isDescendantOf(row.editor);
}

void EditorDetails::Refresh() {
    if (!m_grid) {
        return;
    }
    const Scene::Entity entity = m_editor.GetSelectedEntity();
    const std::uint64_t signature = StructureSignature(entity);
    if (signature != m_signature || entity != m_entity || m_rebuildRequested) {
        m_rebuildRequested = false;
        m_signature = signature;
        m_entity = entity;
        Rebuild(entity);
        return;
    }
    const bool hasEntity = m_editor.IsDocumentEntity(entity);
    // Same rows: show the values as they are now (a gizmo drag, an undo, a script, or a live
    // material preview refresh), except the one the author is editing.
    const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
    for (const std::shared_ptr<Row>& row : m_rows) {
        if (!row->sync || IsBeingEdited(*row)) {
            continue;
        }
        const void* instance = nullptr;
        if (row->entry != nullptr) {
            if (!hasEntity || !em.HasComponent(entity, row->entry->typeIndex)) {
                continue;
            }
            instance = em.GetComponentPointer(entity, row->entry->typeIndex);
        }
        row->sync(instance);
    }
}

void EditorDetails::Rebuild(const Scene::Entity entity) {
    m_grid->clear();
    std::string scope = std::to_string(entity.index) + ":" + std::to_string(entity.generation);
    if (!m_editor.IsDocumentEntity(entity) && m_editor.m_selectedProjectFile)
        scope = m_editor.m_selectedProjectFile->relativePath.generic_string();
    m_grid->setExpansionScope(std::move(scope));
    m_grid->setFilter(m_filter);
    m_rows.clear();
    if (m_editor.m_selectedEntities.empty() || !m_editor.IsDocumentEntity(entity)) {
        if (m_editor.m_selectedProjectFile.has_value() && !m_editor.m_selectedProjectFile->relativePath.empty()) {
            const auto& file = *m_editor.m_selectedProjectFile;
            const auto itemType = m_editor.GetAssetTableEntryType(file);
            m_title->setText(file.relativePath.filename().string());
            m_subtitle->setText(Editor::GetAssetTableItemTypeLabel(itemType));
            const int section = m_grid->addCategory("Asset");
            m_grid->addRow(section, "Path", prism::make<prism::Label>(file.relativePath.generic_string()));
            m_grid->addRow(section, "Registered",
                           prism::make<prism::Label>(file.registeredAssetGuid.has_value() ? "Yes" : "No"));
            if (itemType == Editor::AssetTableItemType::Material) {
                const auto snapshot = m_editor.m_services->GetProjectFileIndex().GetSnapshot();
                const std::filesystem::path matPath = snapshot.contentRoot / file.relativePath;
                auto preview = prism::make<AssetThumbnail>(m_editor, AssetThumbnail::Kind::Material, 96.0F);
                preview->setAsset(matPath);
                std::weak_ptr<AssetThumbnail> weakPreview = preview;
                auto previewRow = std::make_shared<Row>();
                previewRow->sync = [weakPreview](const void*) {
                    if (auto t = weakPreview.lock()) {
                        t->refresh();
                    }
                };
                previewRow->editor = preview.get();
                m_rows.push_back(std::move(previewRow));
                m_grid->addRow(section, "Preview", std::move(preview), "Live PBR material preview (click to enlarge).");
                AddMaterialSection(matPath, "Material");
            }
            return;
        }
        m_title->setText("Nothing selected");
        m_subtitle->setText("Select an object in the Outliner or the Viewport.");
        return;
    }
    if (!m_editor.HasSingleDocumentSelection()) {
        m_title->setText(std::to_string(m_editor.m_selectedEntities.size()) + " objects selected");
        m_subtitle->setText("Active: " + m_editor.GetEntityDisplayLabel(entity) +
                            " - editing applies to a single object.");
        return;
    }

    m_title->setText(m_editor.GetEntityDisplayLabel(entity));
    m_subtitle->setText(std::string(m_editor.GetObjectTypeName(entity)));
    const bool authoring = m_editor.IsAuthoringCommandAllowed();
    const bool simulating = m_editor.m_playModeState != EditorPlayModeState::Edit;

    AddPrefabOverridesSection(entity);
    AddCollisionInspector(entity);

    // The object's own row: its name (renaming owns uniqueness and its own history entry).
    if (MatchesFilter("Name")) {
        const int object = m_grid->addCategory("Object");
        auto name = prism::make<prism::TextInput>(m_editor.GetEntityDisplayLabel(entity));
        name->setEnabled(authoring);
        name->onCommit = [this](const std::string& text) { static_cast<void>(m_editor.SetSelectedEntityName(text)); };
        auto row = std::make_shared<Row>();
        row->editor = name.get();
        std::weak_ptr<prism::TextInput> weak = name;
        row->sync = [this, weak](const void*) {
            if (auto field = weak.lock()) {
                const std::string label = m_editor.GetEntityDisplayLabel(m_editor.GetSelectedEntity());
                if (field->text() != label) {
                    field->setText(label);
                }
            }
        };
        m_rows.push_back(row);
        m_grid->addRow(object, "Name", name);
    }

    const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
    // Sections in the Inspector's order: by declared section order, then type id.
    const Core::TypeMetadataRegistry& registry = Scene::GetSceneComponentMetadataRegistry();
    std::vector<const Entry*> entries;
    for (const Entry& snapshot : registry.GetSnapshot().entries) {
        const Entry* const stable = registry.FindType(snapshot.typeId);
        if (stable != nullptr && em.HasComponent(entity, stable->typeIndex)) {
            entries.push_back(stable);
        }
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry* a, const Entry* b) {
        return a->order != b->order ? a->order < b->order : a->typeId.ToString() < b->typeId.ToString();
    });
    // A nested type is drawn under the first of its hosts the entity carries (as the Inspector
    // does), and in its own place when it carries none.
    const auto hostOf = [&](const Entry* child) -> const Entry* {
        for (const auto& hostId : child->nestedUnderTypeIds) {
            for (const Entry* candidate : entries) {
                if (candidate->typeId == hostId && !IsCustomDrawn(candidate->typeId.ToString())) {
                    return candidate;
                }
            }
        }
        return nullptr;
    };
    std::vector<const Entry*> ordered;
    for (const Entry* entry : entries) {
        if (hostOf(entry) != nullptr) {
            continue;
        }
        ordered.push_back(entry);
        for (const Entry* child : entries) {
            if (hostOf(child) == entry) {
                ordered.push_back(child);
            }
        }
    }
    entries = std::move(ordered);

    std::unordered_set<std::string> shownMaterials;
    const auto addUniqueMaterial = [&](const std::filesystem::path& matPath, const std::string& slotLabel) {
        if (matPath.empty()) {
            return;
        }
        std::error_code ec;
        const std::filesystem::path canonical = std::filesystem::weakly_canonical(matPath, ec);
        const std::string key = (ec ? matPath.lexically_normal() : canonical).generic_string();
        if (shownMaterials.insert(key).second) {
            AddMaterialSection(matPath, slotLabel);
        }
    };

    bool transformDone = false;
    // A widget is placed by its rect (and anchors), not by a 3D transform: the transform is not shown.
    const bool widget = std::any_of(entries.begin(), entries.end(), [](const Entry* const entry) {
        return entry->typeId.ToString().starts_with("component.ui_");
    });
    const bool hasTransform = !widget && em.HasComponent<Scene::TransformComponent>(entity);
    for (const Entry* const entry : entries) {
        const std::string_view typeId = entry->typeId.ToString();
        if (!transformDone && hasTransform && entry->order > Scene::kSectionOrderTransform) {
            AddTransform(-1, entity);
            transformDone = true;
        }
        if (IsCustomDrawn(typeId)) {
            continue;
        }
        const void* const instance = em.GetComponentPointer(entity, entry->typeIndex);
        const std::string title = entry->sectionTitle != nullptr ? std::string(entry->sectionTitle(instance)) : entry->displayName;
        const bool sectionMatches = MatchesFilter(title);
        int category = -1;
        std::string group;
        for (const Property& property : entry->properties) {
            const bool visible = !property.flags.Has(TypeFlags::Hidden) &&
                                 (property.isVisible == nullptr || property.isVisible(instance));
            if (!visible || (property.flags.Has(TypeFlags::RuntimeState) && !simulating)) {
                continue;
            }
            // The shape of a collider the Terrain generated is not a setting; Layer, Mask and Friction stay.
            if (entry->typeIndex == std::type_index(typeid(Scene::ColliderComponent)) && property.name == "shapeType" &&
                em.HasComponent<Scene::Terrain3DComponent>(entity) &&
                static_cast<const Scene::ColliderComponent*>(instance)->shapeType == Scene::ColliderShapeType::Heightfield) {
                continue;
            }
            const bool companion = std::any_of(entry->properties.begin(), entry->properties.end(),
                                               [&](const Property& other) { return other.resolvedByProperty == property.name; });
            if (companion) {
                continue;
            }
            const std::string label = property.displayName.empty() ? property.name : property.displayName;
            if (!sectionMatches && !MatchesFilter(label) && !MatchesFilter(property.section) &&
                property.customDrawerId!="vfx-parameters") {
                continue;
            }
            if (category < 0 || property.section != group) {
                group = property.section;
                category = m_grid->addCategory(group.empty() ? title : title + " / " + group, !IsAdvancedSection(title));
            }
            AddProperty(category, *entry, property, instance, authoring && property.IsAuthoringWritable());
        }
        for (const auto& [path, slot] : m_pendingMaterials) {
            addUniqueMaterial(path, slot);
        }
        m_pendingMaterials.clear();
        if (entry->typeIndex == std::type_index(typeid(Scene::CameraComponent))) {
            AddCameraPreview(entity);
        }
        if (entry->typeIndex == std::type_index(typeid(Scene::Ragdoll3DComponent))) {
            AddRagdollBuilder(entity);
        }
        if (entry->typeIndex == std::type_index(typeid(Scene::ColliderComponent))) {
            AddColliderFit(entity);
        }
    }
    // A model's own materials (one per surface), edited in place like a slot's.
    if (em.HasComponent<Scene::MeshComponent>(entity)) {
        if (const auto mesh = m_editor.LoadEntityMeshAsset(entity); mesh) {
            for (std::size_t i = 0; i < mesh->materialGuids.size(); ++i) {
                const std::filesystem::path path = m_editor.m_services->GetAssetDatabase().Resolve(mesh->materialGuids[i]);
                if (!path.empty()) {
                    addUniqueMaterial(path, "Surface " + std::to_string(i));
                }
            }
        }
    }
    if (!transformDone && hasTransform) {
        AddTransform(-1, entity);
    }
}

void EditorDetails::AddTransform(int category, const Scene::Entity entity) {
    // PropertyGrid is the single matching authority for every Transform row, including
    // compound names such as Absolute Location and the collapsed Advanced section.
    if (category < 0) {
        category = m_grid->addCategory("Transform", true);
    }
    const bool authoring = m_editor.IsAuthoringCommandAllowed();

    struct Axis final {
        const char* label;
        EditorToolSessionMode mode;
        float step;
    };
    static constexpr std::array<Axis, 3> kRows{{
        {"Location", EditorToolSessionMode::Translate, 0.01F},
        {"Rotation", EditorToolSessionMode::Rotate, 0.5F},
        {"Scale", EditorToolSessionMode::Scale, 0.01F},
    }};
    using TransformFields::Channel;
    static constexpr std::array<Channel, 3> channels{Channel::Location, Channel::Rotation, Channel::Scale};
    for (std::size_t which = 0; which < kRows.size(); ++which) {
        auto controls=prism::makeTransformRowControls(kRows[which].step,which==1,which==2,m_transformWorld[which],m_scaleLocked);
        auto field=controls.field;
        auto mode=controls.mode;
        mode->setTooltip("Choose the coordinate space for this row; parent inheritance stays unchanged");
        field->setEnabled(authoring);
        auto row = std::make_shared<Row>();
        row->editor = field.get();
        std::weak_ptr<Row> weakRow = row;
        std::weak_ptr<prism::Vec3Field> weakField = field;
        std::weak_ptr<prism::ComboBox> weakMode = mode;
        const auto current = [this, entity](Scene::TransformComponent& out) {
            const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
            if (m_editor.GetSelectedEntity() != entity || !m_editor.IsDocumentEntity(entity) ||
                !em.HasComponent<Scene::TransformComponent>(entity)) return false;
            out = em.GetComponent<Scene::TransformComponent>(entity);
            return true;
        };
        // Resolve the same composing parent as the scene graph, respecting top-level transforms.
        const auto parentFor = [this, entity, which](const Scene::TransformComponent& t,
                              std::optional<Math::Trs>& parent) {
            parent.reset();
            const bool inherits=which==0?t.InheritsLocation():which==1?t.InheritsRotation():t.InheritsScale();
            if (!m_transformWorld[which] || !inherits) return true;
            const auto& em = m_editor.m_services->GetEntityManager();
            if (!em.HasComponent<Scene::HierarchyComponent>(entity)) return false;
            const auto parentEntity = em.GetComponent<Scene::HierarchyComponent>(entity).parent;
            if (parentEntity == Scene::kInvalidEntity) return true;
            const auto world = m_editor.TryGetComposingParentWorld(parentEntity);
            if (!world || world->dirty || !Scene::IsWorldTransformComponentValid(*world)) return false;
            parent = Scene::ToWorldTrs(*world);
            return true;
        };
        const auto ptr = [](const std::optional<Math::Trs>& parent) { return parent ? &*parent : nullptr; };
        mode->onChange = [this, which, weakRow](int selection) {
            if (m_editor.GetToolSessionPhase() == EditorToolSessionPhase::Previewing)
                static_cast<void>(m_editor.CommitTransformGesture());
            m_transformWorld[which] = selection == 1;
            if (auto r=weakRow.lock()) { r->editing=false; if (r->sync) r->sync(nullptr); }
        };
        field->onBegin = [this, weakRow, gesture = kRows[which].mode] {
            if (auto r = weakRow.lock()) r->editing = true;
            if (m_editor.GetToolSessionPhase() == EditorToolSessionPhase::Previewing)
                static_cast<void>(m_editor.CommitTransformGesture());
            static_cast<void>(m_editor.BeginTransformGesture(gesture));
        };
        field->onChange = [this, current, parentFor, ptr, which](const int axis, const float number) {
            Scene::TransformComponent t{};
            std::optional<Math::Trs> parent;
            Math::Vector3 value{};
            if (!current(t) || !parentFor(t,parent) || !TransformFields::Read(t,channels[which],ptr(parent),value)) return;
            float& edited = axis == 0 ? value.x : axis == 1 ? value.y : value.z;
            if (which == 2 && m_scaleLocked) {
                const float before=edited;
                if (std::abs(before)>1e-6F) {
                    const float factor=number/before;
                    value={value.x*factor,value.y*factor,value.z*factor};
                } else value={number,number,number};
            } else edited=which==1 ? number*kDegToRad : number;
            if (!TransformFields::Write(t,channels[which],ptr(parent),value)) return;
            if (m_editor.GetToolSessionPhase() == EditorToolSessionPhase::Previewing)
                static_cast<void>(m_editor.PreviewTransformGestureValue(t));
            else static_cast<void>(m_editor.SetSelectedLocalTransform(t));
        };
        field->onCommit = [this, weakRow] {
            if (m_editor.GetToolSessionPhase() == EditorToolSessionPhase::Previewing)
                static_cast<void>(m_editor.CommitTransformGesture());
            if (auto r=weakRow.lock()) { r->editing=false; if(r->sync) r->sync(nullptr); }
        };
        // Keep all controls in the label header and reserve the whole lower row for the numbers.
        auto reset = controls.reset;
        reset->setTooltip(which==2 ? "Reset scale to one in the selected space" : "Reset to zero in the selected space");
        reset->onClick = [this,current,parentFor,ptr,which] {
            Scene::TransformComponent t{};
            std::optional<Math::Trs> parent;
            const Math::Vector3 value=which==2 ? Math::Vector3{1.F,1.F,1.F} : Math::Vector3{};
            if (current(t) && parentFor(t,parent) && TransformFields::Write(t,channels[which],ptr(parent),value))
                static_cast<void>(m_editor.SetSelectedLocalTransform(t));
        };
        auto key = controls.key;
        key->setTooltip("Key this object's transform at the Sequencer's playhead");
        key->onClick = [this] { static_cast<void>(m_editor.KeyAnimationTimelineObject()); };
        key->setVisible(false);
        std::weak_ptr<prism::Button> weakKey=key, weakReset=reset;
        auto labelTools=controls.header;
        if (which == 2) {
            auto lock=controls.lock;
            lock->setTooltip("Lock: X, Y and Z scale together. Off: one axis at a time");
            std::weak_ptr<prism::Button> weakLock=lock;
            lock->onToggle=[this,weakLock](bool on){m_scaleLocked=on;if(auto l=weakLock.lock())l->setIcon(on?prism::Icon::Lock:prism::Icon::Unlock);};
            m_scaleLockButton=lock;
        }
        row->sync=[this,current,parentFor,ptr,weakField,weakKey,weakReset,weakMode,which,authoring](const void*) {
            if (auto k=weakKey.lock()) {
                const bool keyable=m_editor.CanKeyAnimationTimelineObject(m_editor.GetSelectedEntity());
                k->setVisible(keyable);
                const bool keyed=keyable && m_editor.HasAnimationTimelineObjectKeyAtPlayhead();
                if(keyable && keyed!=k->checked()){k->setCheckable(true);k->setChecked(keyed);}
            }
            auto f=weakField.lock();
            if(!f)return;
            Scene::TransformComponent t{};
            std::optional<Math::Trs> parent;
            Math::Vector3 value{};
            const bool valid=current(t) && parentFor(t,parent) && TransformFields::Read(t,channels[which],ptr(parent),value);
            // A singular frame cannot be edited in world space. Do not write bogus values.
            bool writable=valid && authoring;
            if (writable && parent && which!=1) {
                const auto scale=parent->scale;
                writable=std::abs(scale.x)>1e-6F && std::abs(scale.y)>1e-6F && std::abs(scale.z)>1e-6F;
            }
            f->setEnabled(writable);
            const bool inherits=which==0?t.InheritsLocation():which==1?t.InheritsRotation():t.InheritsScale();
            if(auto m=weakMode.lock()) {
                m->setSelected(!inherits || m_transformWorld[which] ? 1 : 0);
                m->setEnabled(inherits);
            }
            const auto locks=TransformFields::Locks(t,channels[which]);
            for(int axis=0;axis<3;++axis) f->setAxisEnabled(axis, parent ? locks!=7U : (locks & (1U<<axis))==0U);
            if(auto reset=weakReset.lock()) {
                const float d=which==2 ? 1.F : 0.F;
                reset->setEnabled(writable && locks!=7U && (std::abs(value.x-d)>1e-5F||std::abs(value.y-d)>1e-5F||std::abs(value.z-d)>1e-5F));
            }
            if(!valid)return;
            if(which==1)value={value.x*kRadToDeg,value.y*kRadToDeg,value.z*kRadToDeg};
            if(std::abs(f->get(0)-value.x)>1e-5F||std::abs(f->get(1)-value.y)>1e-5F||std::abs(f->get(2)-value.z)>1e-5F)
                f->setValue(value.x,value.y,value.z);
        };
        row->sync(nullptr);
        m_rows.push_back(row);
        m_grid->addStackedRow(category,kRows[which].label,field,"Edit in Relative or World coordinates",labelTools);
    }
    AddAdvancedTransform(entity);
}

void EditorDetails::AddAdvancedTransform(Scene::Entity entity) {
    const int category=m_grid->addCategory("Transform / Advanced",false);
    auto ui=prism::addAdvancedTransformControls(*m_grid,category);
    const bool authoring=m_editor.IsAuthoringCommandAllowed();
    using T=Scene::TransformComponent;
    const auto current=[this,entity](T& out) {
        const auto& em=m_editor.m_services->GetEntityManager();
        if(m_editor.GetSelectedEntity()!=entity || !m_editor.IsDocumentEntity(entity) || !em.HasComponent<T>(entity))return false;
        out=em.GetComponent<T>(entity);return true;
    };
    const auto mutate=[this,current](const std::function<bool(T&)>& change) {
        T t{};if(current(t) && change(t))static_cast<void>(m_editor.SetSelectedLocalTransform(t,false));
    };
    // Toggling inheritance rebases the authored coordinates to keep the current world pose.
    const auto inheritance=[this,current,entity](bool T::*member,bool value) {
        T t{};if(!current(t)||t.*member==value)return;
        auto& em=m_editor.m_services->GetEntityManager();
        m_editor.m_services->GetSceneGraph().Update(em);
        const auto parent=em.HasComponent<Scene::HierarchyComponent>(entity)?em.GetComponent<Scene::HierarchyComponent>(entity).parent:Scene::kInvalidEntity;
        const auto frame=m_editor.TryGetComposingParentWorld(parent);
        if(!frame || !em.HasComponent<Scene::WorldTransformComponent>(entity))return;
        const auto world=em.GetComponent<Scene::WorldTransformComponent>(entity);
        if(world.dirty)return;
        t.*member=value;
        if((!t.InheritsAnyTransform() || !frame->dirty) && Scene::TryResolveLocalFromWorld(*frame,world,t))
            static_cast<void>(m_editor.SetSelectedLocalTransform(t,false));
    };
    ui.topLevel->onChange=[inheritance](bool on){inheritance(&T::topLevel,on);};
    static constexpr std::array<bool T::*,3> absolute{&T::absoluteLocation,&T::absoluteRotation,&T::absoluteScale};
    static constexpr std::array<std::uint8_t T::*,3> locks{&T::editorLocationLocks,&T::editorRotationLocks,&T::editorScaleLocks};
    for(std::size_t i=0;i<3;++i) {
        ui.absolute[i]->onChange=[inheritance,i](bool on){inheritance(absolute[i],on);};
        for(std::size_t axis=0;axis<3;++axis)ui.locks[i][axis]->onChange=[mutate,i,axis](bool on){
            mutate([=](T& t){auto& mask=t.*locks[i];const auto bit=static_cast<std::uint8_t>(1U<<axis);
                mask=on?static_cast<std::uint8_t>(mask|bit):static_cast<std::uint8_t>(mask&~bit);return true;});
        };
    }
    ui.order->onChange=[mutate](int value){if(value>=0&&value<6)mutate([=](T& t){return TransformFields::SetRotationOrder(t,static_cast<Math::EulerOrder>(value));});};
    ui.rotationMode->onChange=[mutate](int value){mutate([=](T& t){return TransformFields::SetRotationMode(t,value==1?Scene::RotationEditMode::Quaternion:Scene::RotationEditMode::Euler);});};
    ui.resetPivot->setTooltip("Reset editor pivot offset to zero");
    ui.resetPivot->onClick=[mutate]{mutate([](T& t){t.editorPivotOffset={};return true;});};
    const auto registerControl=[this,current](prism::Widget* widget, std::function<void(const T&)> sync) {
        auto row=std::make_shared<Row>();row->editor=widget;
        row->sync=[current,sync=std::move(sync)](const void*){T t{};if(current(t))sync(t);};
        row->sync(nullptr);m_rows.push_back(row);return row;
    };
    auto top=ui.topLevel;
    registerControl(top.get(),[top,authoring](const T& t){top->setEnabled(authoring);top->setChecked(t.topLevel);});
    for(std::size_t i=0;i<3;++i) {
        auto control=ui.absolute[i];registerControl(control.get(),[control,i,authoring](const T& t){
            control->setEnabled(authoring&&!t.topLevel);control->setChecked(t.*absolute[i]);});
        for(std::size_t axis=0;axis<3;++axis){auto lock=ui.locks[i][axis];registerControl(lock.get(),[lock,i,axis,authoring](const T& t){
            lock->setEnabled(authoring);lock->setChecked((t.*locks[i]&(1U<<axis))!=0U);});}
    }
    auto order=ui.order,rotationMode=ui.rotationMode;
    registerControl(order.get(),[order,authoring](const T& t){order->setEnabled(authoring);order->setSelected(static_cast<int>(t.eulerOrder));});
    registerControl(rotationMode.get(),[rotationMode,authoring](const T& t){rotationMode->setEnabled(authoring);rotationMode->setSelected(static_cast<int>(t.rotationEditMode));});
    // Each continuous edit goes through one normal undo transaction, just like the main Transform rows.
    const auto begin=[this](EditorToolSessionMode mode){if(m_editor.GetToolSessionPhase()==EditorToolSessionPhase::Previewing)static_cast<void>(m_editor.CommitTransformGesture());
        static_cast<void>(m_editor.BeginTransformGesture(mode));};
    const auto finish=[this]{if(m_editor.GetToolSessionPhase()==EditorToolSessionPhase::Previewing)static_cast<void>(m_editor.CommitTransformGesture());};
    const auto preview=[this](const T& t){if(m_editor.GetToolSessionPhase()==EditorToolSessionPhase::Previewing)
        static_cast<void>(m_editor.PreviewTransformGestureValue(t));else static_cast<void>(m_editor.SetSelectedLocalTransform(t));};
    auto pivot=ui.pivot;
    auto pivotRow=registerControl(pivot.get(),[pivot,authoring](const T& t){pivot->setEnabled(authoring);pivot->setValue(t.editorPivotOffset.x,t.editorPivotOffset.y,t.editorPivotOffset.z);});
    std::weak_ptr<Row> weakPivot=pivotRow;
    pivot->onBegin=[begin,weakPivot]{if(auto row=weakPivot.lock())row->editing=true;begin(EditorToolSessionMode::Translate);};
    pivot->onChange=[current,preview](int axis,float value){T t{};if(!current(t))return;(axis==0?t.editorPivotOffset.x:axis==1?t.editorPivotOffset.y:t.editorPivotOffset.z)=value;preview(t);};
    pivot->onCommit=[finish,weakPivot]{finish();if(auto row=weakPivot.lock()){row->editing=false;row->sync(nullptr);}};
    for(std::size_t axis=0;axis<4;++axis) {
        auto field=ui.quaternion[axis];
        auto row=registerControl(field.get(),[field,axis,authoring](const T& t){
            const auto q=t.localRotation;const std::array<float,4> values{q.x,q.y,q.z,q.w};
            field->setEnabled(authoring&&t.rotationEditMode==Scene::RotationEditMode::Quaternion&&t.editorRotationLocks==0U);
            field->setValue(values[axis]);});
        std::weak_ptr<Row> weak=row;
        field->onBegin=[begin,weak]{if(auto r=weak.lock())r->editing=true;begin(EditorToolSessionMode::Rotate);};
        field->onChange=[current,preview,axis](float value){T t{};if(!current(t)||t.rotationEditMode!=Scene::RotationEditMode::Quaternion)return;
            auto q=t.localRotation;(axis==0?q.x:axis==1?q.y:axis==2?q.z:q.w)=value;
            if(Math::TryNormalize(q,t.localRotation)&&Math::TryToEulerOrdered(t.localRotation,t.eulerOrder,t.localEulerRadians))preview(t);};
        field->onCommit=[finish,weak](float){finish();if(auto r=weak.lock()){r->editing=false;r->sync(nullptr);}};
    }
    ui.actions->setEnabled(authoring);
    ui.actions->setTooltip("Explicit pose operations; Paste and Reset All bypass manual axis locks, preserving advanced settings");
    std::weak_ptr<prism::Button> weakActions=ui.actions;
    ui.actions->onClick=[this,current,weakActions]{T t{};auto button=weakActions.lock();if(!button||!current(t))return;
        auto copy=prism::MenuItem::Item("Copy Transform",[this,current]{T v{};if(current(v))static_cast<void>(m_editor.CopySelectedTransform());});
        auto paste=prism::MenuItem::Item("Paste Transform",[this,current]{T v{};if(current(v))static_cast<void>(m_editor.PasteSelectedTransform());});
        paste.enabled=m_editor.CanPasteSelectedTransform();
        auto reset=prism::MenuItem::Item("Reset All",[this,current]{T v{};if(current(v))static_cast<void>(m_editor.ResetSelectedTransform());});
        prism::showMenu({std::move(copy),std::move(paste),prism::MenuItem::Sep(),std::move(reset)},button->rect(),prism::PopupPlacement::Below);
    };
}

void EditorDetails::AddProperty(const int category, const Entry& entry, const Property& property,
                                           const void* const instance, const bool writable) {
    // Rows some objects draw their own way.
    if (property.customDrawerId == "skeleton-source") {
        AddSkeletonSource(category, entry, property, instance, writable);
        return;
    }
    if (property.customDrawerId == "skeleton-bones") {
        AddSkeletonBones(category, instance);
        return;
    }
    if(property.customDrawerId=="vfx-parameters") {
        AddVfxInstanceParameters(category,entry,property,instance,writable);
        return;
    }
    if (property.customDrawerId == "script-exports") {
        AddScriptExports(category, writable);
        return;
    }
    if (property.customDrawerId == "object-metadata") {
        AddObjectMetadata(category, instance, writable);
        return;
    }
    if ((entry.typeIndex == std::type_index(typeid(Scene::BoneAttachment3DComponent)) && property.name == "boneName") ||
        (entry.typeIndex == std::type_index(typeid(Scene::TwoBoneIK3DComponent)) &&
            (property.name == "rootBoneName" || property.name == "middleBoneName" || property.name == "endBoneName")) ||
        (entry.typeIndex == std::type_index(typeid(Scene::Ragdoll3DComponent)) && property.name == "partialRootBoneName")) {
        AddBonePicker(category, entry, property, instance, writable);
        return;
    }
    const std::string label = property.displayName.empty() ? property.name : property.displayName;
    auto row = std::make_shared<Row>();
    row->entry = &entry;
    std::weak_ptr<Row> weakRow = row;
    const Entry* const e = &entry;
    const Property* const p = &property;
    prism::Ref<prism::Widget> editor;

    // Continuous edits (drags): previewed live, recorded as one undo step when the gesture ends.
    const auto begin = [weakRow] {
        if (auto r = weakRow.lock()) {
            r->editing = true;
        }
    };
    const auto commit = [this, e, p, weakRow] {
        static_cast<void>(m_editor.CommitComponentPropertyPreviewFor(*e, *p));
        if (auto r = weakRow.lock()) {
            r->editing = false;
        }
    };

    if (!property.enumEntries.empty()) {
        std::vector<std::string> labels;
        for (const auto& option : property.enumEntries) {
            labels.push_back(option.label);
        }
        auto combo = prism::make<prism::ComboBox>(labels, 0);
        std::weak_ptr<prism::ComboBox> weak = combo;
        row->sync = [p, weak](const void* inst) {
            auto c = weak.lock();
            if (!c || inst == nullptr) {
                return;
            }
            std::int64_t current = 0;
            p->getValue(inst, &current);
            for (std::size_t i = 0; i < p->enumEntries.size(); ++i) {
                if (p->enumEntries[i].value == current && c->selected() != static_cast<int>(i)) {
                    c->setSelected(static_cast<int>(i));
                }
            }
        };
        combo->onChange = [this, e, p](const int index) {
            if (index >= 0 && static_cast<std::size_t>(index) < p->enumEntries.size()) {
                const std::int64_t chosen = p->enumEntries[static_cast<std::size_t>(index)].value;
                static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &chosen));
            }
        };
        editor = combo;
    } else if (property.typeId == Scene::kPropertyTypeBool) {
        auto check = prism::make<prism::CheckBox>("", false);
        std::weak_ptr<prism::CheckBox> weak = check;
        row->sync = [p, weak](const void* inst) {
            auto c = weak.lock();
            bool v = false;
            if (c && inst != nullptr) {
                p->getValue(inst, &v);
                if (c->checked() != v) {
                    c->setChecked(v);
                }
            }
        };
        check->onChange = [this, e, p](const bool v) { static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &v)); };
        editor = check;
    } else if (property.typeId == Scene::kPropertyTypeFloat || property.typeId == Scene::kPropertyTypeInt32 ||
               property.typeId == Scene::kPropertyTypeUInt32 || property.typeId == Scene::kPropertyTypeUInt8) {
        const bool isFloat = property.typeId == Scene::kPropertyTypeFloat;
        auto number = prism::make<prism::NumberField>(0.0F, Step(property, isFloat ? 0.01F : 1.0F), isFloat ? 3 : 0);
        if (property.range.enabled) {
            number->setRange(static_cast<float>(property.range.minimum), static_cast<float>(property.range.maximum));
        } else if (!isFloat && property.typeId != Scene::kPropertyTypeInt32) {
            number->setRange(0.0F, property.typeId == Scene::kPropertyTypeUInt8 ? 255.0F : 4.0e9F);
        }
        std::weak_ptr<prism::NumberField> weak = number;
        const Strings::StringId type = property.typeId;
        const auto read = [p, type](const void* inst) -> float {
            if (type == Scene::kPropertyTypeFloat) { float v = 0; p->getValue(inst, &v); return v; }
            if (type == Scene::kPropertyTypeInt32) { std::int32_t v = 0; p->getValue(inst, &v); return static_cast<float>(v); }
            if (type == Scene::kPropertyTypeUInt32) { std::uint32_t v = 0; p->getValue(inst, &v); return static_cast<float>(v); }
            std::uint8_t v = 0; p->getValue(inst, &v); return static_cast<float>(v);
        };
        const auto write = [this, e, p, type](const float value, const bool preview) {
            const auto apply = [&](const void* v) {
                static_cast<void>(preview ? m_editor.PreviewSelectedComponentProperty(*e, *p, v)
                                          : m_editor.SetSelectedComponentProperty(*e, *p, v));
            };
            if (type == Scene::kPropertyTypeFloat) { const float v = value; apply(&v); }
            else if (type == Scene::kPropertyTypeInt32) { const auto v = static_cast<std::int32_t>(std::lround(value)); apply(&v); }
            else if (type == Scene::kPropertyTypeUInt32) { const auto v = static_cast<std::uint32_t>(std::max(0L, std::lround(value))); apply(&v); }
            else { const auto v = static_cast<std::uint8_t>(std::clamp(std::lround(value), 0L, 255L)); apply(&v); }
        };
        row->sync = [read, weak](const void* inst) {
            auto n = weak.lock();
            if (n && inst != nullptr) {
                const float v = read(inst);
                if (std::abs(n->value() - v) > 1e-6F) {
                    n->setValue(v);
                }
            }
        };
        number->onBegin = begin;
        number->onChange = [write](const float v) { write(v, true); };
        number->onCommit = [write, commit](const float v) {
            write(v, true);
            commit();
        };
        editor = number;
    } else if (property.typeId == Scene::kPropertyTypeVector3 || property.typeId == Scene::kPropertyTypeQuaternion) {
        const bool quaternion = property.typeId == Scene::kPropertyTypeQuaternion;
        auto field = prism::make<prism::Vec3Field>(Step(property, quaternion ? 0.5F : 0.01F), quaternion ? 2 : 3);
        if (quaternion) {
            field->setSuffix("\xC2\xB0");
        }
        std::weak_ptr<prism::Vec3Field> weak = field;
        const auto read = [p, quaternion](const void* inst) {
            if (!quaternion) {
                Math::Vector3 v{};
                p->getValue(inst, &v);
                return v;
            }
            Math::Quaternion q{};
            p->getValue(inst, &q);
            Math::Vector3 r{};
            static_cast<void>(Math::TryToEuler(q, r));
            return Math::Vector3{r.x * kRadToDeg, r.y * kRadToDeg, r.z * kRadToDeg};
        };
        row->sync = [read, weak](const void* inst) {
            auto f = weak.lock();
            if (f && inst != nullptr) {
                const Math::Vector3 v = read(inst);
                if (std::abs(f->get(0) - v.x) > 1e-5F || std::abs(f->get(1) - v.y) > 1e-5F || std::abs(f->get(2) - v.z) > 1e-5F) {
                    f->setValue(v.x, v.y, v.z);
                }
            }
        };
        field->onBegin = begin;
        field->onChange = [this, e, p, weak, quaternion](int, float) {
            auto f = weak.lock();
            if (!f) {
                return;
            }
            const Math::Vector3 v{f->get(0), f->get(1), f->get(2)};
            if (!quaternion) {
                static_cast<void>(m_editor.PreviewSelectedComponentProperty(*e, *p, &v));
                return;
            }
            Math::Quaternion q{};
            if (Math::TryMakeEuler(Math::Vector3{v.x * kDegToRad, v.y * kDegToRad, v.z * kDegToRad}, q)) {
                static_cast<void>(m_editor.PreviewSelectedComponentProperty(*e, *p, &q));
            }
        };
        field->onCommit = commit;
        editor = field;
    } else if (property.typeId == Scene::kPropertyTypeVector2) {
        auto field = prism::make<Vec2Field>(Step(property, 0.01F), 3);
        std::weak_ptr<Vec2Field> weak = field;
        row->sync = [p, weak](const void* inst) {
            auto f = weak.lock();
            if (f && inst != nullptr) {
                Math::Vector2 v{};
                p->getValue(inst, &v);
                if (std::abs(f->m_fields[0]->value() - v.x) > 1e-5F) { f->m_fields[0]->setValue(v.x); }
                if (std::abs(f->m_fields[1]->value() - v.y) > 1e-5F) { f->m_fields[1]->setValue(v.y); }
            }
        };
        for (auto& n : field->m_fields) {
            n->onBegin = begin;
            n->onChange = [this, e, p, weak](float) {
                if (auto f = weak.lock()) {
                    const Math::Vector2 v{f->m_fields[0]->value(), f->m_fields[1]->value()};
                    static_cast<void>(m_editor.PreviewSelectedComponentProperty(*e, *p, &v));
                }
            };
            n->onCommit = [commit](float) { commit(); };
        }
        editor = field;
    } else if (property.typeId == Scene::kPropertyTypeRect) {
        auto field = prism::make<RectField>();
        std::weak_ptr<RectField> weak = field;
        row->sync = [p, weak](const void* inst) {
            auto f = weak.lock();
            if (f && inst != nullptr) {
                Math::Rect v{};
                p->getValue(inst, &v);
                const std::array<float, 4> values{v.position.x, v.position.y, v.size.x, v.size.y};
                for (std::size_t i = 0; i < values.size(); ++i) {
                    if (std::abs(f->m_fields[i]->value() - values[i]) > 1e-4F) {
                        f->m_fields[i]->setValue(values[i]);
                    }
                }
            }
        };
        for (auto& n : field->m_fields) {
            n->onBegin = begin;
            n->onChange = [this, e, p, weak](float) {
                if (auto f = weak.lock()) {
                    const Math::Rect v = f->Value();
                    static_cast<void>(m_editor.PreviewSelectedComponentProperty(*e, *p, &v));
                }
            };
            n->onCommit = [commit](float) { commit(); };
        }
        editor = field;
    } else if (property.typeId == Scene::kPropertyTypeColor || property.typeId == Scene::kPropertyTypeLinearColor) {
        const bool linear = property.typeId == Scene::kPropertyTypeLinearColor;
        auto color = prism::make<prism::ColorField>();
        std::weak_ptr<prism::ColorField> weak = color;
        const auto read = [p, linear](const void* inst) {
            if (!linear) {
                Math::Vector3 v{};
                p->getValue(inst, &v);
                return ToPrismColor(v.x, v.y, v.z);
            }
            Math::Color c{};
            p->getValue(inst, &c);
            const Math::Vector3 shown = Math::DisplayFromColor(c);
            return ToPrismColor(shown.x, shown.y, shown.z);
        };
        row->sync = [read, weak](const void* inst) {
            auto f = weak.lock();
            if (f && inst != nullptr) {
                const prism::Color c = read(inst);
                const prism::Color now = f->color();
                if (c.r != now.r || c.g != now.g || c.b != now.b) {
                    f->setColor(c);
                }
            }
        };
        color->onChange = [this, e, p, linear, weakRow](const prism::Color c) {
            if (auto r = weakRow.lock()) {
                r->editing = true;
            }
            const Math::Vector3 picked = FromPrismColor(c);
            if (linear) {
                const Math::Color value = Math::ColorFromDisplay(picked);
                static_cast<void>(m_editor.PreviewSelectedComponentProperty(*e, *p, &value));
            } else {
                static_cast<void>(m_editor.PreviewSelectedComponentProperty(*e, *p, &picked));
            }
        };
        color->onCommit = [this, weakRow] {
            static_cast<void>(m_editor.CommitComponentPropertyPreview());
            if (auto r = weakRow.lock()) {
                r->editing = false;
            }
        };
        editor = color;
    } else if (property.typeId == Scene::kPropertyTypeString && property.customDrawerId == "virtual-input:action") {
        auto button = prism::make<prism::Button>("Unbound", prism::Icon::None, prism::ButtonStyle::Default);
        std::weak_ptr<prism::Button> weak = button;
        row->sync = [p, weak](const void* inst) {
            if (auto b = weak.lock(); b && inst) {
                std::string value;
                p->getValue(inst, &value);
                b->setText(value.empty() ? "Unbound" : value);
            }
        };
        button->onClick = [this, weak, e, p] {
            const auto b = weak.lock();
            const Scene::Entity selected = m_editor.GetSelectedEntity();
            const auto& em = m_editor.m_services->GetEntityManager();
            if (!b || !em.IsAlive(selected) || !em.HasComponent<Scene::UIVirtualControlComponent>(selected)) return;
            const auto& control = em.GetComponent<Scene::UIVirtualControlComponent>(selected);
            const auto kind = control.kind == Scene::VirtualControlKind::Joystick ? Input::InputActionType::Axis1D
                                                                                 : Input::InputActionType::Button;
            std::string current;
            p->getValue(&control, &current);
            const auto assign = [this, e, p, selected](const std::string& next) {
                if (m_editor.GetSelectedEntity() == selected) static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &next));
            };
            std::vector<prism::MenuItem> choices;
            choices.push_back(prism::MenuItem::Check("Unbound", current.empty(), [assign] { assign(std::string{}); }));
            choices.push_back(prism::MenuItem::Header(kind == Input::InputActionType::Axis1D ? "PROJECT AXIS ACTIONS" : "PROJECT BUTTON ACTIONS"));
            bool matching = current.empty();
            for (const auto& action : m_editor.m_services->GetInputMap().GetActions()) {
                if (action.type != kind) continue;
                matching |= current == action.name;
                choices.push_back(prism::MenuItem::Check(action.name, current == action.name, [assign, name = action.name] { assign(name); }));
            }
            if (!matching) choices.push_back(prism::MenuItem::Header("Missing or wrong action type: " + current));
            choices.push_back(prism::MenuItem::Sep());
            choices.push_back(prism::MenuItem::Item("Open Project Input Map", [this] { m_editor.OpenInputMap(); }));
            prism::showSearchMenu(std::move(choices), b->rect(), prism::PopupPlacement::Below, "Search project actions");
        };
        editor = button;
    } else if (property.typeId == Scene::kPropertyTypeString) {
        auto text = prism::make<prism::TextInput>("");
        std::weak_ptr<prism::TextInput> weak = text;
        row->sync = [p, weak](const void* inst) {
            auto t = weak.lock();
            if (t && inst != nullptr) {
                std::string v;
                p->getValue(inst, &v);
                if (t->text() != v) {
                    t->setText(v);
                }
            }
        };
        text->onCommit = [this, e, p](const std::string& v) { static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &v)); };
        editor = text;
        // A "file:ext,..." row names a file: the path stays editable, and the picker beside it offers
        // the project's files of those kinds, Load... and Import....
        constexpr std::string_view kFilePrefix = "file:";
        // The environment's sky is a slot too: Empty keeps the procedural sky, a panorama (a published
        // typed .asset Texture or the source image) is sampled instead of it.
        const bool skySlot = property.customDrawerId == "sky:asset";
        // The object's Blueprint, a slot too: a .acpp of the project, or Empty.
        const bool scriptSlot = property.customDrawerId == "script-slot";
        if (skySlot || scriptSlot || property.customDrawerId.rfind(kFilePrefix, 0U) == 0U) {
            std::vector<std::string> extensions;
            std::string list = skySlot      ? std::string{"texture,png,jpg,jpeg,bmp,tga"}
                               : scriptSlot ? std::string{"blueprint"}
                                            : property.customDrawerId.substr(kFilePrefix.size());
            for (std::size_t start = 0U; start <= list.size();) {
                const std::size_t comma = list.find(',', start);
                const std::string kind = list.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
                if (!kind.empty()) {
                    extensions.push_back("." + kind);
                }
                if (comma == std::string::npos) {
                    break;
                }
                start = comma + 1U;
            }
            // One button, like an asset slot: the file's name, or (Empty); the menu has Empty too.
            auto pick = prism::make<prism::Button>("Empty", prism::Icon::None,
                                                   prism::ButtonStyle::Default);
            pick->setTooltip(property.tooltip.empty() ? std::string("Pick, load or import a file, or drop one from the Asset Table") : property.tooltip);
            std::weak_ptr<prism::Button> weakPick = pick;
            row->sync = [p, weakPick](const void* inst) {
                auto b = weakPick.lock();
                if (b && inst != nullptr) {
                    std::string v;
                    p->getValue(inst, &v);
                    const std::string text = v.empty() ? std::string("Empty") : std::filesystem::path{v}.stem().string();
                    // (A sky slot says what an empty one means: the procedural sky, or the Sky below.)
                    if (b->text() != text) {
                        b->setText(text);
                    }
                }
            };
            // Content-relative, as these rows have always stored it; a file outside Content keeps its full path.
            const bool materialSlot = property.customDrawerId == "file:material";
            const bool vfxSlot = property.customDrawerId == "file:particle-system";
            const std::function<void(const std::filesystem::path&)> useFile =
                [this, e, p, scriptSlot, skySlot, materialSlot, vfxSlot](const std::filesystem::path& picked) {
                if (vfxSlot) {
                    Asset::ParticleSystemAsset asset;
                    if (!Asset::LoadParticleSystemAsset(picked, asset)) {
                        m_editor.m_contentStatusMessage = "Cannot load the selected VFX asset.";
                        return;
                    }
                }
                // A graph picked for a material slot stands for the material made for it.
                std::filesystem::path absolute = picked;
                if (materialSlot) {
                    absolute = PathOfGuid(PublishPickedMaterial(picked));
                    if (absolute.empty()) {
                        return;
                    }
                }
                const std::filesystem::path root = m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot;
                std::error_code error;
                std::filesystem::path relative = std::filesystem::relative(absolute, root, error);
                if (error || relative.empty() || relative == "." || *relative.begin() == "..") {
                    error.clear();
                    const std::filesystem::path canonicalAbs = std::filesystem::weakly_canonical(absolute, error);
                    const std::filesystem::path canonicalRoot =
                        error ? std::filesystem::path{} : std::filesystem::weakly_canonical(root, error);
                    relative = error ? std::filesystem::path{} : std::filesystem::relative(canonicalAbs, canonicalRoot, error);
                }
                const std::string value = (relative.empty() || relative == "." || *relative.begin() == "..")
                                              ? absolute.generic_string()
                                              : relative.generic_string();
                if (scriptSlot) {
                    if (!m_editor.AssignScriptToSelectedEntity(value)) {
                        m_editor.m_contentStatusMessage = m_editor.DescribeScriptAssetProblem(value);
                    }
                    return;
                }
                // The renderer finds a path slot's file through the asset database (Override and
                // Overlay materials). A file the author just picked is not in it yet, so the slot
                // would name a file nothing can resolve and the mesh would draw nothing.
                if (!skySlot && !materialSlot && !vfxSlot) {
                    static_cast<void>(PublishPicked(absolute));
                }
                static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &value));
            };
            pick->onClick = [this, e, p, weakPick, extensions, useFile, skySlot, scriptSlot] {
                PickerSpec spec = PickerSpecFor(extensions);
                if (skySlot) {
                    spec.title = "Sky";
                } else if (scriptSlot) {
                    spec.title = "Blueprint";
                }
                PickerActions actions;
                const Asset::ProjectFileSnapshot snapshot = m_editor.m_services->GetProjectFileIndex().GetSnapshot();
                const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
                const Scene::Entity selected = m_editor.GetSelectedEntity();
                if (em.HasComponent(selected, e->typeIndex)) {
                    std::string value;
                    p->getValue(em.GetComponentPointer(selected, e->typeIndex), &value);
                    if (!value.empty()) {
                        const std::filesystem::path stored{value};
                        actions.current = stored.is_absolute() ? stored : snapshot.contentRoot / stored;
                    }
                }
                actions.empty = [this, e, p] {
                    const std::string none;
                    static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &none));
                };
                actions.file = useFile;
                if (skySlot) {
                    // The sky is authored on this environment: bands, atmosphere or a panorama.
                    const bool hasSky = em.HasComponent<Scene::Sky3DComponent>(selected);
                    actions.extras.emplace_back(hasSky ? "Edit Sky (below)" : "New Sky", [this, selected] {
                        static_cast<void>(m_editor.AddSkyToEntity(selected));
                    });
                    if (hasSky) {
                        actions.extras.emplace_back("Remove Sky", [this, selected] { static_cast<void>(m_editor.RemoveSkyFromEntity(selected)); });
                    }
                }
                if (auto b = weakPick.lock()) {
                    ShowPicker(spec, std::move(actions), b->rect());
                }
            };
            // The sky slot is the picker alone: its panorama is seen in the viewport, not in a box.
            const std::optional<AssetThumbnail::Kind> kind = skySlot ? std::nullopt : ThumbnailKindFor(extensions);
            if (kind == AssetThumbnail::Kind::Material && instance != nullptr) {
                std::string current;
                p->getValue(instance, &current);
                if (!current.empty()) {
                    const std::filesystem::path stored{current};
                    const std::filesystem::path resolved =
                        stored.is_absolute()
                            ? stored
                            : m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot / stored;
                    m_pendingMaterials.emplace_back(resolved, property.displayName.empty() ? property.name : property.displayName);
                }
            }
            if (kind.has_value()) {
                auto thumb = prism::make<AssetThumbnail>(m_editor, *kind);
                if (instance != nullptr) {
                    std::string current;
                    p->getValue(instance, &current);
                    if (!current.empty()) {
                        const std::filesystem::path stored{current};
                        thumb->setAsset(stored.is_absolute()
                                               ? stored
                                               : m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot / stored);
                    }
                }
                std::weak_ptr<AssetThumbnail> weakThumb = thumb;
                row->sync = [this, p, weakThumb, base = std::move(row->sync)](const void* inst) {
                    if (base) {
                        base(inst);
                    }
                    auto t = weakThumb.lock();
                    if (t && inst != nullptr) {
                        std::string v;
                        p->getValue(inst, &v);
                        const std::filesystem::path stored{v};
                        t->setAsset(v.empty() ? std::filesystem::path{}
                                                 : stored.is_absolute()
                                                       ? stored
                                                       : m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot / stored);
                    }
                };
                editor=BuildAssetReference(thumb,pick,PickerSpecFor(extensions),useFile,[this,e,p] {
                    const std::string none;
                    static_cast<void>(m_editor.SetSelectedComponentProperty(*e,*p,&none));
                });
            } else {
                editor = pick;
            }
            const PickerSpec pickerSpec = PickerSpecFor(extensions);
            editor = WithAssetDrop([this] { return m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot; }, editor, pickerSpec.loadable, pickerSpec.assetKinds, useFile);
        }
    } else if (property.typeId == Scene::kPropertyTypeBitMask32) {
        auto button = prism::make<prism::Button>("", prism::Icon::None, prism::ButtonStyle::Default);
        std::weak_ptr<prism::Button> weak = button;
        const bool physics = property.customDrawerId == Scene::kLayerMaskDrawerPhysics;
        const bool layers = physics || property.customDrawerId == Scene::kLayerMaskDrawerRender;
        row->sync = [p, weak](const void* inst) {
            auto b = weak.lock();
            if (b && inst != nullptr) {
                std::uint32_t v = 0U;
                p->getValue(inst, &v);
                int count = 0;
                for (int bit = 0; bit < 32; ++bit) {
                    count += (v >> bit) & 1U;
                }
                const std::string text = v == 0U ? "Nothing" : v == 0xFFFFFFFFU ? "Everything" : std::to_string(count) + " layers";
                if (b->text() != text) {
                    b->setText(text);
                }
            }
        };
        button->onClick = [this, e, p, weak, physics, layers] {
            const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
            const Scene::Entity selected = m_editor.GetSelectedEntity();
            if (!em.HasComponent(selected, e->typeIndex)) {
                return;
            }
            std::uint32_t mask = 0U;
            p->getValue(em.GetComponentPointer(selected, e->typeIndex), &mask);
            std::vector<prism::MenuItem> items;
            const Config::SettingsDocument& project = m_editor.m_services->GetProjectSettings();
            for (std::size_t bit = 0; bit < 32U; ++bit) {
                std::string name = layers ? Core::GetLayerName(project, physics ? Core::LayerSet::Physics : Core::LayerSet::Render, bit)
                                          : std::string{};
                if (name.empty()) {
                    name = "Layer " + std::to_string(bit + 1U);
                }
                items.push_back(prism::MenuItem::Check(name, ((mask >> bit) & 1U) != 0U, [this, e, p, mask, bit] {
                    const std::uint32_t next = mask ^ (1U << bit);
                    static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &next));
                }));
            }
            if (auto b = weak.lock()) {
                prism::showMenu(std::move(items), b->rect(), prism::PopupPlacement::Below);
            }
        };
        editor = button;
    } else if (property.typeId == Scene::kPropertyTypeAssetGuid) {
        // Picking, never typing (as the Inspector): the registered assets of the kind the property
        // declares - a material slot takes materials, "asset:<kind>" selects a typed asset kind.
        const auto lower = [](std::string v) { return Lower(std::move(v)); };
        const bool material = property.customDrawerId == "file:material" || property.customDrawerId == "asset:material" ||
                              lower(property.name).find("material") != std::string::npos ||
                              lower(property.displayName).find("material") != std::string::npos;
        std::vector<std::string> extensions;
        if (material) {
            extensions = {".material"};
        } else if (property.customDrawerId.rfind("asset:", 0U) == 0U) {
            extensions = {"." + property.customDrawerId.substr(6U)};
        }
        auto button = prism::make<prism::Button>("Empty", prism::Icon::None,
                                                 prism::ButtonStyle::Default);
        std::weak_ptr<prism::Button> weak = button;
        // A MeshInstance3D drawing a built-in shape keeps its material on the shape, not on the mesh
        // reference (a material with no mesh is not a valid mesh component), so that slot reads and
        // writes the shape's material.
        const bool meshMaterial = e->typeIndex == std::type_index(typeid(Scene::MeshComponent)) && property.name == "materialGuid";
        const auto readValue = [this, p, meshMaterial](const void* inst) {
            Asset::AssetGuid value{};
            p->getValue(inst, &value);
            if (meshMaterial && value == Asset::AssetGuid{} && inst != nullptr &&
                static_cast<const Scene::MeshComponent*>(inst)->meshGuid == Asset::AssetGuid{}) {
                const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
                const Scene::Entity selected = m_editor.GetSelectedEntity();
                if (em.HasComponent<Scene::PrimitiveMeshComponent>(selected)) {
                    value = em.GetComponent<Scene::PrimitiveMeshComponent>(selected).materialGuid;
                }
            }
            return value;
        };
        row->sync = [this, readValue, weak](const void* inst) {
            auto b = weak.lock();
            if (!b || inst == nullptr) {
                return;
            }
            const Asset::AssetGuid value = readValue(inst);
            std::string text = "Empty";
            if (value != Asset::AssetGuid{}) {
                text = "Missing asset";
                for (const Asset::ProjectFileEntry& file : m_editor.m_services->GetProjectFileIndex().GetSnapshot().entries) {
                    if (file.registeredAssetGuid.has_value() && *file.registeredAssetGuid == value) {
                        text = file.relativePath.stem().string();
                        break;
                    }
                }
                // Registered since the file index's last scan (a clip just added): the database knows it.
                if (text == "Missing asset") {
                    if (const std::filesystem::path path = m_editor.m_services->GetAssetDatabase().Resolve(value); !path.empty()) {
                        text = Asset::AssetDisplayName(path);
                    }
                }
            }
            if (b->text() != text) {
                b->setText(text);
            }
        };
        if (extensions.empty()) {
            button->setEnabled(false); // a property that declares no kind is read-only
        }
        if (material && instance != nullptr) {
            const Asset::AssetGuid current = readValue(instance);
            if (current != Asset::AssetGuid{}) {
                const std::filesystem::path path = m_editor.m_services->GetAssetDatabase().Resolve(current);
                if (!path.empty()) {
                    m_pendingMaterials.emplace_back(path, property.displayName.empty() ? property.name : property.displayName);
                }
            }
        }
        // A MeshInstance3D's mesh: a model, or one of the built-in shapes, or nothing.
        const bool meshSource = e->typeIndex == std::type_index(typeid(Scene::MeshComponent)) && property.name == "meshGuid";
        if (meshSource) {
            row->sync = [this, p, weak](const void* inst) {
                auto b = weak.lock();
                if (!b || inst == nullptr) {
                    return;
                }
                Asset::AssetGuid value{};
                p->getValue(inst, &value);
                const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
                const Scene::Entity selected = m_editor.GetSelectedEntity();
                std::string text = "Empty";
                if (value != Asset::AssetGuid{}) {
                    const std::filesystem::path path = PathOfGuid(value);
                    text = path.empty() ? std::string("Missing model") : path.stem().string();
                } else if (em.HasComponent<Scene::PrimitiveMeshComponent>(selected)) {
                    static constexpr const char* kNames[] = {"Box", "Sphere", "Plane", "Capsule", "Cylinder", "Quad", "Prism", "Pyramid", "Cone", "Torus"};
                    const auto kind = static_cast<std::size_t>(em.GetComponent<Scene::PrimitiveMeshComponent>(selected).kind);
                    text = std::string(kind < std::size(kNames) ? kNames[kind] : "Shape") + " (shape)";
                }
                if (b->text() != text) {
                    b->setText(text);
                }
            };
        }
        // What a picked, loaded or dropped file does to this slot.
        std::function<void(const std::filesystem::path&)> useFile;
        if (meshSource) {
            useFile = [this](const std::filesystem::path& absolute) {
                if (m_editor.TryQueueHeavyMeshAssignment(absolute)) return;
                const Asset::AssetGuid guid = PublishPicked(absolute);
                if (guid == Asset::AssetGuid{}) {
                    m_editor.m_contentStatusMessage = "Could not read " + absolute.filename().string() + " as a model.";
                    return;
                }
                static_cast<void>(m_editor.SetSelectedMeshSource(guid, std::nullopt));
            };
        } else {
            useFile = [this, e, p, material, meshMaterial](const std::filesystem::path& absolute) {
                const Asset::AssetGuid guid = material ? PublishPickedMaterial(absolute) : PublishPicked(absolute);
                if (guid == Asset::AssetGuid{}) {
                    m_editor.m_contentStatusMessage = "Could not use " + absolute.filename().string() + ".";
                    return;
                }
                if (meshMaterial) {
                    static_cast<void>(m_editor.SetSelectedMeshMaterial(guid));
                    return;
                }
                static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &guid));
            };
        }
        button->onClick = [this, e, p, weak, extensions, meshSource, meshMaterial, useFile] {
            PickerSpec spec = PickerSpecFor(extensions);
            spec.shapes = meshSource;
            PickerActions actions;
            const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
            const Scene::Entity selected = m_editor.GetSelectedEntity();
            if (em.HasComponent(selected, e->typeIndex)) {
                Asset::AssetGuid current{};
                p->getValue(em.GetComponentPointer(selected, e->typeIndex), &current);
                actions.current = PathOfGuid(current);
            }
            if (meshSource) {
                if (em.HasComponent<Scene::PrimitiveMeshComponent>(selected)) {
                    actions.currentShape = em.GetComponent<Scene::PrimitiveMeshComponent>(selected).kind;
                }
                actions.empty = [this] { static_cast<void>(m_editor.SetSelectedMeshSource(Asset::AssetGuid{}, std::nullopt)); };
                actions.file = useFile;
                actions.shape = [this](const Scene::PrimitiveMeshKind kind) {
                    static_cast<void>(m_editor.SetSelectedMeshSource(Asset::AssetGuid{}, kind));
                };
            } else {
                actions.empty = [this, e, p, meshMaterial] {
                    const Asset::AssetGuid none{};
                    if (meshMaterial) {
                        static_cast<void>(m_editor.SetSelectedMeshMaterial(none));
                        return;
                    }
                    static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &none));
                };
                actions.file = useFile;
            }
            if (auto b = weak.lock()) {
                ShowPicker(spec, std::move(actions), b->rect());
            }
        };
        // The standard slot layout: the asset's own preview beside its picker.
        if (const std::optional<AssetThumbnail::Kind> kind = ThumbnailKindFor(extensions); kind.has_value()) {
            auto thumb = prism::make<AssetThumbnail>(m_editor, *kind);
            if (instance != nullptr) {
                thumb->setAsset(PathOfGuid(readValue(instance)));
            }
            std::weak_ptr<AssetThumbnail> weakThumb = thumb;
            row->sync = [this, readValue, weakThumb, base = std::move(row->sync)](const void* inst) {
                if (base) {
                    base(inst);
                }
                auto t = weakThumb.lock();
                if (t && inst != nullptr) {
                    t->setAsset(PathOfGuid(readValue(inst)));
                }
            };
            editor=BuildAssetReference(thumb,button,PickerSpecFor(extensions),useFile,[this,e,p,meshSource,meshMaterial] {
                if(meshSource)static_cast<void>(m_editor.SetSelectedMeshSource(Asset::AssetGuid{},std::nullopt));
                else if(meshMaterial)static_cast<void>(m_editor.SetSelectedMeshMaterial(Asset::AssetGuid{}));
                else {const Asset::AssetGuid none{};static_cast<void>(m_editor.SetSelectedComponentProperty(*e,*p,&none));}
            });
        } else {
            editor = button;
        }
        const PickerSpec pickerSpec = PickerSpecFor(extensions);
        editor = WithAssetDrop([this] { return m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot; }, editor, pickerSpec.loadable, pickerSpec.assetKinds, useFile);
    } else if (property.typeId == Scene::kPropertyTypeEntity) {
        auto button = prism::make<prism::Button>("Default", prism::Icon::None, prism::ButtonStyle::Default);
        std::weak_ptr<prism::Button> weak = button;
        row->sync = [this, p, weak](const void* inst) {
            auto b = weak.lock();
            if (!b || inst == nullptr) {
                return;
            }
            Scene::Entity value = Scene::kInvalidEntity;
            p->getValue(inst, &value);
            const std::string text = value == Scene::kInvalidEntity        ? std::string{"Default"}
                                     : !m_editor.IsDocumentEntity(value) ? std::string{"Missing object"}
                                                                            : m_editor.GetEntityDisplayLabel(value);
            if (b->text() != text) {
                b->setText(text);
            }
        };
        button->onClick = [this, e, p, weak] {
            std::vector<prism::MenuItem> items;
            items.push_back(prism::MenuItem::Item("Default", [this, e, p] {
                const Scene::Entity none = Scene::kInvalidEntity;
                static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &none));
            }));
            items.push_back(prism::MenuItem::Sep());
            const auto candidates = m_editor.GetEntityReferenceCandidates();
            for (const Scene::Entity candidate : candidates) {
                items.push_back(prism::MenuItem::Item(m_editor.GetEntityDisplayLabel(candidate), [this, e, p, candidate] {
                    static_cast<void>(m_editor.SetSelectedComponentProperty(*e, *p, &candidate));
                }));
            }
            if (auto b = weak.lock()) {
                prism::showMenu(std::move(items), b->rect(), prism::PopupPlacement::Below);
            }
        };
        editor = button;
    } else {
        // Lists and block drawers (scripts, animation graphs, LOD tables...) get their PRISM editors
        // next; until then the value type is shown, never silently dropped.
        auto value = prism::make<prism::Label>(std::string(property.typeId.ToString()), prism::FontRole::Small);
        value->setColor(prism::ThemeColor(&prism::Theme::textDim));
        editor = value;
    }

    editor->setEnabled(writable);
    editor->setTooltip(property.tooltip);
    row->editor = editor.get();
    if (row->sync) {
        row->sync(instance);
    }
    m_rows.push_back(row);
    m_grid->addRow(category, label, editor, property.tooltip);
}


// ---------------------------------------------------------------------------------- script exports

void EditorDetails::AddVfxInstanceParameters(int category,const Entry& entry,const Property& property,
                                              const void* instance,bool writable) {
    if(!instance)return;
    using Param=Asset::ParticleUserParameter;
    using Type=Asset::ParticleUserParameterType;
    const auto& emitter=*static_cast<const Scene::ParticleEmitterComponent*>(instance);
    const auto assetPath=emitter.systemAssetPath;
    const auto entity=m_editor.GetSelectedEntity();
    const auto path=m_editor.m_services->GetProjectFileIndex().GetContentRoot()/assetPath;
    Asset::ParticleSystemAsset system;
    if(!Asset::LoadParticleSystemAsset(path,system)) {
        if(MatchesFilter("Instance Parameters"))
            m_grid->addRow(category,"Instance Parameters",prism::make<prism::Label>("Asset unavailable"));
        return;
    }
    if(system.parameters.empty()) {
        if(MatchesFilter("Instance Parameters"))
            m_grid->addRow(category,"Instance Parameters",prism::make<prism::Label>("Expose parameters in the VFX Editor"));
        return;
    }
    const Entry* e=&entry;const Property* p=&property;
    for(const auto& declared:system.parameters) {
        if(!MatchesFilter("Instance Parameters") && !MatchesFilter("ParticleEmitter3D") &&
           !MatchesFilter(declared.name))continue;
        auto value=declared;
        const auto match=std::find_if(emitter.parameterOverrides.begin(),emitter.parameterOverrides.end(),
            [&](const Param& o){return o.name==declared.name && o.type==declared.type;});
        const bool overridden=match!=emitter.parameterOverrides.end();
        if(overridden)value=*match;
        const auto update=[this,e,p,assetPath,entity,declared](const std::function<void(Param&)>& mut,bool reset=false) {
            if(m_editor.GetSelectedEntity()!=entity || !m_editor.IsAuthoringCommandAllowed())return;
            auto& em=m_editor.m_services->GetEntityManager();
            if(!em.HasComponent<Scene::ParticleEmitterComponent>(entity))return;
            const auto& live=em.GetComponent<Scene::ParticleEmitterComponent>(entity);
            if(live.systemAssetPath!=assetPath)return;
            // Revalidate against the current schema at commit, not a stale menu/popup.
            Asset::ParticleSystemAsset current;
            if(!Asset::LoadParticleSystemAsset(m_editor.m_services->GetProjectFileIndex().GetContentRoot()/assetPath,current))
                return;
            const auto def=std::find_if(current.parameters.begin(),current.parameters.end(),
                [&](const Param& v){return v.name==declared.name && v.type==declared.type;});
            if(def==current.parameters.end())return;
            auto next=live.parameterOverrides;
            auto v=std::find_if(next.begin(),next.end(),[&](const Param& a){return a.name==declared.name;});
            Param edited=(v!=next.end() && v->type==def->type)?*v:*def;
            if(!reset)mut(edited);
            if(v!=next.end())next.erase(v);
            if(!reset && edited!=*def)next.push_back(edited);
            std::sort(next.begin(),next.end(),[](const Param& a,const Param& b){return a.name<b.name;});
            if(Asset::IsParticleParameterOverrideListValid(next))
                static_cast<void>(m_editor.SetSelectedComponentProperty(*e,*p,&next));
        };
        auto field=prism::vbox(3.F);
        auto row=prism::hbox(3.F);
        const auto number=[&](float initial,float step,int decimals,std::function<void(float)> commit) {
            auto n=prism::make<prism::NumberField>(initial,step,decimals);
            n->setScrubbable(false);n->setEnabled(writable);n->onCommit=std::move(commit);
            return n;
        };
        if(value.type==Type::Bool) {
            auto box=prism::make<prism::CheckBox>("",value.value.x>=0.5F);
            box->setEnabled(writable);
            box->onChange=[update](bool on){update([on](Param& v){v.value.x=on?1.F:0.F;});};
            field->add(box);
        } else if(value.type==Type::Float || value.type==Type::Int) {
            const bool integer=value.type==Type::Int;
            field->add(number(value.value.x,integer?1.F:0.01F,integer?0:3,
                [update,integer](float x){update([x,integer](Param& v){v.value.x=integer?std::round(x):x;});}));
        } else {
            // Numeric channels preserve HDR values; the standard picker offers an
            // additional visual RGB selection without silently clamping saved values.
            if(value.type==Type::Color) {
                auto color=prism::make<prism::ColorField>(ToPrismColor(value.value.x,value.value.y,value.value.z));
                color->setRgbOnly(true);color->setEnabled(writable);
                color->onCommit=[update,weak=std::weak_ptr<prism::ColorField>(color)] {
                    if(auto f=weak.lock()) {
                        const auto rgb=FromPrismColor(f->color());
                        update([rgb](Param& v){v.value=rgb;});
                    }
                };
                field->add(color);
            }
            auto axes=prism::hbox(3.F);
            const std::array<float,3> parts{value.value.x,value.value.y,value.value.z};
            for(int axis=0;axis<3;++axis) {
                auto n=number(parts[axis],0.01F,3,[update,axis](float x) {
                    update([axis,x](Param& v){if(axis==0)v.value.x=x;else if(axis==1)v.value.y=x;else v.value.z=x;});
                });
                const std::array<std::string,3> labels=value.type==Type::Color?
                    std::array<std::string,3>{"Red","Green","Blue"}:std::array<std::string,3>{"X","Y","Z"};
                n->setTooltip(labels[axis]);n->setAccessName(declared.name+" "+labels[axis]);
                axes->add(n,prism::Slot{1.F});
            }
            field->add(axes);
            if(value.type==Type::Color) {
                auto alpha=number(value.alpha,0.01F,3,[update](float x){update([x](Param& v){v.alpha=x;});});
                alpha->setTooltip("Alpha");alpha->setAccessName(declared.name+" Alpha");
                field->add(alpha);
            }
        }
        row->add(field,prism::Slot{1.F});
        if(overridden) {
            auto reset=prism::make<prism::Button>("",prism::Icon::Undo,prism::ButtonStyle::Flat);
            reset->setTooltip("Reset to asset default");reset->setEnabled(writable);
            reset->onClick=[update]{update([](Param&){},true);};
            row->add(reset);
        }
        m_grid->addRow(category,declared.name,row,overridden?"Instance override":"Inherited from VFX asset");
    }
}

void EditorDetails::AddScriptExports(const int category, const bool writable) {
    // One row per `export` field of the object's script, typed; a changed value is marked, and its
    // tooltip has the script's default (the reset button puts it back).
    for (const Editor::ScriptExportRow& row : m_editor.GetSelectedScriptExports()) {
        const std::optional<Blueprint::Value> value = Blueprint::ParseValueText(row.valueText, row.type);
        if (!value.has_value()) {
            continue;
        }
        const std::string name = row.name;
        const auto set = [this, name](std::string text) { static_cast<void>(m_editor.SetSelectedScriptExport(name, std::move(text))); };
        prism::Ref<prism::Widget> editor;
        if (const bool* const flag = std::get_if<bool>(&*value)) {
            auto check = prism::make<prism::CheckBox>("", *flag);
            check->onChange = [set](const bool v) { set(v ? "true" : "false"); };
            editor = check;
        } else if (const std::int64_t* const integer = std::get_if<std::int64_t>(&*value)) {
            auto number = prism::make<prism::NumberField>(static_cast<float>(*integer), 1.0F, 0);
            number->onCommit = [set](const float v) { set(std::to_string(std::llround(v))); };
            editor = number;
        } else if (const double* const real = std::get_if<double>(&*value)) {
            auto number = prism::make<prism::NumberField>(static_cast<float>(*real), 0.05F, 3);
            number->onCommit = [set](const float v) { set(Blueprint::FormatValue(Blueprint::Value{static_cast<double>(v)})); };
            editor = number;
        } else if (const auto* const vector = std::get_if<Blueprint::Vec3Value>(&*value)) {
            auto parts = std::make_shared<std::array<double, 3>>(std::array<double, 3>{vector->x, vector->y, vector->z});
            auto box = prism::hbox(4.0F);
            for (std::size_t axis = 0U; axis < 3U; ++axis) {
                auto number = prism::make<prism::NumberField>(static_cast<float>((*parts)[axis]), 0.05F, 3);
                number->onCommit = [set, parts, axis](const float v) {
                    (*parts)[axis] = static_cast<double>(v);
                    set(Blueprint::FormatValue(Blueprint::Value{Blueprint::Vec3Value{(*parts)[0], (*parts)[1], (*parts)[2]}}));
                };
                box->add(number, prism::Slot{1.0F});
            }
            editor = box;
        } else if (const std::string* const text = std::get_if<std::string>(&*value)) {
            auto input = prism::make<prism::TextInput>(*text, "");
            input->onCommit = [set](const std::string& v) { set(v); };
            editor = input;
        } else {
            continue;
        }
        editor->setEnabled(writable);
        auto line = prism::hbox(4.0F);
        line->add(editor, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});
        if (row.overridden) {
            auto reset = prism::make<prism::Button>("", prism::Icon::Undo, prism::ButtonStyle::Flat);
            reset->setTooltip("Back to the script's default (" + row.defaultText + ")");
            reset->setEnabled(writable);
            reset->onClick = [this, name] { static_cast<void>(m_editor.SetSelectedScriptExport(name, std::nullopt)); };
            line->add(reset, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
        }
        m_grid->addRow(category, row.name, line, row.type.Name() + ", default " + row.defaultText);
    }
}

// ---------------------------------------------------------------------------------- object metadata

void EditorDetails::AddObjectMetadata(const int category, const void* const instance, const bool writable) {
    if (instance == nullptr) {
        return;
    }
    using Type = Core::VariantType;
    const auto& metadata = *static_cast<const Scene::ObjectMetadataComponent*>(instance);
    for (const Scene::ObjectMetadataEntry& item : metadata.entries) {
        const std::string key = item.key;
        const Core::Variant& v = item.value;
        const auto setValue = [this, key](const Core::Variant& value) {
            static_cast<void>(m_editor.SetSelectedObjectMetadataValue(key, value));
        };
        auto name = prism::make<prism::TextInput>(key, "");
        name->onCommit = [this, key](const std::string& to) {
            if (!to.empty() && to != key) {
                static_cast<void>(m_editor.RenameSelectedObjectMetadata(key, to));
            }
        };
        prism::Ref<prism::Widget> value;
        switch (v.GetType()) {
            case Type::Bool: {
                auto check = prism::make<prism::CheckBox>("", v.TryGet<bool>() != nullptr && *v.TryGet<bool>());
                check->onChange = [setValue](const bool b) { setValue(Core::Variant::MakeBool(b)); };
                value = check;
                break;
            }
            case Type::Int: {
                const std::int64_t* const n = v.TryGet<std::int64_t>();
                auto number = prism::make<prism::NumberField>(n != nullptr ? static_cast<float>(*n) : 0.0F, 1.0F, 0);
                number->onCommit = [setValue](const float f) { setValue(Core::Variant::MakeInt(std::llround(f))); };
                value = number;
                break;
            }
            case Type::Float: {
                const double* const n = v.TryGet<double>();
                auto number = prism::make<prism::NumberField>(n != nullptr ? static_cast<float>(*n) : 0.0F, 0.05F, 3);
                number->onCommit = [setValue](const float f) { setValue(Core::Variant::MakeFloat(static_cast<double>(f))); };
                value = number;
                break;
            }
            case Type::String:
            case Type::InternedString:
            case Type::ObjectPath: {
                const std::string* const s = v.TryGet<std::string>();
                auto input = prism::make<prism::TextInput>(s != nullptr ? *s : std::string{}, "");
                const Type type = v.GetType();
                input->onCommit = [setValue, type](const std::string& t) { setValue(Core::Variant::MakeText(type, t)); };
                value = input;
                break;
            }
            default: {
                auto label = prism::make<prism::Label>("", prism::FontRole::Small);
                label->setColor(prism::ThemeColor(&prism::Theme::textDim));
                value = label;
                break;
            }
        }
        value->setEnabled(writable);
        auto remove = prism::make<prism::Button>("", prism::Icon::Trash, prism::ButtonStyle::Flat);
        remove->setTooltip("Remove");
        remove->setEnabled(writable);
        remove->onClick = [this, key] { static_cast<void>(m_editor.RemoveSelectedObjectMetadata(key)); };
        auto line = prism::hbox(4.0F);
        line->add(name, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});
        line->add(value, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});
        line->add(remove, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
        static constexpr std::array<const char*, 4> kTypes{"Bool", "Int", "Float", "String"};
        const auto typeIndex = static_cast<std::size_t>(v.GetType());
        m_grid->addRow(category, typeIndex < kTypes.size() ? kTypes[typeIndex] : "Value", line);
    }
    // Add: a new key of the type picked, named uniquely.
    auto add = prism::make<prism::Button>("Add", prism::Icon::Plus, prism::ButtonStyle::Default);
    add->setEnabled(writable);
    std::weak_ptr<prism::Button> weakAdd = add;
    add->onClick = [this, weakAdd] {
        const auto addOf = [this](const Type type) {
            return [this, type] {
                for (int i = 1; i < 1000; ++i) {
                    const std::string key = i == 1 ? std::string("Key") : "Key" + std::to_string(i);
                    if (m_editor.AddSelectedObjectMetadata(key, Core::Variant::MakeDefault(type))) {
                        return;
                    }
                }
            };
        };
        std::vector<prism::MenuItem> items{prism::MenuItem::Item("Bool", addOf(Type::Bool)), prism::MenuItem::Item("Int", addOf(Type::Int)),
                                           prism::MenuItem::Item("Float", addOf(Type::Float)),
                                           prism::MenuItem::Item("String", addOf(Type::String))};
        if (auto b = weakAdd.lock()) {
            prism::showMenu(std::move(items), b->rect(), prism::PopupPlacement::Below);
        }
    };
    m_grid->addRow(category, "", add);
}

} // namespace AE::Editor
