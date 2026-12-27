// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "editor_icons.h"
#include "editor_prefab_source.h"
#include "entity.h"
#include "prism/Views.h"

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace AE::Editor {

class OutlinerTree final : public prism::TreeView {
protected:
    void paintRow(prism::Canvas& canvas, int row, prism::Rect rect, bool hover) override;
};

class OutlinerResults final : public prism::VirtualList {
public:
    struct Row {
        Scene::Entity entity;
        std::string name, type, path, tooltip;
        EditorIcons::Image icon;
    };

    OutlinerResults() { setRowHeightFromTheme(20); }
    void Replace(std::vector<Row> rows, bool reset);
    void Move(int delta);
    void Activate();
    Scene::Entity Current() const;
    bool capturesTyping() const override { return true; }
    const std::string& tooltipAt(prism::Vec2 point) const override;
    std::function<void(Scene::Entity)> onActivate;

private:
    int rowCount() const override { return static_cast<int>(m_rows.size()); }
    bool onRowDown(int row, const prism::MouseEvent& event, prism::Rect) override;
    void paintRow(prism::Canvas& c, int row, prism::Rect rect, bool hover) override;
    std::vector<Row> m_rows;
    int m_current = 0;
};

class OutlinerPage final : public prism::Box {
public:
    OutlinerPage() : Box(prism::Orientation::Vertical, 4.0F) {}
    void Attach(const prism::Ref<prism::TextInput>& input, const prism::Ref<prism::Button>& prefabToggle,
                const prism::Ref<prism::Widget>& tree);
    bool Sync(const void* document, const std::filesystem::path& level, bool available, std::uint32_t prefabFields);
    struct PrefabCandidate {
        Scene::Entity entity;
        const Scene::PrefabInstanceComponent* instance;
        const Scene::LightComponent* light;
    };
    bool UpdatePrefabMatches(Core::EngineServices& services, std::span<const PrefabCandidate> candidates);
    [[nodiscard]] PrefabLightMatch PrefabMatch(Scene::Entity entity) const;
    prism::Reply onPreviewKeyDown(const prism::KeyEvent& event) override;
    void Show(std::vector<OutlinerResults::Row> rows, std::size_t unavailable, std::size_t pending);
    bool Enabled() const { return m_provider != nullptr || FilteringPrefabs(); }
    bool FilteringPrefabs() const { return m_prefabFields != 0U && m_prefabToggle->checked(); }
    bool Searching() const { return m_searching; }

    prism::Ref<OutlinerResults> results;
    prism::Ref<prism::Label> hint;
    std::string query;
    bool changed = false;
    std::uint64_t typeSignature = 0;

private:
    void ClearPrefabMatches();
    prism::Ref<prism::Button> m_prefabToggle;
    std::uint32_t m_prefabFields = 0;
    bool m_searching = false;
    bool m_filteredPrefabs = false;
    std::unordered_map<Asset::AssetGuid, PrefabLightSourceSnapshot> m_sources;
    std::unordered_map<std::uint64_t, PrefabLightMatch> m_matches;
    std::size_t m_nextSource = 0;
    std::chrono::steady_clock::time_point m_nextPoll{};
    prism::Ref<prism::TextInput> m_input;
    prism::Ref<prism::Widget> m_tree;
    prism::Ref<prism::Label> m_title;
    prism::Ref<prism::Label> m_notice;
    const void* m_provider = nullptr;
    const void* m_document = nullptr;
    std::filesystem::path m_level;
};

} // namespace AE::Editor
