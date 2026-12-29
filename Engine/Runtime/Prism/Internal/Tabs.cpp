// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "prism/Tabs.h"
#include "prism/EditorSurface.h"
#include "prism/Frames.h"
#include "prism/Application.h"

namespace prism {

int TabView::addTab(std::string title, Icon icon, Ref<Widget> page, bool closable) {
  m_tabs.push_back({std::move(title), icon, page, closable, {}});
  addChild(std::move(page));
  return int(m_tabs.size()) - 1;
}

TabView::Page TabView::takeTab(int i) {
  if (i < 0 || i >= count()) return {};
  Tab t = std::move(m_tabs[size_t(i)]);
  m_tabs.erase(m_tabs.begin() + i);
  removeChild(t.page.get());
  if (m_cur > i || m_cur >= count()) m_cur = std::max(0, m_cur - 1);
  relayout();
  return {std::move(t.title), t.icon, std::move(t.page), t.closable};
}

int TabView::insertTab(int index, Page p) {
  index = std::clamp(index, 0, count());
  m_tabs.insert(m_tabs.begin() + index, Tab{std::move(p.title), p.icon, p.page, p.closable, {}});
  addChild(std::move(p.page));
  m_cur = index;
  relayout();
  return index;
}

int TabView::indexOf(const std::string& title) const {
  for (int i = 0; i < count(); i++) if (m_tabs[size_t(i)].title == title) return i;
  return -1;
}

int TabView::indexOf(const Widget* page) const {
  for (int i = 0; i < count(); ++i) if (m_tabs[size_t(i)].page.get() == page) return i;
  return -1;
}

void TabView::setStripLeading(Ref<Widget> w) {
  if(m_leading)removeChild(m_leading.get());
  m_leading=w;
  if(w)addChild(std::move(w));
  relayout();
}
void TabView::setStripExtras(Ref<Widget> w) {
  if (m_extras) removeChild(m_extras.get());
  m_extras = w;
  addChild(std::move(w));
}

void TabView::setCurrent(int i) {
  if (i < 0 || i >= count() || i == m_cur) return;
  m_cur = i;
  relayout();
  if (onChange) onChange(i);
}

void TabView::arrange(Rect r) {
  m_rect = r;
  const Theme& t = theme();
  Vec2 extras{};
  if (m_extras) extras = m_extras->measure({r.w, t.tabH});
  Vec2 leading{};
  if(m_leading)leading=m_leading->measure({r.w,t.tabH});
  const float startX=r.x+leading.x;
  const float width = std::max(0.0f, r.w - leading.x - (m_extras ? extras.x + 4.0f : 0.0f));
  std::vector<Tab*> shown;
  shown.reserve(m_tabs.size());
  for (auto& tab : m_tabs) {
    if (!m_stripFilter || m_stripFilter(tab.page.get())) shown.push_back(&tab);
    else tab.rect = {};
  }
  const int shownCount = static_cast<int>(shown.size());
  m_stripHeight = (shownCount == 0 && m_stripFilter && !m_extras && !m_leading) ? 0.0f : t.tabH;
  if (m_adaptiveStrip && shownCount > 0) {
    // Preserve natural widths when there is room, then compress. Wrap only when a
    // single strip would make targets too small, and leave room for the page.
    const int capacity = std::max(1, static_cast<int>(width / std::max(42.0f, t.minTarget)));
    const int maxRows = std::max(1, static_cast<int>(std::max(0.0f, r.h - t.tabH) / t.tabH));
    const int rows = std::min(maxRows, (shownCount + capacity - 1) / capacity);
    const int perRow = (shownCount + rows - 1) / rows;
    m_stripHeight = float((shownCount + perRow - 1) / perRow) * t.tabH;
    for (int start = 0, row = 0; start < shownCount; start += perRow, ++row) {
      const int end = std::min(shownCount, start + perRow);
      float natural = 0.0f;
      for (int i = start; i < end; ++i) natural += tabWidth(*shown[size_t(i)]);
      const float equal = width / float(end - start);
      float x = startX;
      for (int i = start; i < end; ++i) {
        auto& tab = *shown[size_t(i)];
        const float w = natural <= width ? tabWidth(tab) : equal;
        tab.rect = {x, r.y + float(row) * t.tabH, w, t.tabH};
        x += w;
      }
    }
  } else {
    float x = startX;
    for (auto* tab : shown) {
      const float w = tabWidth(*tab);
      tab->rect = {x, r.y, w, t.tabH};
      x += w;
    }
  }
  if(m_leading)m_leading->arrange({r.x,r.y,leading.x,t.tabH});
  if (m_extras) m_extras->arrange({r.right() - extras.x - 4, r.y, extras.x, t.tabH});
  Rect body{r.x, r.y + m_stripHeight, r.w, std::max(0.f, r.h - m_stripHeight)};
  if (!m_bodyCollapsed && m_cur >= 0 && m_cur < count()) {
    m_tabs[size_t(m_cur)].page->measure(body.size());
    m_tabs[size_t(m_cur)].page->arrange(body);
  }
}

float TabView::tabWidth(const Tab& tab) const {
  return 14 + (tab.icon != Icon::None ? 22.f : 0.f) + std::ceil(theme().ui->width(tab.title)) + 14 + (tab.closable ? 20.f : 0.f);
}

int TabView::tabAt(Vec2 p) const {
  for (int i = 0; i < count(); i++) {
    const auto& r = m_tabs[size_t(i)].rect;
    if (r.w > 0 && r.h > 0 && r.contains(p)) return i;
  }
  return -1;
}

Widget* TabView::hitTest(Vec2 p) {
  if (!m_visible || !m_rect.contains(p)) return nullptr;
  if(m_leading && m_leading->visible())if(auto* h=m_leading->hitTest(p))return h;
  if (m_extras && m_extras->visible())
    if (Widget* h = m_extras->hitTest(p)) return h;
  if (!m_bodyCollapsed && p.y >= m_rect.y + m_stripHeight && m_cur >= 0 && m_cur < count())
    if (Widget* h = m_tabs[size_t(m_cur)].page->hitTest(p)) return h;
  return this;
}

bool TabView::onMouseDown(const MouseEvent& e) {
  if (e.button != MouseButton::Left && e.button != MouseButton::Middle) return false;
  int i = tabAt(e.pos);
  if (i < 0) return false;
  const Tab& tab = m_tabs[size_t(i)];
  if (tab.closable && (e.button == MouseButton::Middle || closeRect(tab).contains(e.pos))) {
    if (onClose) onClose(i);
    return true;
  }
  setCurrent(i);
  if (e.button == MouseButton::Left) armTabDrag(i, e.pos);
  return true;
}

// ---- drag & drop of tabs
bool TabView::armTabDrag(int index, Vec2 position) {
  if (dockGroup.empty() || index < 0 || index >= count() || m_dragging) return false;
  m_pressTab = index;
  m_pressPos = position;
  return true;
}

int TabView::insertionIndex(Vec2 p) const {
  for (int i = 0; i < count(); ++i) {
    const Rect r = m_tabs[size_t(i)].rect;
    if (r.w <= 0 || r.h <= 0) continue;
    if (p.y < r.y || (p.y < r.bottom() && p.x < r.x + r.w * 0.5f)) return i;
  }
  return count();
}

const std::string& TabView::tooltipAt(Vec2 p) const {
  const int tab = tabAt(p);
  return m_adaptiveStrip && tab >= 0 ? m_tabs[size_t(tab)].title : Widget::tooltipAt(p);
}

TabView::DropTarget TabView::findDrop(Vec2 p) {
  DropTarget d;
  Widget* w = Application::get().widgetAt(p);
  TabView* tv = nullptr;
  for (Widget* x = w; x && !tv; x = x->parent()) tv = dynamic_cast<TabView*>(x);
  if (!tv || tv->dockGroup.empty() || tv->dockGroup != dockGroup) return d;
  d.view = tv;
  d.strip = p.y < tv->m_rect.y + tv->m_stripHeight;
  if (d.strip) {
    d.index = tv->insertionIndex(p);
    d.zone = DockZone::Center;
  } else {
    d.index = tv->count();
    Rect body{tv->m_rect.x, tv->m_rect.y + tv->m_stripHeight, tv->m_rect.w, std::max(0.0f, tv->m_rect.h - tv->m_stripHeight)};
    float relX = (p.x - body.x) / std::max(1.0f, body.w);
    float relY = (p.y - body.y) / std::max(1.0f, body.h);

    if (relX < 0.25f) {
      d.zone = DockZone::Left;
      d.indicatorRect = Rect{body.x, body.y, body.w * 0.5f, body.h};
    } else if (relX > 0.75f) {
      d.zone = DockZone::Right;
      d.indicatorRect = Rect{body.x + body.w * 0.5f, body.y, body.w * 0.5f, body.h};
    } else if (relY < 0.25f) {
      d.zone = DockZone::Top;
      d.indicatorRect = Rect{body.x, body.y, body.w, body.h * 0.5f};
    } else if (relY > 0.75f) {
      d.zone = DockZone::Bottom;
      d.indicatorRect = Rect{body.x, body.y + body.h * 0.5f, body.w, body.h * 0.5f};
    } else {
      d.zone = DockZone::Center;
      d.indicatorRect = body;
    }
  }
  return d;
}

bool TabView::onMouseMove(const MouseEvent& e) {
  if (m_pressTab >= 0 && !m_dragging && (e.pos - m_pressPos).length() > 6) {
    m_dragging = true;
    Application::get().setDragPainter([self = weak_from_this()](Canvas& c) {
      if (auto widget = self.lock()) static_cast<TabView&>(*widget).paintDrag(c);
    });
  }
  if (m_dragging) {
    m_dragPos = e.pos;
    m_drop = findDrop(e.pos);
    invalidate();
    return true;
  }
  int i = tabAt(e.pos);
  if (i != m_hot) { m_hot = i; invalidate(); }
  return false;
}

bool TabView::onMouseUp(const MouseEvent& e) {
  bool wasDragging = m_dragging;
  int from = m_pressTab;
  DropTarget d = m_drop;
  endDrag();
  if (wasDragging && from >= 0 && from < count() && !d.view && onTabTorn) {
    Page p = takeTab(from);
    onTabTorn(this, std::move(p), e.pos);
    if (onTabsChanged) onTabsChanged();
    Application::get().invalidateLayout();
    return true;
  }
  if (!wasDragging || from < 0 || from >= count() || !d.view) return false;
  TabView* dst = d.view;
  int idx = d.index;
  if (dst == this) {
    if (d.zone == DockZone::Center && (idx == from || idx == from + 1)) return true;     // dropped where it already is
    Page p = takeTab(from);
    if (d.zone != DockZone::Center && onDockSplit) {
      onDockSplit(dst, d.zone, std::move(p));
    } else {
      if (idx > from) idx--;
      insertTab(idx, std::move(p));
    }
  } else {
    Page p = takeTab(from);
    if (d.zone != DockZone::Center && onDockSplit) {
      onDockSplit(dst, d.zone, std::move(p));
    } else if (d.zone != DockZone::Center && dst->onDockSplit) {
      dst->onDockSplit(dst, d.zone, std::move(p));
    } else {
      dst->insertTab(idx, std::move(p));
    }
    if (onTabsChanged) onTabsChanged();
  }
  if (dst->onTabsChanged) dst->onTabsChanged();
  else if (dst == this && onTabsChanged) onTabsChanged();
  Application::get().invalidateLayout();
  return true;
}

void TabView::endDrag() {
  if (m_dragging) Application::get().setDragPainter({});
  m_dragging = false;
  m_pressTab = -1;
  m_drop = {};
}

void TabView::paintDrag(Canvas& c) {
  if (!m_dragging || m_pressTab < 0 || m_pressTab >= count()) return;
  const Theme& t = theme();
  // drop indicator
  if (m_drop.view) {
    TabView* v = m_drop.view;
    if (m_drop.strip) {
      Rect anchor{};
      bool insertBefore = false;
      for (int i = 0; i < v->count(); ++i) {
        const Rect r = v->m_tabs[size_t(i)].rect;
        if (r.w <= 0 || r.h <= 0) continue;
        anchor = r;
        if (i >= m_drop.index) { insertBefore = true; break; }
      }
      const float x = anchor.w <= 0 ? v->m_rect.x + 2 : (insertBefore ? anchor.x : anchor.right());
      const float y = anchor.w <= 0 ? v->m_rect.y : anchor.y;
      c.fillRect({x - 1, y + 3, 3, t.tabH - 6}, t.highlight);
    } else {
      Rect highlight = m_drop.indicatorRect.w > 0 ? m_drop.indicatorRect : Rect{v->m_rect.x, v->m_rect.y + v->m_stripHeight, v->m_rect.w, v->m_rect.h - v->m_stripHeight};
      c.fillRect(highlight, t.highlight.alpha(0.12f));
      c.strokeRect(highlight.deflated(1), t.highlight, 2);
    }
  }
  // ghost
  const Tab& tab = m_tabs[size_t(m_pressTab)];
  float w = tabWidth(tab);
  Rect g{m_dragPos.x - w * 0.5f, m_dragPos.y - t.tabH * 0.5f, w, t.tabH};
  c.shadow(g, 3, 8, Color(0, 0, 0, 255));
  c.fillRoundRect(g, 3, t.header);
  c.strokeRoundRect(g, 3, m_drop.view ? t.highlight : t.borderStrong);
  float x = g.x + 14;
  if (tab.icon != Icon::None) { drawIcon(c, tab.icon, {x, g.y + (g.h - 16) * 0.5f, 16, 16}, t.highlight); x += 22; }
  c.textIn(*t.medium, {x, g.y, g.w - (x - g.x), g.h}, tab.title, t.textBright, HAlign::Left, false);
}

void TabView::paint(Canvas& c) {
  const Theme& t = theme();
  if (m_adaptiveStrip) c.pushClip(m_rect);
  Rect strip{m_rect.x, m_rect.y, m_rect.w, m_stripHeight};
  editor_surface::band(c, strip, t, t.header);
  editor_surface::panel(c, {m_rect.x, strip.bottom(), m_rect.w, std::max(0.0f, m_rect.h - m_stripHeight)}, t);
  for (int i = 0; i < count(); i++) {
    const Tab& tab = m_tabs[size_t(i)];
    bool cur = i == m_cur, hot = i == m_hot;
    Rect r = tab.rect;
    if (r.w <= 0 || r.h <= 0) continue;
    if (cur) {
      if (editor_surface::enabled()) {
        editor_surface::raised(c, r.deflated(Margin(1.f, 2.f, 1.f, 0.f)), t, t.panel);
        c.fillRect({r.x + 3.f, r.bottom() - 1.f, std::max(0.f, r.w - 6.f), 1.f}, t.highlight);
      } else {
        c.fillRect(r, t.panel);
        c.fillRect({r.x, r.y, r.w, 2}, t.highlight);
      }
    } else if (hot) {
      c.fillRect({r.x, r.y + 2, r.w, r.h - 2}, t.rowHover);
    }
    float x = r.x + 14;
    const Color fg = cur ? t.textBright : (hot ? t.text : t.textDim);
    const float closeW = tab.closable ? 22.0f : 0.0f;
    if (m_adaptiveStrip && r.w < tabWidth(tab)) x = r.x + 5.0f;
    const bool iconOnly = m_adaptiveStrip && tab.icon != Icon::None && r.w - closeW < 57.0f;
    if (tab.icon != Icon::None) {
      const float iconSize = std::clamp(r.w - closeW - 4.0f, 0.0f, 16.0f);
      if (iconSize > 0.0f) {
        const float iconX = iconOnly ? r.x + (r.w - closeW - iconSize) * 0.5f : x;
        drawIcon(c, tab.icon, {iconX, r.y + (r.h - iconSize) * 0.5f + 1, iconSize, iconSize},
                 cur ? t.highlight : fg);
      }
      x += 22;
    }
    if (!iconOnly) {
      const Font& font = cur ? *t.medium : *t.ui;
      const float tw = m_adaptiveStrip ? std::max(0.0f, r.right() - x - closeW - 4.0f)
                                       : std::ceil(font.width(tab.title)) + 2.0f;
      c.textIn(font, {x, r.y + 1, tw, r.h - 1}, tab.title, fg, HAlign::Left, m_adaptiveStrip);
    }
    if (tab.closable) {
      Rect cr = closeRect(tab);
      bool over = hot && cr.contains(Application::get().mousePos());
      if (over) c.fillRoundRect(cr.deflated(1), 3, t.controlHover);
      drawIcon(c, Icon::Close, cr.deflated(2), over ? t.textBright : t.textDim, 1.3f);
    }
  }
  if (m_tabs.empty() && !emptyText.empty())
    c.textIn(*t.ui, {m_rect.x, m_rect.y + t.tabH, m_rect.w, std::max(0.f, m_rect.h - t.tabH)}, emptyText, t.textDisabled, HAlign::Center);
  if(m_leading)m_leading->paint(c);
  if (m_extras) m_extras->paint(c);
  if (!m_bodyCollapsed && m_cur >= 0 && m_cur < count()) {
    if (m_adaptiveStrip) c.pushClip({strip.x, strip.bottom(), strip.w, std::max(0.f, m_rect.bottom() - strip.bottom())});
    m_tabs[size_t(m_cur)].page->paint(c);
    if (m_adaptiveStrip) c.popClip();
  }
  if (m_adaptiveStrip) c.popClip();
  if (m_framed) {
    const FrameState state = holdsFocus(*this) ? FrameState::Active : (m_hovered ? FrameState::Hover : FrameState::Rest);
    drawFrame(c, m_rect, t.radiusPanel, frameOutline(t, state), t.window, false);
  }
}

} // namespace prism
