// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_outliner_page.h"
#include "editor_outliner_search.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace AE::Editor {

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

void OutlinerPage::Attach(const prism::Ref<prism::TextInput>& input, const prism::Ref<prism::Widget>& tree) {
    m_input = input;
    m_tree = tree;
    m_title = prism::make<prism::Label>("", prism::FontRole::Semibold);
    results = prism::make<OutlinerResults>();
    hint = prism::make<prism::Label>("", prism::FontRole::Small);
    hint->setColor(&prism::Theme::textDim);
    m_title->setVisible(false);
    results->setVisible(false);
    hint->setVisible(false);
    add(m_tree, prism::Slot{1.0F});
    add(m_title);
    add(results, prism::Slot{1.0F});
    add(hint);
}

bool OutlinerPage::Sync(const void* document, const std::filesystem::path& level, bool available) {
    const auto& provider = OutlinerSearch();
    const void* owner = available ? provider.owner : nullptr;
    if (owner != m_provider || (owner && (m_document != document || m_level != level))) {
        m_provider = owner;
        m_document = document;
        m_level = level;
        m_input->setText("");
        m_input->setPlaceholder(owner ? provider.placeholder : "Search");
        m_input->setTooltip(owner ? provider.help : "");
        results->setAccessName(owner ? provider.title : "");
        changed = true;
    }
    const auto& text = m_input->text();
    const bool active = owner && text.find_first_not_of(" \t\r\n") != std::string::npos;
    if ((active && query != text) || (!active && Searching())) {
        query = active ? text : "";
        m_tree->setVisible(!active);
        m_title->setVisible(active);
        results->setVisible(active);
        hint->setVisible(active);
        if (!active) {
            results->Replace({}, true);
        }
        changed = true;
    }
    return owner != nullptr;
}

void OutlinerPage::Show(std::vector<OutlinerResults::Row> rows) {
    const std::string count = rows.empty() ? "No matches" :
        std::to_string(rows.size()) + (rows.size() == 1 ? " result" : " results");
    m_title->setText(OutlinerSearch().title + "  ·  " + count);
    hint->setText(rows.empty() ? "Try another name or type" : "Enter to focus   ·   Esc to clear");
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
