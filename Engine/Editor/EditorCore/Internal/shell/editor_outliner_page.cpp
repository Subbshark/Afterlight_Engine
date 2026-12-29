// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_outliner_page.h"
#include "editor_outliner_search.h"
#include "prefab_instance_component.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace AE::Editor {

namespace {

void PaintOutlinerStripe(prism::Canvas& canvas, int row, prism::Rect rect) {
    const auto& t = prism::theme();
    canvas.fillRect(rect, (row % 2 == 0) ? t.panel.mix(t.field, 0.55F)
                                         : t.panel.mix(t.header, 0.15F));
}

} // namespace

void OutlinerTree::paintRow(prism::Canvas& canvas, int row, prism::Rect rect, bool hover) {
    // Keep Prism's selection, indent guides, hover and drop indicators on top.
    PaintOutlinerStripe(canvas, row, rect);
    prism::TreeView::paintRow(canvas, row, rect, hover);
}

Scene::Entity OutlinerResults::Current() const {
    return m_current < 0 || m_rows.empty() ? Scene::kInvalidEntity : m_rows[m_current].entity;
}

void OutlinerResults::Replace(std::vector<Row> rows, bool reset) {
    const auto previous = Current();
    m_rows = std::move(rows);
    m_current = 0;
    if (!reset) {
        // Removing a highlighted object must not transfer an Enter press to its replacement.
        m_current = -1;
        const auto found = std::find_if(m_rows.begin(), m_rows.end(), [previous](const Row& row) {
            return row.entity == previous;
        });
        if (found != m_rows.end()) {
            m_current = static_cast<int>(found - m_rows.begin());
        }
    } else {
        m_scroll = 0;
    }
    relayout();
    invalidate();
}

void OutlinerResults::Move(int delta) {
    if (!m_rows.empty()) {
        m_current = std::clamp(m_current + delta, 0, rowCount() - 1);
        ensureVisible(m_current);
    }
}

void OutlinerResults::Activate() {
    if (Current() != Scene::kInvalidEntity && onActivate) {
        onActivate(Current());
    }
}

bool OutlinerResults::onRowDown(int row, const prism::MouseEvent& event, prism::Rect) {
    if (event.button != prism::MouseButton::Left) {
        return false;
    }
    m_current = row;
    invalidate();
    Activate();
    return true;
}

const std::string& OutlinerResults::tooltipAt(prism::Vec2 point) const {
    const int row = rowAt(point);
    return row < 0 ? tooltip() : m_rows[row].tooltip;
}

void OutlinerResults::paintRow(prism::Canvas& c, int row, prism::Rect r, bool hover) {
    const auto& t = prism::theme();
    const Row& item = m_rows[row];
    PaintOutlinerStripe(c, row, r);
    if (m_current == row || hover) {
        c.fillRect(r, m_current == row ? t.rowSelected : t.rowHover);
    }
    if (m_current == row) {
        c.fillRect({r.x, r.y + 2, 2, r.h - 4}, t.highlight);
    }
    if (item.icon) {
        const int size = item.icon.size;
        c.blitBlend(item.icon.pixels, size, size, size, {r.x + 5, r.y + (r.h - 16) / 2, 16, 16});
    }
    const float x = r.x + 27, width = std::max(0.f, r.w - 34), half = r.h / 2;
    const float badge = width >= 145 && !item.type.empty() ? std::min(112.f, width * .4f) : 0;
    c.textIn(*t.ui, {x, r.y + 1, width - badge, half}, item.name, t.textBright, prism::HAlign::Left, true);
    if (badge > 0) {
        c.textIn(*t.small, {x + width - badge + 4, r.y + 1, badge - 4, half}, item.type,
                 t.textDim, prism::HAlign::Right, true);
    }
    c.textIn(*t.small, {x, r.y + half - 1, width, half}, item.path, t.textDim, prism::HAlign::Left, true);
}

void OutlinerPage::Attach(const prism::Ref<prism::TextInput>& input, const prism::Ref<prism::Button>& prefabToggle,
                          const prism::Ref<prism::Widget>& tree) {
    m_input = input;
    m_prefabToggle = prefabToggle;
    auto columns = prism::vbox(0.f);
    columns->add(prism::TreeView::objectColumnHeader());
    columns->add(tree, prism::Slot{1.0F});
    m_tree = columns;
    m_title = prism::make<prism::Label>("", prism::FontRole::Semibold);
    results = prism::make<OutlinerResults>();
    m_notice = prism::make<prism::Label>("", prism::FontRole::Small);
    m_notice->setColor(&prism::Theme::textDim);
    m_notice->setVisible(false);
    hint = prism::make<prism::Label>("", prism::FontRole::Small);
    hint->setColor(&prism::Theme::textDim);
    m_title->setVisible(false);
    results->setVisible(false);
    hint->setVisible(false);
    add(m_tree, prism::Slot{1.0F});
    add(m_title);
    add(m_notice);
    add(results, prism::Slot{1.0F});
    add(hint);
}

namespace {

std::uint64_t EntityKey(const Scene::Entity entity) {
    return (static_cast<std::uint64_t>(entity.index) << 32U) | entity.generation;
}

} // namespace

void OutlinerPage::ClearPrefabMatches() {
    m_sources.clear();
    m_matches.clear();
    m_nextSource = 0;
    m_nextPoll = {};
}

bool OutlinerPage::UpdatePrefabMatches(Core::EngineServices& services, const std::span<const PrefabCandidate> candidates) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= m_nextPoll) {
        m_nextPoll = now + std::chrono::milliseconds(80);
        std::unordered_set<Asset::AssetGuid> seen;
        std::vector<Asset::AssetGuid> sources;
        for (const auto& candidate : candidates) {
            const auto guid = candidate.instance->sourcePrefabGuid;
            if (seen.insert(guid).second) sources.push_back(guid);
        }
        std::erase_if(m_sources, [&](const auto& item) { return !seen.contains(item.first); });
        const auto deadline = now + std::chrono::milliseconds(2);
        // Round-robin; no filesystem calls when off, and many instances of one prefab share the same read.
        // Stop after a small batch or time budget (an individual bounded read/parse is synchronous).
        const auto revision = PrefabLightRecheckRevision();
        std::size_t probes = 0;
        for (std::size_t considered = 0; considered < sources.size() && probes < 8; ++considered) {
            m_nextSource %= sources.size();
            const auto guid = sources[m_nextSource++];
            auto& snapshot = m_sources[guid];
            if (snapshot.checked && snapshot.recheckRevision == revision && now < snapshot.nextCheck) continue;
            snapshot.Poll(services, guid);
            ++probes;
            if (std::chrono::steady_clock::now() >= deadline) break;
        }
    }

    std::unordered_map<std::uint64_t, PrefabLightMatch> next;
    next.reserve(candidates.size());
    for (const auto& candidate : candidates) {
        const auto found = m_sources.find(candidate.instance->sourcePrefabGuid);
        const auto match = found == m_sources.end() ? PrefabLightMatch::Pending :
            ComparePrefabLight(*candidate.instance, candidate.light, found->second.source)
                .FilterState(*candidate.instance, found->second, m_prefabFields);
        next.emplace(EntityKey(candidate.entity), match);
    }
    if (next == m_matches) return false;
    m_matches = std::move(next);
    return true;
}

PrefabLightMatch OutlinerPage::PrefabMatch(const Scene::Entity entity) const {
    const auto found = m_matches.find(EntityKey(entity));
    return found == m_matches.end() ? PrefabLightMatch::OutOfScope : found->second;
}

bool OutlinerPage::Sync(const void* document, const std::filesystem::path& level, const bool available,
                        const std::uint32_t prefabFields) {
    const auto& provider = OutlinerSearch();
    const void* owner = available ? provider.owner : nullptr;
    const bool documentChanged = m_document != document || m_level != level;
    if (owner != m_provider || documentChanged) {
        // Keep the original Scene Finder scoping of a provider's query. A toggle never clears text.
        if (owner != m_provider || owner) m_input->setText("");
        m_provider = owner;
        m_document = document;
        m_level = level;
        m_input->setPlaceholder(owner ? provider.placeholder : "Search");
        m_input->setTooltip(owner ? provider.help : "");
        changed = true;
    }
    const auto fields = available ? prefabFields : 0U;
    if (documentChanged || fields == 0U) m_prefabToggle->setChecked(false);
    m_prefabToggle->setVisible(fields != 0U);
    if (fields != m_prefabFields || documentChanged) {
        m_prefabFields = fields;
        ClearPrefabMatches();
        changed = true;
    }
    const bool filtering = FilteringPrefabs();
    if (filtering != m_filteredPrefabs) {
        ClearPrefabMatches();
        m_filteredPrefabs = filtering;
        changed = true;
    }

    const auto& text = m_input->text();
    const bool hasText = text.find_first_not_of(" \t\r\n") != std::string::npos;
    const bool active = filtering || (owner && hasText);
    const auto next = active && hasText ? text : "";
    if (active != m_searching || next != query) {
        query = next;
        m_searching = active;
        m_tree->setVisible(!active);
        m_title->setVisible(active);
        results->setVisible(active);
        hint->setVisible(active);
        if (!active) {
            m_notice->setVisible(false);
            results->Replace({}, true);
        }
        changed = true;
    }
    if (changed) results->setAccessName(filtering ? "Prefab Overrides results" : owner ? provider.title : "");
    return Enabled();
}

void OutlinerPage::Show(std::vector<OutlinerResults::Row> rows, const std::size_t unavailable, const std::size_t pending) {
    const bool filtering = FilteringPrefabs();
    const std::string count = rows.empty() ? (filtering && pending ? "Checking…" : "No matches") :
        std::to_string(rows.size()) + (rows.size() == 1 ? " result" : " results");
    m_title->setText((filtering ? "Prefab Overrides" : OutlinerSearch().title) + std::string("  ·  ") + count);
    m_notice->setVisible(pending != 0U || unavailable != 0U);
    if (m_notice->visible()) {
        std::string status;
        if (pending != 0U) status = std::to_string(pending) + " checking";
        if (unavailable != 0U) {
            if (!status.empty()) status += "  ·  ";
            status += std::to_string(unavailable) + " unavailable";
        }
        m_notice->setText(std::move(status));
        m_notice->setTooltip("Unavailable: a source is missing, unreadable, or changed, or the instance cannot be safely compared.");
    }
    hint->setVisible(!rows.empty() || !m_notice->visible());
    hint->setText(rows.empty() ? (filtering ? "No matching root light overrides" : "Try another name or type")
                               : "Enter to focus   ·   Esc to clear search");
    results->Replace(std::move(rows), changed);
}

prism::Reply OutlinerPage::onPreviewKeyDown(const prism::KeyEvent& event) {
    if (!Enabled() || (!m_input->focused() && !results->focused())) {
        return prism::Reply::unhandled();
    }
    if (event.key == prism::Key::Escape && !m_input->text().empty()) {
        m_input->setText("", true);
        return prism::Reply::handled();
    }
    if (!Searching()) {
        return prism::Reply::unhandled();
    }
    switch (event.key) {
        case prism::Key::Up: results->Move(-1); break;
        case prism::Key::Down: results->Move(1); break;
        case prism::Key::Enter: results->Activate(); break;
        default: return prism::Reply::unhandled();
    }
    return prism::Reply::handled();
}

} // namespace AE::Editor
