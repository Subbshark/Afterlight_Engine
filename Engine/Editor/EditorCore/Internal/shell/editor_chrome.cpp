// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_chrome.h"
#include "prism/EditorSurface.h"
#include "editor_touch_controls.h"

#include "prism/Icons.h"

#include "editor_host.h"

#include "prism/Application.h"
#include "prism/Canvas.h"
#include "prism/EngineView.h"
#include "prism/Frames.h"
#include "prism/Layouts.h"
#include "prism/Theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace AE::Editor {
prism::Ref<prism::Widget> Panel(prism::Ref<prism::Widget> child) {
    auto border = prism::make<prism::Border>();
    border->setBackground(prism::ThemeColor(&prism::Theme::panel));
    border->setChild(std::move(child));
    return border;
}

prism::Ref<prism::Widget> WindowFooter(prism::Ref<prism::Widget> row) {
    const prism::Theme& t = prism::theme();
    auto footer = prism::make<prism::Border>();
    footer->setBackground(prism::ThemeColor(&prism::Theme::header));
    footer->setPadding(prism::Margin(t.space3, t.space2 + 2.0F, t.space3, t.space3));
    footer->setChild(std::move(row));
    return footer;
}

prism::Ref<prism::Button> ToolButton(const prism::Icon icon, std::string tooltip, std::string text) {
    auto button = prism::make<prism::Button>(std::move(text), icon, prism::ButtonStyle::Toolbar);
    button->setTooltip(std::move(tooltip));
    return button;
}

prism::Ref<prism::Widget> HSeparator() {
    // Groups in a toolbar are told apart by a gap, not a line.
    auto gap = prism::make<prism::Spacer>();
    gap->setFixedWidth(prism::theme().space3 + prism::theme().space2);
    return gap;
}

namespace {

[[nodiscard]] int CurrentWindow() {
    return prism::Application::exists() ? prism::Application::get().currentWindow() : 0;
}

} // namespace

// ------------------------------------------------------------------------------------------ logo

prism::Vec2 LogoBox::measure(prism::Vec2) {
    if (m_compact) {
        if (m_spansTwoRows) {
            return m_desired = constrain(prism::Vec2(kCompactTwoRowLogo - 6.0F, kCompactTwoRowLogo));
        }
        return m_desired = constrain(prism::Vec2(kCompactLogoBox - 3.0F, kCompactTitleRow));
    }
    return m_desired = constrain({kEditorLogoSize, TitleRowHeight() + TabRowHeight()});
}

void LogoBox::paint(prism::Canvas& c) {
    const prism::Theme& t = prism::theme();
    const prism::Rect r = rect();
    c.fillRect(r, t.header);
    const float side = std::max(0.0F, std::floor(std::min(r.w, r.h) - (m_compact ? 6.0F : 0.0F)));
    if (side <= 0.0F) return;
    const prism::Rect mark{std::floor(r.x + (r.w - side) * 0.5F),
                           std::floor(r.y + (r.h - side) * 0.5F), side, side};
    if (prism::hasBrandMark()) {
        prism::drawBrandMark(c, mark);
    } else {
        c.fillRoundRect(mark, side * 0.5F, t.accent);
    }
    if (!m_compact) c.hline(r.x, r.right(), r.bottom() - 1.0F, t.borderStrong);
}

// ---------------------------------------------------------------------------------- document tab

void DocumentTab::setIcon(const std::uint32_t* pixels, const int size) {
    if (pixels != m_icon) {
        m_icon = pixels;
        m_iconSize = size;
        invalidate();
    }
}

void DocumentTab::setName(std::string name) {
    if (name != m_name) {
        m_name = std::move(name);
        relayout();
    }
}

void DocumentTab::setFallbackIcon(const prism::Icon icon) {
    if (icon != m_fallback) {
        m_fallback = icon;
        invalidate();
    }
}

void DocumentTab::setActive(const bool active) {
    if (m_active != active) {
        m_active = active;
        invalidate();
    }
}
void DocumentTab::setDirty(const bool dirty) {
    if (dirty != m_dirty) {
        m_dirty = dirty;
        invalidate();
    }
}

void DocumentTab::setCompact(const bool compact) {
    if (compact != m_compact) {
        m_compact = compact;
        relayout();
    }
}

bool DocumentTab::onMouseDown(const prism::MouseEvent& e) {
    return e.button == prism::MouseButton::Left && accessActivate();
}

bool DocumentTab::onKeyDown(const prism::KeyEvent& e) {
    return (e.key == prism::Key::Enter || e.key == prism::Key::Space) && accessActivate();
}

bool DocumentTab::accessActivate() {
    if (!enabled() || !onClick) return false;
    onClick();
    return true;
}

prism::Vec2 DocumentTab::measure(prism::Vec2) {
    const float minW = m_compact ? 112.0F : m_nominalWidth;
    const float extra = m_compact ? 44.0F : 54.0F;
    const float w = std::clamp(std::ceil(prism::theme().ui->width(m_name)) + extra, minW, 220.0F);
    return m_desired = constrain(prism::Vec2(w, m_compact ? kCompactTitleRow : TabRowHeight()));
}

void DocumentTab::paint(prism::Canvas& c) {
    const prism::Theme& t = prism::theme();
    const prism::Rect r = rect();
    const float leftPad = m_compact ? 3.0F : 0.0F;
    const prism::Rect tab{r.x + leftPad, r.y + 2.0F, std::max(0.0F, r.w - leftPad),
                          r.h - 2.0F - (m_active ? 0.0F : 1.0F)};
    if (tab.empty()) return;
    c.pushClip(r);
    const prism::Color fill = m_active ? t.panel : t.control;
    c.fillRoundRect(tab, 4.0F, fill);
    c.fillRect(prism::Rect{tab.x, tab.bottom() - 4.0F, tab.w, 4.0F}, fill);
    if (m_active && !m_connected) {
        c.fillRect(prism::Rect{tab.x, tab.y, tab.w, 2.0F}, t.highlight);
    }
    const float iconSz = m_compact ? 13.0F : 14.0F;
    const prism::Rect iconBox{tab.x + (m_compact ? 7.0F : 9.0F), std::floor(tab.y + (tab.h - iconSz) * 0.5F), iconSz,
                              iconSz};
    if (m_icon != nullptr && m_iconSize > 0) {
        c.blitBlend(m_icon, m_iconSize, m_iconSize, m_iconSize, iconBox);
    } else {
        prism::drawIcon(c, m_fallback, iconBox, enabled() ? t.highlight : t.textDisabled);
    }
    const float textX = m_compact ? 24.0F : 28.0F;
    const float textPadR = m_compact ? 18.0F : 20.0F;
    c.textIn(*t.ui, prism::Rect{tab.x + textX, tab.y, std::max(16.0F, tab.w - textX - textPadR), tab.h}, m_name,
             enabled() ? t.textBright : t.textDisabled, prism::HAlign::Left, true);
    if (m_dirty) {
        c.fillCircle(prism::Vec2{tab.right() - 10.0F, tab.y + tab.h * 0.5F}, 3.0F, t.textBright);
    }
    prism::drawFocusRing(c, *this, tab.deflated(prism::Margin(2.0F)));
    c.popClip();
}

// ------------------------------------------------------------------------------------ tab strip

namespace {
constexpr float kStripArrowW = 20.0F;
constexpr float kStripTabMin = 96.0F;
constexpr float kStripTabMax = 220.0F;
constexpr float kStripCloseW = 18.0F;
}

float DocumentTabStrip::tabWidth(const int index) const {
    const float text = std::ceil(prism::theme().ui->width(m_tabs[static_cast<std::size_t>(index)].name));
    return std::clamp(text + 28.0F + kStripCloseW + 8.0F, kStripTabMin, kStripTabMax);
}

float DocumentTabStrip::contentWidth() const {
    float w = 0.0F;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        w += tabWidth(i) + 2.0F;
    }
    return w;
}

void DocumentTabStrip::setTabs(std::vector<Tab> tabs) {
    m_tabs = std::move(tabs);
    m_selected = std::min(m_selected, static_cast<int>(m_tabs.size()) - 1);
    m_first = std::clamp(m_first, 0, std::max(0, static_cast<int>(m_tabs.size()) - 1));
    relayout();
}

void DocumentTabStrip::setSelected(const int index) {
    const int clamped = index < 0 || index >= static_cast<int>(m_tabs.size()) ? -1 : index;
    if (clamped == m_selected) {
        return;
    }
    m_selected = clamped;
    ensureSelectedVisible();
    invalidate();
}

prism::Vec2 DocumentTabStrip::measure(const prism::Vec2 available) {
    const float room = std::max(kStripTabMin, available.x - m_reserve);
    const float w = std::min(contentWidth() + 4.0F, room);
    return m_desired = constrain(prism::Vec2(m_tabs.empty() ? 0.0F : w, TabRowHeight()));
}

void DocumentTabStrip::layout() {
    const float width = rect().w;
    m_overflow = contentWidth() + 4.0F > width + 0.5F;
    if (!m_overflow) m_first = 0; // a wider strip must not hide tabs once they all fit
    const float arrows = m_overflow ? kStripArrowW * 2.0F : 0.0F;
    const float limit = std::max(0.0F, width - arrows);
    m_x.assign(m_tabs.size(), 0.0F);
    float x = m_overflow ? kStripArrowW : 2.0F;
    m_lastVisible = -1;
    for (int i = m_first; i < static_cast<int>(m_tabs.size()); ++i) {
        const float w = tabWidth(i);
        m_x[static_cast<std::size_t>(i)] = x;
        if (x + w > limit + (m_overflow ? kStripArrowW : 0.0F) && m_lastVisible >= m_first) {
            break;
        }
        m_lastVisible = i;
        x += w + 2.0F;
    }
}

void DocumentTabStrip::arrange(const prism::Rect r) {
    prism::Widget::arrange(r);
    layout();
}

void DocumentTabStrip::ensureSelectedVisible() {
    if (m_selected < 0) {
        return;
    }
    if (m_selected < m_first) {
        m_first = m_selected;
    }
    // Scroll forward until the selected tab is inside the shown range.
    layout();
    while (m_selected > m_lastVisible && m_first < m_selected) {
        ++m_first;
        layout();
    }
    relayout();
}

prism::Rect DocumentTabStrip::tabRect(const int index) const {
    if (index < m_first || index > m_lastVisible || index >= static_cast<int>(m_tabs.size())) {
        return {};
    }
    const prism::Rect r = rect();
    const float x = r.x + m_x[static_cast<std::size_t>(index)];
    const float limitRight = r.right() - (m_overflow ? kStripArrowW : 0.0F);
    return prism::Rect{x, r.y + 2.0F, std::min(tabWidth(index), std::max(0.0F, limitRight - x)),
                       r.h - 2.0F - (index == m_selected ? 0.0F : 1.0F)};
}

prism::Rect DocumentTabStrip::closeRect(const int index) const {
    const prism::Rect t = tabRect(index);
    if (t.empty() || t.w < kStripCloseW + 14.0F) {
        return {};
    }
    return prism::Rect{t.right() - kStripCloseW - 4.0F, t.y + (t.h - kStripCloseW) * 0.5F, kStripCloseW, kStripCloseW};
}

prism::Rect DocumentTabStrip::leftArrowRect() const {
    return m_overflow ? prism::Rect{rect().x, rect().y + 2.0F, kStripArrowW, rect().h - 2.0F} : prism::Rect{};
}

prism::Rect DocumentTabStrip::rightArrowRect() const {
    return m_overflow ? prism::Rect{rect().right() - kStripArrowW, rect().y + 2.0F, kStripArrowW, rect().h - 2.0F} : prism::Rect{};
}

void DocumentTabStrip::paint(prism::Canvas& c) {
    const prism::Theme& t = prism::theme();
    c.pushClip(rect());
    for (int i = m_first; i <= m_lastVisible && i < static_cast<int>(m_tabs.size()); ++i) {
        const Tab& tab = m_tabs[static_cast<std::size_t>(i)];
        const prism::Rect r = tabRect(i);
        if (r.empty()) {
            continue;
        }
        const bool active = i == m_selected;
        const bool hot = i == m_hot;
        const prism::Color fill = active ? t.panel : (hot ? t.controlHover : t.control);
        if (m_connected) {
            c.fillRect(r, fill);
        } else {
            c.fillRoundRect(r, 4.0F, fill);
            c.fillRect({r.x, r.bottom() - 4.0F, r.w, 4.0F}, fill);
            if (active) c.fillRect({r.x, r.y, r.w, 2.0F}, t.highlight);
        }
        const prism::Rect iconBox{r.x + 8.0F, std::floor(r.y + (r.h - 14.0F) * 0.5F), 14.0F, 14.0F};
        prism::drawIcon(c, tab.icon, iconBox, active ? (m_connected ? t.textBright : t.highlight) : t.textDim);
        c.textIn(*t.ui, prism::Rect{r.x + 28.0F, r.y, std::max(16.0F, r.w - 28.0F - kStripCloseW - 8.0F), r.h}, tab.name,
                 active ? t.textBright : t.text, prism::HAlign::Left, true);
        const prism::Rect x = closeRect(i);
        if (!x.empty() && i == m_hotClose) {
            c.fillRoundRect(x, 3.0F, t.controlPress);
        }
        if (!x.empty() && tab.dirty && i != m_hotClose) {
            c.fillCircle(x.center(), 3.0F, t.textBright);
        } else if (!x.empty()) {
            prism::drawIcon(c, prism::Icon::Close, prism::Rect{x.x + 5.0F, x.y + 5.0F, 8.0F, 8.0F},
                            i == m_hotClose ? t.textBright : t.textDim, 1.3F);
        }
    }
    if (m_overflow) {
        const auto arrow = [&](const prism::Rect a, const bool left, const bool enabled) {
            const prism::Vec2 m = a.center();
            const prism::Color col = enabled ? t.text : t.textDisabled;
            const float d = left ? -1.0F : 1.0F;
            c.line({m.x - 2.5F * d, m.y - 5.0F}, {m.x + 2.5F * d, m.y}, col, 1.6F);
            c.line({m.x + 2.5F * d, m.y}, {m.x - 2.5F * d, m.y + 5.0F}, col, 1.6F);
        };
        arrow(leftArrowRect(), true, m_first > 0);
        arrow(rightArrowRect(), false, m_lastVisible < static_cast<int>(m_tabs.size()) - 1);
    }
    c.popClip();
}

bool DocumentTabStrip::onMouseDown(const prism::MouseEvent& e) {
    if (e.button != prism::MouseButton::Left) {
        return false;
    }
    if (m_overflow) {
        if (leftArrowRect().contains(e.pos)) {
            m_first = std::max(0, m_first - 1);
            relayout();
            return true;
        }
        if (rightArrowRect().contains(e.pos)) {
            if (m_lastVisible < static_cast<int>(m_tabs.size()) - 1) {
                ++m_first;
                relayout();
            }
            return true;
        }
    }
    for (int i = m_first; i <= m_lastVisible && i < static_cast<int>(m_tabs.size()); ++i) {
        if (closeRect(i).contains(e.pos)) {
            if (onClose) {
                onClose(i);
            }
            return true;
        }
        if (tabRect(i).contains(e.pos)) {
            if (onSelect) {
                onSelect(i);
            }
            return true;
        }
    }
    return false;
}

bool DocumentTabStrip::onMouseWheel(const prism::MouseEvent& e) {
    if (!m_overflow) {
        return false;
    }
    const float wheel = e.wheel.x != 0.0F ? -e.wheel.x : e.wheel.y;
    if (wheel == 0.0F) return false;
    const int step = wheel > 0.0F ? -1 : 1;
    const int next = std::clamp(m_first + step, 0, std::max(0, static_cast<int>(m_tabs.size()) - 1));
    if (step > 0 && m_lastVisible >= static_cast<int>(m_tabs.size()) - 1) {
        return true;
    }
    if (next != m_first) {
        m_first = next;
        relayout();
    }
    return true;
}

bool DocumentTabStrip::onMouseMove(const prism::MouseEvent& e) {
    int hot = -1;
    int hotClose = -1;
    for (int i = m_first; i <= m_lastVisible && i < static_cast<int>(m_tabs.size()); ++i) {
        if (closeRect(i).contains(e.pos)) {
            hot = hotClose = i;
        } else if (tabRect(i).contains(e.pos)) {
            hot = i;
        }
    }
    if (hot != m_hot || hotClose != m_hotClose) {
        m_hot = hot;
        m_hotClose = hotClose;
        invalidate();
    }
    return false;
}

void DocumentTabStrip::onMouseLeave() {
    if (m_hot != -1 || m_hotClose != -1) {
        m_hot = m_hotClose = -1;
        invalidate();
    }
}

// ------------------------------------------------------------------------------------ drag strip

prism::Vec2 DragStrip::measure(prism::Vec2) {
    return m_desired = constrain(prism::Vec2(m_extra ? 0.0F : 40.0F, m_extra ? 0.0F : TitleRowHeight()));
}

void DragStrip::arrange(prism::Rect r) {
    prism::Widget::arrange(r);
    if (prism::Application::exists()) {
        const int window = CurrentWindow();
        prism::Application::get().platform().setWindowCaption(m_extra ? ExtraCaptionId(window) : window,
                                                              visible() ? r : prism::Rect{});
    }
}

void DragStrip::paint(prism::Canvas& c) {
    if (m_extra || m_quiet || prism::editor_surface::enabled()) {
        return;
    }
    const prism::Rect r = rect();
    const prism::Rect hatch{r.x + 12.0F, r.y + 7.0F, std::max(0.0F, r.w - 24.0F), r.h - 14.0F};
    if (hatch.w > 4.0F) {
        c.pushClip(hatch);
        for (float x = hatch.x - hatch.h; x < hatch.right(); x += 6.0F) {
            c.line(prism::Vec2(x, hatch.bottom()), prism::Vec2(x + hatch.h, hatch.y), prism::theme().text.withAlpha(12), 1.0F);
        }
        c.popClip();
    }
}

bool DragStrip::onMouseDown(const prism::MouseEvent& e) {
    if (e.button == prism::MouseButton::Left && e.clicks >= 2 && prism::Application::exists()) {
        prism::Application::get().platform().toggleMaximizeWindow(CurrentWindow());
    }
    return e.button == prism::MouseButton::Left;
}

// --------------------------------------------------------------------------------- camera screen

namespace {
constexpr float kCameraScreenCaption = 20.0F;
constexpr float kCameraScreenMargin = 12.0F;

/// Clean PRISM window chrome button: Minimize, single Floating/Full toggle, or Close (red hover).
class WindowChromeButton final : public prism::Widget {
public:
    enum class Kind : std::uint8_t { Minimize, ToggleFloatFull, Close };
    WindowChromeButton(const Kind kind, std::function<void()> action)
        : m_kind(kind), m_action(std::move(action)) {}

    prism::Vec2 measure(prism::Vec2) override {
        // As tall as the title row allows, a little wider than tall; a finger gets the Touch density's sizes.
        const float h = std::max(18.0F, TitleRowHeight() - 2.0F);
        const bool touch=prism::Application::exists() && prism::Application::get().platform().singleSurface();
        return m_desired = constrain(prism::Vec2(touch ? 86.0F : h+8.0F,touch?std::max(34.0F,h):h));
    }

    const std::string& tooltipAt(prism::Vec2) const override {
        static const std::string kMinimize{"Minimize"};
        static const std::string kClose{"Close"};
        static const std::string kFloating{"Floating Window"};
        static const std::string kFull{"Full Screen"};
        if (m_kind == Kind::Minimize) {
            return kMinimize;
        }
        if (m_kind == Kind::Close) {
            return kClose;
        }
        return IsMaximized() ? kFloating : kFull;
    }

    void paint(prism::Canvas& c) override {
        const prism::Theme& t = prism::theme();
        const prism::Rect r = rect();
        const bool danger = m_kind == Kind::Close;
        if (m_pressed || m_hovered) {
            const prism::Color bg = danger ? (m_pressed ? t.error.darken(0.15F) : t.error)
                                           : (m_pressed ? t.controlPress : t.controlHover);
            c.fillRoundRect(r.inflated(-1.0F), 3.0F, bg);
        }
        const prism::Color fg = (danger && (m_hovered || m_pressed)) ? t.textBright
                                : (m_hovered ? t.textBright : t.textDim);
        const bool touch=prism::Application::exists() && prism::Application::get().platform().singleSurface();
        if(touch) {
            c.fillRoundRect(r.deflated(prism::Margin(2.f)),3.f,m_pressed?t.controlPress:m_hovered?t.controlHover:t.control);
            c.strokeRoundRect(r.deflated(prism::Margin(2.f)),3.f,t.borderSoft);
            const char* label=m_kind==Kind::Minimize?"Minimize":m_kind==Kind::Close?"Close":IsMaximized()?"Float":"Full Screen";
            c.textIn(*t.ui,r,label,fg,prism::HAlign::Center,true);
            return;
        }
        if (m_kind == Kind::Minimize) {
            const float y = std::floor(r.y + r.h * 0.5F + 2.0F);
            c.hline(r.x + 8.0F, r.right() - 8.0F, y, fg);
        } else if (m_kind == Kind::Close) {
            const float s = 8.0F;
            const prism::Rect box{std::floor(r.x + (r.w - s) * 0.5F), std::floor(r.y + (r.h - s) * 0.5F), s, s};
            prism::drawIcon(c, prism::Icon::Close, box, fg, 1.35F);
        } else {
            const bool full = IsMaximized();
            const float cx = std::floor(r.x + r.w * 0.5F);
            const float cy = std::floor(r.y + r.h * 0.5F);
            if (full) {
                // Currently Full -> show dual-pane Floating Window icon.
                const prism::Rect back{cx - 3.0F, cy - 5.0F, 8.0F, 7.0F};
                const prism::Rect front{cx - 5.0F, cy - 2.0F, 8.0F, 7.0F};
                c.strokeRect(back, fg, 1);
                c.fillRect(front, (m_hovered || m_pressed) ? t.controlHover : t.header);
                c.strokeRect(front, fg, 1);
                c.hline(front.x + 1.0F, front.right() - 1.0F, front.y + 1.0F, fg);
            } else {
                // Currently Floating -> show crisp Full Screen frame icon.
                const prism::Rect box{cx - 5.0F, cy - 4.0F, 10.0F, 8.0F};
                c.strokeRect(box, fg, 1);
                c.hline(box.x + 1.0F, box.right() - 1.0F, box.y + 1.0F, fg);
            }
        }
    }

    bool onMouseDown(const prism::MouseEvent& e) override {
        if (e.button != prism::MouseButton::Left) {
            return false;
        }
        m_pressed = true;
        invalidate();
        return true;
    }

    bool onMouseUp(const prism::MouseEvent& e) override {
        if (!m_pressed) {
            return false;
        }
        m_pressed = false;
        invalidate();
        if (rect().contains(e.pos) && m_action) {
            m_action();
        }
        return true;
    }

    void onMouseLeave() override {
        m_pressed = false;
        invalidate();
    }

private:
    [[nodiscard]] static bool IsMaximized() {
        return prism::Application::exists() &&
               prism::Application::get().platform().windowMaximized(CurrentWindow());
    }

    Kind m_kind;
    std::function<void()> m_action;
    bool m_pressed = false;
};

} // namespace

CameraScreen::CameraScreen() {
    auto view = prism::make<prism::EngineView>();
    view->mode = prism::EngineView::Mode::Hole;
    m_view = view;
    addChild(m_view);
}

void CameraScreen::setTitle(std::string title) {
    if (title != m_title) {
        m_title = std::move(title);
        invalidate();
    }
}

prism::Vec2 CameraScreen::measure(prism::Vec2 available) {
    return m_desired = constrain(available);
}

void CameraScreen::arrange(const prism::Rect r) {
    // Its corner of the view: a quarter of the width, 16:9, never smaller than readable.
    const float w = std::floor(std::clamp(r.w * 0.28F, 180.0F, 420.0F));
    const float h = std::floor(w * 9.0F / 16.0F);
    const prism::Rect frame{r.right() - w - kCameraScreenMargin - 2.0F,
                            r.bottom() - h - kCameraScreenCaption - kCameraScreenMargin - 2.0F, w + 2.0F,
                            h + kCameraScreenCaption + 2.0F};
    prism::Widget::arrange(frame);
    m_viewRect = prism::Rect{frame.x + 1.0F, frame.y + kCameraScreenCaption + 1.0F, w, h};
    m_view->arrange(m_viewRect);
}

void CameraScreen::paint(prism::Canvas& c) {
    const prism::Theme& t = prism::theme();
    const prism::Rect r = rect();
    c.shadow(r, 4, 10, prism::theme().shadow);
    c.fillRect(prism::Rect{r.x, r.y, r.w, kCameraScreenCaption + 1.0F}, t.header);
    c.textIn(*t.small, prism::Rect{r.x + 8.0F, r.y, r.w - 16.0F, kCameraScreenCaption}, m_title, t.textBright,
             prism::HAlign::Left, true);
    m_view->paint(c);
    c.strokeRect(r, t.borderStrong, 1);
}

bool CameraScreen::onMouseDown(const prism::MouseEvent& e) {
    return e.button == prism::MouseButton::Left;   // its own corner: a click there is not a viewport click
}

// -------------------------------------------------------------------------------- window buttons

void AddWindowButtons(prism::Box& row, std::function<void()> onClose, const bool mainWindow) {
    const bool singleSurface = prism::Application::exists() && prism::Application::get().platform().singleSurface();
    // Both document windows and tool/dialog windows use this chrome.
    if (const auto controls = MakeTouchControlsButton())
        row.add(controls, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    if (singleSurface && mainWindow) {
        return;
    }
    {
        auto minimize = prism::make<WindowChromeButton>(
            WindowChromeButton::Kind::Minimize,
            [] { prism::Application::get().platform().minimizeWindow(CurrentWindow()); });
        row.add(minimize, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    }
    // Single Floating <-> Full toggle button (works on both Desktop OS windows and Mobile single-surface pages).
    auto toggleFloatFull = prism::make<WindowChromeButton>(
        WindowChromeButton::Kind::ToggleFloatFull,
        [] { prism::Application::get().platform().toggleMaximizeWindow(CurrentWindow()); });
    auto close = prism::make<WindowChromeButton>(WindowChromeButton::Kind::Close, std::move(onClose));
    row.add(toggleFloatFull, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    row.add(close, prism::Slot{0.0F, prism::Margin(0.0F, 0.0F, 3.0F, 0.0F), prism::HAlign::Left, prism::VAlign::Center});
}

prism::Ref<prism::Widget> BuildToolWindowTitleBar(std::string title, const prism::Icon icon,
                                                     std::function<void()> onClose,
                                                     prism::Ref<prism::Box>* const outRow) {
    EditorHeaderDesc desc;
    desc.documentTab = prism::make<DocumentTab>();
    desc.documentTab->setName(std::move(title));
    desc.documentTab->setFallbackIcon(icon);
    desc.onClose = std::move(onClose);
    desc.outTitleRow = outRow;
    return BuildEditorHeader(std::move(desc));
}

namespace {

// Paint the divider behind the tabs. An active tab reaches the command bar and covers just its
// own segment. Neither the title-bar drag area nor an inactive tab covers the divider.
class EditorTabsRow final : public prism::Box {
public:
    EditorTabsRow() : Box(prism::Orientation::Horizontal) {}

    void arrange(prism::Rect r) override {
        float fixed = 0.0F;
        for (const auto& child : children()) {
            if (child->visible() && child->slot.fill == 0.0F) {
                fixed += child->desired().x + child->slot.pad.horizontal();
            }
        }
        if (fixed <= r.w || fixed <= 0.0F) {
            Box::arrange(r);
            return;
        }
        // Keep the full tab height but share the available width. Labels already ellipsize and
        // plugin tab strips already scroll their own items, so all remaining hit areas are real.
        Widget::arrange(r);
        float x = r.x;
        const float factor = r.w / fixed;
        for (const auto& child : children()) {
            if (!child->visible()) continue;
            const float left = child->slot.pad.l * factor;
            const float width = child->slot.fill == 0.0F ? child->desired().x * factor : 0.0F;
            child->arrange({x + left, r.y, width, r.h});
            x += left + width + child->slot.pad.r * factor;
        }
    }

    void paint(prism::Canvas& c) override {
        const auto r = rect();
        c.hline(r.x, r.right(), r.bottom() - 1.0F, prism::theme().borderStrong);
        c.pushClip(r);
        paintChildren(c);
        c.popClip();
    }
};

// Document tools, command rows and viewport controls keep their original actions and anchors,
// but use the same sizing, overflow navigation and clipping in every studio.
class EditorCommandViewport final : public prism::Widget {
public:
    enum class Lane { Command, Viewport, Tabs };
    explicit EditorCommandViewport(prism::Ref<prism::Widget> toolbar, Lane lane = Lane::Command)
        : m_toolbar(std::move(toolbar)), m_lane(lane) {
        addChild(m_toolbar);
    }

    prism::Vec2 measure(prism::Vec2 avail) override {
        m_natural = m_toolbar->visible() ? m_toolbar->measure(avail) : prism::Vec2{};
        if (m_lane == Lane::Tabs) {
            return m_desired = constrain({std::min(std::max(0.0F, avail.x - 170.0F), m_natural.x), TabRowHeight()});
        }
        const float minHeight = m_lane == Lane::Command ? kEditorCommandRowH : prism::theme().toolbarH;
        return m_desired = constrain({0.0F, std::max(minHeight, m_natural.y)});
    }

    void arrange(prism::Rect r) override {
        Widget::arrange(r);
        m_overflow = m_natural.x > r.w + 0.5F && r.w >= 2.0F * kArrow + 1.0F;
        const float gutter = m_overflow ? kArrow : 0.0F;
        m_visible = {r.x + gutter, r.y, std::max(0.0F, r.w - 2.0F * gutter), r.h};
        m_maxScroll = m_overflow ? std::max(0.0F, m_natural.x - m_visible.w) : 0.0F;
        m_offset = std::clamp(m_offset, 0.0F, m_maxScroll);
        m_toolbar->arrange({m_visible.x - m_offset, r.y, std::max(m_natural.x, m_visible.w), r.h});
    }

    void paint(prism::Canvas& c) override {
        const auto& t = prism::theme();
        const auto r = rect();
        if (m_lane == Lane::Command) {
            // The active document tab joins this surface with no accent cap.
            if(t.gloss<=0.f)c.fillRect(r,t.panel);
            else c.gradientV(r, t.panel, t.panel.mix(t.window, 0.38F));
            if (r.h > 0.0F) c.hline(r.x, r.right(), r.bottom() - 1.0F, t.border);
        } else if (m_lane == Lane::Viewport) {
            prism::editor_surface::band(c, r, t, t.panel);
        }
        c.pushClip(m_visible);
        paintChildren(c);
        c.popClip();
        if (m_overflow) {
            const auto arrow = [&](const float x, const float direction, const bool enabled) {
                const float y = r.center().y;
                const auto ink = enabled ? t.textBright : t.textDisabled;
                c.line({x - 3.0F * direction, y - 5.0F}, {x + 2.0F * direction, y}, ink, 1.5F);
                c.line({x + 2.0F * direction, y}, {x - 3.0F * direction, y + 5.0F}, ink, 1.5F);
            };
            arrow(r.x + kArrow * 0.5F, -1.0F, m_offset > 0.0F);
            arrow(r.right() - kArrow * 0.5F, 1.0F, m_offset < m_maxScroll);
        }
    }

    prism::Widget* hitTest(const prism::Vec2 p) override {
        if (!rect().contains(p) || !visible() || !enabled()) return nullptr;
        if (m_visible.contains(p)) {
            if (auto* child = m_toolbar->hitTest(p)) return child;
        }
        return m_overflow ? this : nullptr;
    }

    bool onMouseDown(const prism::MouseEvent& e) override {
        if (!m_overflow || e.button != prism::MouseButton::Left || m_visible.contains(e.pos)) return false;
        Scroll(e.pos.x < m_visible.x ? -m_visible.w * 0.75F : m_visible.w * 0.75F);
        return true;
    }

    bool onMouseWheel(const prism::MouseEvent& e) override {
        if (!m_overflow) return false;
        const float step = e.wheel.x != 0.0F ? e.wheel.x : -e.wheel.y;
        if (step == 0.0F) return false;
        Scroll(step * 48.0F);
        return true;
    }

private:
    void Scroll(float by) {
        const float next = std::clamp(m_offset + by, 0.0F, m_maxScroll);
        if (next == m_offset) return;
        m_offset = next;
        relayout();
    }

    static constexpr float kArrow = 22.0F;
    prism::Ref<prism::Widget> m_toolbar;
    Lane m_lane;
    prism::Vec2 m_natural{};
    prism::Rect m_visible{};
    float m_offset = 0.0F;
    float m_maxScroll = 0.0F;
    bool m_overflow = false;
};

class HubButton final : public prism::Button {
public:
    explicit HubButton(std::function<void()> goHome)
        : Button("", prism::Icon::None, prism::ButtonStyle::Flat) {
        setAccessName("Return to Hub");
        setTooltip("Return to Hub");
        onClick = std::move(goHome);
    }

    prism::Vec2 measure(prism::Vec2) override { return m_desired = constrain({44.0F, TabRowHeight()}); }

    void paint(prism::Canvas& c) override {
        const auto r = rect();
        const auto m = r.center();
        const auto& t = prism::theme();
        const auto ink = hovered() || focused() ? t.textBright : t.text;
        c.pushClip(r);
        c.polyline(std::array{m + prism::Vec2{-10, -1}, m + prism::Vec2{0, -10},
                              m + prism::Vec2{10, -1}}, ink, 1.5F);
        c.polyline(std::array{m + prism::Vec2{-7, -1}, m + prism::Vec2{-7, 8}, m + prism::Vec2{-2, 8},
                              m + prism::Vec2{-2, 2}, m + prism::Vec2{2, 2}, m + prism::Vec2{2, 8},
                              m + prism::Vec2{7, 8}, m + prism::Vec2{7, -1}}, ink, 1.5F);
        prism::drawFocusRing(c, *this, r.deflated(prism::Margin(2.0F)));
        c.popClip();
    }
};

} // namespace

prism::Ref<prism::Widget> BuildEditorHeader(EditorHeaderDesc desc) {
    auto row = prism::hbox();
    auto brand = prism::make<prism::SizeBox>();
    brand->setWidthOverride(44.0F);
    brand->setContent(prism::make<LogoBox>(/*compact*/ true));
    row->add(brand);
    auto product = prism::make<prism::Label>("Afterlight Engine", prism::FontRole::Semibold);
    product->setColor(prism::ThemeColor(&prism::Theme::textBright));
    row->add(product, prism::Slot{0.0F, prism::Margin(2.0F, 0.0F, 12.0F, 0.0F),
                                 prism::HAlign::Left, prism::VAlign::Center});
    if (!desc.menus.empty() || desc.compactMenuTail) {
        auto menu = prism::make<prism::Button>("", prism::Icon::Dots, prism::ButtonStyle::Toolbar);
        menu->setTooltip("Editor menus");
        menu->setAccessName("Editor menus");
        std::weak_ptr<prism::Button> anchor = menu;
        menu->onClick = [anchor, entries = std::move(desc.menus),
                         tail = std::move(desc.compactMenuTail), isLevel = desc.mainWindow] {
            const auto button = anchor.lock();
            if (!button) return;
            std::vector<prism::MenuItem> items;
            auto& extensions = prism::MenuExtensions::global();
            for (const auto& entry : entries) {
                auto commands = entry.factory ? entry.factory() : std::vector<prism::MenuItem>{};
                extensions.merge(entry.title, commands);
                items.push_back(prism::MenuItem::Sub(entry.title, std::move(commands)));
            }
            // Level owns arbitrary plugin top-level menus. Other windows keep their
            // existing commands and extensions of the menus they already expose.
            if (isLevel) for (const auto& extension : extensions.topLevelMenus()) {
                if (std::ranges::any_of(entries, [&](const auto& entry) { return entry.title == extension; })) continue;
                std::vector<prism::MenuItem> commands;
                extensions.merge(extension, commands);
                items.push_back(prism::MenuItem::Sub(extension, std::move(commands)));
            }
            if (tail) for (auto& command : tail()) items.push_back(std::move(command));
            prism::showMenu(std::move(items), button->rect(), prism::PopupPlacement::Below);
        };
        row->add(menu, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
    }
    row->add(prism::make<DragStrip>(false, true), prism::Slot{1.0F});
    AddWindowButtons(*row, std::move(desc.onClose), desc.mainWindow);

    auto tabRow = prism::make<EditorTabsRow>();
    if (desc.onReturnToHub) {
        tabRow->add(prism::make<HubButton>(std::move(desc.onReturnToHub)));
    }
    if (desc.documentTab) {
        desc.documentTab->setCompact(false);
        desc.documentTab->setConnected(true);
        desc.documentTab->setAccessRole(prism::AccessRole::Tab);
        tabRow->add(desc.documentTab, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Fill});
    }
    for (const prism::Ref<prism::Widget>& extra : desc.afterDocumentTab) {
        if (extra) {
            if (auto* document = dynamic_cast<DocumentTab*>(extra.get())) {
                document->setAccessRole(prism::AccessRole::Tab);
                document->setConnected(true);
            } else if (auto* strip = dynamic_cast<DocumentTabStrip*>(extra.get())) {
                strip->setConnected(true);
            }
            tabRow->add(extra, prism::Slot{0.0F, prism::Margin(6.0F, 0.0F, 0.0F, 0.0F),
                                          prism::HAlign::Left, prism::VAlign::Fill});
        }
    }
    tabRow->add(prism::make<DragStrip>(true), prism::Slot{1.0F});

    auto titleRow = prism::make<prism::SizeBox>();
    titleRow->setHeightOverride(std::max(42.0F, TitleRowHeight() + 6.0F));
    titleRow->setContent(row);
    auto tabRowBox = prism::make<prism::SizeBox>();
    tabRowBox->setHeightOverride(TabRowHeight());
    tabRowBox->setContent(tabRow);

    auto right = prism::vbox();
    right->add(titleRow);
    right->add(tabRowBox);

    auto top = prism::hbox();
    top->add(right, prism::Slot{1.0F});
    if (desc.outTitleRow != nullptr) {
        *desc.outTitleRow = top;
    }

    auto bar = prism::make<prism::Border>();
    bar->setBackground(prism::ThemeColor(&prism::Theme::header));
    bar->setChild(top);
    if (desc.toolbarRow != nullptr) {
        auto combined = prism::vbox();
        combined->add(bar);
        combined->add(prism::make<EditorCommandViewport>(std::move(desc.toolbarRow)));
        return combined;
    }
    return bar;
}

prism::Ref<prism::Widget> WrapViewportToolbar(prism::Ref<prism::Widget> toolbar) {
    return prism::make<EditorCommandViewport>(std::move(toolbar), EditorCommandViewport::Lane::Viewport);
}

prism::Ref<prism::PanelFrame> FrameEditorViewport(prism::Ref<prism::Widget> body,
                                                       prism::Ref<prism::Widget> controls) {
    auto frame = prism::make<prism::PanelFrame>();
    frame->setFilled(false);
    if (controls) {
        auto column = prism::vbox();
        column->add(std::move(controls));
        column->add(std::move(body), prism::Slot{1.0F});
        frame->setChild(column);
    } else {
        frame->setChild(std::move(body));
    }
    return frame;
}

prism::Ref<prism::Widget> WrapDocumentTools(prism::Ref<prism::Widget> tools) {
    return prism::make<EditorCommandViewport>(std::move(tools), EditorCommandViewport::Lane::Tabs);
}

} // namespace AE::Editor
