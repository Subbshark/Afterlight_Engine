// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "prism/Views.h"
#include "prism/EditorSurface.h"
#include "InspectorSurface.h"
#include "prism/ColorPicker.h"
#include "prism/Application.h"
#include "prism/Menu.h"
#include "prism/Docking.h"
#include <cstring>
#include <cctype>
#include <ctime>

namespace prism {
namespace editor_surface {
namespace { bool g_enabled = false; }
void setEnabled(bool value) { g_enabled = value; }
bool enabled() { return g_enabled; }
} // namespace editor_surface

namespace {
std::string lower(std::string s) {
  for (auto& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
  return s;
}
} // namespace

// ------------------------------------------------------------------ VirtualList
void VirtualList::arrange(Rect r) {
  m_rect = r;
  if (m_rowFromTheme) m_rowH = theme().rowH + m_rowExtra;
  if (m_toEnd) { m_scroll = contentH(); m_toEnd = false; }
  m_scroll = std::clamp(m_scroll, 0.f, std::max(0.f, contentH() - r.h));
}

int VirtualList::rowAt(Vec2 p) const {
  if (!m_rect.contains(p)) return -1;
  int i = int(std::floor((p.y - m_rect.y + m_scroll) / m_rowH));
  return i >= 0 && i < rowCount() ? i : -1;
}

void VirtualList::paint(Canvas& c) {
  // The body of docked lists and consoles uses the same surface as inspector cards.
  if (editor_surface::enabled()) editor_surface::panel(c, m_rect, theme());
  c.pushClip(m_rect);
  int n = rowCount();
  int first = std::max(0, int(std::floor(m_scroll / m_rowH)));
  int last = std::min(n - 1, int(std::floor((m_scroll + m_rect.h) / m_rowH)));
  for (int i = first; i <= last; i++) paintRow(c, i, rowRect(i), i == m_hoverRow && m_hovered);
  paintOverlay(c);
  c.popClip();
  m_bar.paint(c, m_rect, contentH(), m_scroll, m_hovered && Application::get().mousePos().x >= m_rect.right() - VScrollbar::W);
}

bool VirtualList::onMouseDown(const MouseEvent& e) {
  const bool singleSurf = Application::exists() && Application::get().platform().singleSurface();
  const float barHitW = singleSurf ? std::max(20.f, theme().scrollHitW()) : theme().scrollHitW();
  if (e.button == MouseButton::Left && VScrollbar::needed(contentH(), m_rect.h) && e.pos.x >= m_rect.right() - barHitW) {
    m_bar.mouseDown(e.pos, m_rect, contentH(), m_scroll);
    m_scroll = std::clamp(m_scroll, 0.f, std::max(0.f, contentH() - m_rect.h));
    invalidate();
    return true;
  }
  m_touchArmed = false;
  m_touchDragging = false;
  if (e.button == MouseButton::Left && singleSurf && VScrollbar::needed(contentH(), m_rect.h)) {
    m_touchArmed = true;
    m_touchStartY = m_touchLastY = e.pos.y;
  }
  int row = rowAt(e.pos);
  const bool handled = row >= 0 ? onRowDown(row, e, rowRect(row)) : false;
  return handled || m_touchArmed;
}

bool VirtualList::onMouseUp(const MouseEvent&) {
  bool was = m_bar.dragging || m_touchDragging;
  m_bar.mouseUp();
  m_touchArmed = false;
  m_touchDragging = false;
  return was;
}

bool VirtualList::onMouseMove(const MouseEvent& e) {
  if (m_bar.dragging) {
    m_bar.mouseMove(e.pos, m_rect, contentH(), m_scroll);
    m_scroll = std::clamp(m_scroll, 0.f, std::max(0.f, contentH() - m_rect.h));
    invalidate();
    return true;
  }
  if (m_touchArmed) {
    if (!m_touchDragging && std::abs(e.pos.y - m_touchStartY) >= 6.f) {
      m_touchDragging = true;
      m_touchLastY = e.pos.y;
    }
    if (m_touchDragging) {
      m_scroll = std::clamp(m_scroll - (e.pos.y - m_touchLastY), 0.f, std::max(0.f, contentH() - m_rect.h));
      m_touchLastY = e.pos.y;
      invalidate();
      return true;
    }
  }
  int r = rowAt(e.pos);
  if (r != m_hoverRow) { m_hoverRow = r; invalidate(); }
  return false;
}

bool VirtualList::onMouseWheel(const MouseEvent& e) {
  if (!VScrollbar::needed(contentH(), m_rect.h)) return false;
  m_scroll = std::clamp(m_scroll - e.wheel.y * m_rowH * 3, 0.f, std::max(0.f, contentH() - m_rect.h));
  invalidate();
  return true;
}

void VirtualList::ensureVisible(int row) {
  float top = float(row) * m_rowH;
  if (top < m_scroll) m_scroll = top;
  else if (top + m_rowH > m_scroll + m_rect.h) m_scroll = top + m_rowH - m_rect.h;
  m_scroll = std::clamp(m_scroll, 0.f, std::max(0.f, contentH() - m_rect.h));
  invalidate();
}

// ------------------------------------------------------------------ TreeView
namespace {
float treeIndent(Rect r, int depth, bool columns) {
  return r.x + (columns ? 49.f : 8.f) + float(depth)*14.f;
}
float objectTypeStart(Rect r) { return r.right()-std::clamp(r.w*.30f, 70.f, 150.f); }
Rect treeEye(Rect r, bool columns) {
  return {columns ? r.x+5.f : r.right()-24.f,r.center().y-8.f,16.f,16.f};
}
Rect treeLock(Rect r, bool columns) {
  return {columns ? r.x+25.f : r.right()-46.f,r.center().y-8.f,16.f,16.f};
}
class ObjectTreeHeader final : public Widget {
public:
  Vec2 measure(Vec2 size) override { return m_desired=constrain({size.x,22.f}); }
  void paint(Canvas& c) override {
    const auto& t=theme(); const auto r=rect();
    c.fillRect(r,t.header);
    const float x=objectTypeStart(r);
    c.fillRect({r.x+45.f,r.y,1.f,r.h},t.borderSoft);
    c.fillRect({x,r.y,1.f,r.h},t.borderSoft);
    drawIcon(c,Icon::Eye,treeEye(r,true),t.textDim);
    drawIcon(c,Icon::Lock,treeLock(r,true),t.textDim);
    c.textIn(*t.small,{r.x+51.f,r.y,std::max(0.f,x-r.x-55.f),r.h},"Object Name",t.textDim,HAlign::Left,true);
    c.textIn(*t.small,{x+6.f,r.y,std::max(0.f,r.right()-x-8.f),r.h},"Type",t.textDim,HAlign::Left,true);
    c.hline(r.x,r.right(),r.bottom()-1.f,t.border);
  }
};
}
Ref<Widget> TreeView::objectColumnHeader() { return make<ObjectTreeHeader>(); }

TreeView::TreeView() {
  setRowHeightFromTheme(0);
  m_edit = make<TextInput>();
  m_edit->setVisible(false);
  addChild(m_edit);
  m_edit->onCommit = [this](const std::string&) { endRename(true); };
  m_edit->onCancel = [this] { endRename(false); };
  m_edit->onBlur = [this] { if (m_renaming) endRename(true); };
}

TreeNode* TreeView::addNode(TreeNode* parent, std::string label, Icon icon, int id) {
  static int autoId = 1000000;
  TreeNode* p = parent ? parent : &m_root;
  auto n = std::make_unique<TreeNode>();
  n->label = std::move(label);
  n->icon = icon;
  n->id = id ? id : ++autoId;
  n->parent = parent;
  TreeNode* raw = n.get();
  p->kids.push_back(std::move(n));
  m_dirty = true;
  invalidate();
  return raw;
}

void TreeView::clear() {
  m_root.kids.clear();
  m_sel.clear();
  m_renaming = nullptr;
  m_dirty = true;
  invalidate();
}

TreeNode* TreeView::find(int id) {
  std::function<TreeNode*(TreeNode*)> rec = [&](TreeNode* n) -> TreeNode* {
    for (auto& k : n->kids) {
      if (k->id == id) return k.get();
      if (TreeNode* r = rec(k.get())) return r;
    }
    return nullptr;
  };
  return rec(&m_root);
}

bool TreeView::matches(const TreeNode* n) const {
  if (lower(n->label).find(m_filter) != std::string::npos) return true;
  for (auto& k : n->kids) if (matches(k.get())) return true;
  return false;
}

const std::vector<TreeView::Row>& TreeView::rows() const {
  if (m_dirty) {
    m_rows.clear();
    bool filt = !m_filter.empty();
    std::function<void(TreeNode*, int)> walk = [&](TreeNode* n, int d) {
      for (auto& k : n->kids) {
        if (filt && !matches(k.get())) continue;
        m_rows.push_back({k.get(), d});
        if (k->expanded || filt) walk(k.get(), d + 1);
      }
    };
    walk(const_cast<TreeNode*>(&m_root), 0);
    m_dirty = false;
  }
  return m_rows;
}

void TreeView::arrange(Rect r) {
  rows();
  VirtualList::arrange(r);
}

void TreeView::setFilter(std::string f) {
  m_filter = lower(std::move(f));
  m_dirty = true;
  relayout();
}

std::vector<TreeNode*> TreeView::selectedNodes() {
  std::vector<TreeNode*> v;
  for (auto& r : rows()) if (m_sel.count(r.n->id)) v.push_back(r.n);
  return v;
}

void TreeView::setSelection(const std::vector<int>& ids) {
  m_sel = std::set<int>(ids.begin(), ids.end());
  m_anchor = ids.empty() ? -1 : ids.back();
  for (int id : ids)
    if (TreeNode* n = find(id))
      for (TreeNode* p = n->parent; p; p = p->parent) if (!p->expanded) { p->expanded = true; m_dirty = true; }
  if (!ids.empty())
    for (int i = 0; i < rowCount(); i++) if (rows()[size_t(i)].n->id == ids.back()) { ensureVisible(i); break; }
  invalidate();
}

void TreeView::fire() {
  if (onSelect) onSelect(selectedNodes());
}

void TreeView::selectRow(int row, const MouseEvent* e) {
  TreeNode* n = rows()[size_t(row)].n;
  bool ctrl = e && (e->mods & ModCtrl), shift = e && (e->mods & ModShift);
  if (ctrl) {
    if (!m_sel.erase(n->id)) m_sel.insert(n->id);
    m_anchor = n->id;
  } else if (shift && m_anchor >= 0) {
    int a = -1;
    for (int i = 0; i < rowCount(); i++) if (rows()[size_t(i)].n->id == m_anchor) a = i;
    if (a < 0) a = row;
    m_sel.clear();
    for (int i = std::min(a, row); i <= std::max(a, row); i++) m_sel.insert(rows()[size_t(i)].n->id);
  } else {
    m_sel = {n->id};
    m_anchor = n->id;
  }
  ensureVisible(row);
  fire();
  invalidate();
}

bool TreeView::onRowDown(int row, const MouseEvent& e, Rect r) {
  Row rw = rows()[size_t(row)];
  TreeNode* n = rw.n;
  if (e.button == MouseButton::Right) {
    if (!isSelected(n)) selectRow(row, nullptr);
    if (onContext) onContext(n, e.pos);
    return true;
  }
  if (e.button != MouseButton::Left) return false;
  float x0 = treeIndent(r, rw.depth, m_objectColumns);
  bool kids = !n->kids.empty();
  if (kids && e.pos.x >= x0 - 2 && e.pos.x < x0 + 14) {
    n->expanded = !n->expanded;
    m_dirty = true;
    relayout();
    return true;
  }
  if (n->toggles) {
    Rect eye=treeEye(r,m_objectColumns), lock=treeLock(r,m_objectColumns);
    if (eye.inflated(2).contains(e.pos)) { n->visible = !n->visible; if (onVisibilityToggle) onVisibilityToggle(n); invalidate(); return true; }
    if (lock.inflated(2).contains(e.pos)) { n->locked = !n->locked; if (onLockToggle) onLockToggle(n); invalidate(); return true; }
  }
  if (e.clicks >= 2) {
    if (onActivate) onActivate(n);
    else if (kids) { n->expanded = !n->expanded; m_dirty = true; relayout(); }
    return true;
  }
  selectRow(row, &e);
  if (onDropNode && !m_renaming) {
    m_dragId = n->id;
    m_dragFrom = e.pos;
    m_dragging = false;
    m_dropId = 0;
  }
  return true;
}

bool TreeView::dropTarget(Vec2 p, TreeNode*& target, DropWhere& where) {
  target = nullptr;
  const int row = rowAt(p);
  if (row < 0 || row >= rowCount()) return false;
  TreeNode* dragged = find(m_dragId);
  TreeNode* over = rows()[size_t(row)].n;
  if (dragged == nullptr || over == nullptr) return false;
  for (TreeNode* up = over; up != nullptr; up = up->parent)
    if (up == dragged) return false;  // onto itself or below itself
  const Rect r = rowRect(row);
  const float t = (p.y - r.y) / std::max(1.f, r.h);
  where = t < 0.25f ? DropWhere::Before : t > 0.75f ? DropWhere::After : DropWhere::Inside;
  // A root row (the parent of everything) only takes children.
  if (over->parent == &m_root || over->parent == nullptr) where = DropWhere::Inside;
  if (canDropNode && !canDropNode(dragged, over, where)) return false;
  target = over;
  return true;
}

bool TreeView::onMouseMove(const MouseEvent& e) {
  if (m_dragId != 0) {
    if (!m_dragging && (std::abs(e.pos.x - m_dragFrom.x) > 5 || std::abs(e.pos.y - m_dragFrom.y) > 5)) m_dragging = true;
    if (m_dragging) {
      TreeNode* target = nullptr;
      DropWhere where = DropWhere::Inside;
      const int before = m_dropId;
      const DropWhere beforeWhere = m_dropWhere;
      m_dropId = dropTarget(e.pos, target, where) ? target->id : 0;
      m_dropWhere = where;
      if (m_dropId != before || m_dropWhere != beforeWhere) invalidate();
      // Near the edges the list scrolls, so a far row can be reached.
      if (e.pos.y < m_rect.y + 12) { m_scroll = std::max(0.f, m_scroll - 6); relayout(); }
      else if (e.pos.y > m_rect.bottom() - 12) { m_scroll += 6; relayout(); }
      return true;
    }
  }
  return VirtualList::onMouseMove(e);
}

bool TreeView::onMouseUp(const MouseEvent& e) {
  if (m_dragId != 0) {
    const bool dragging = m_dragging;
    TreeNode* dragged = find(m_dragId);
    TreeNode* target = nullptr;
    DropWhere where = DropWhere::Inside;
    const bool ok = dragging && dropTarget(e.pos, target, where);
    m_dragId = 0;
    m_dragging = false;
    m_dropId = 0;
    invalidate();
    if (ok && dragged != nullptr && target != nullptr && onDropNode) {
      onDropNode(dragged, target, where);
      return true;
    }
    if (dragging) return true;
  }
  return VirtualList::onMouseUp(e);
}

bool TreeView::onKeyDown(const KeyEvent& e) {
  if (m_renaming || rowCount() == 0) return false;
  int cur = -1;
  for (int i = 0; i < rowCount(); i++) if (rows()[size_t(i)].n->id == m_anchor) cur = i;
  switch (e.key) {
  case Key::Down: selectRow(std::min(rowCount() - 1, cur + 1), nullptr); return true;
  case Key::Up: selectRow(std::max(0, cur - 1), nullptr); return true;
  case Key::Home: selectRow(0, nullptr); return true;
  case Key::End: selectRow(rowCount() - 1, nullptr); return true;
  case Key::Left: case Key::Right: {
    if (cur < 0) return true;
    TreeNode* n = rows()[size_t(cur)].n;
    if (e.key == Key::Left) {
      if (!n->kids.empty() && n->expanded) { n->expanded = false; m_dirty = true; relayout(); }
      else if (n->parent)
        for (int i = 0; i < rowCount(); i++) if (rows()[size_t(i)].n == n->parent) { selectRow(i, nullptr); break; }
    } else if (!n->kids.empty()) {
      if (!n->expanded) { n->expanded = true; m_dirty = true; relayout(); }
      else selectRow(std::min(rowCount() - 1, cur + 1), nullptr);
    }
    return true;
  }
  case Key::F2: if (cur >= 0) beginRename(rows()[size_t(cur)].n); return true;
  case Key::Delete: if (cur >= 0 && onDelete) onDelete(rows()[size_t(cur)].n); return true;
  case Key::Enter: if (cur >= 0 && onActivate) onActivate(rows()[size_t(cur)].n); return true;
  default: return false;
  }
}

void TreeView::paintRow(Canvas& c, int row, Rect r, bool hover) {
  const Theme& t = theme();
  const Row& rw = rows()[size_t(row)];
  TreeNode* n = rw.n;
  bool sel = isSelected(n);
  if (m_objectColumns && !sel && !hover)
    c.fillRect(r, row % 2 ? t.panel : t.panel.mix(t.window,.25f));
  if (sel) {
    const Color selected = m_focused ? t.rowSelected : t.rowSelectedInactive;
    if (editor_surface::enabled() && !m_objectColumns) editor_surface::raised(c, r.deflated(Margin(2.f, 1.f)), t, selected, 4.f);
    else c.fillRect(r, selected);
    if (m_focused) c.fillRect({r.x, r.y, 2, r.h}, t.highlight);
  } else if (hover) {
    c.fillRect(r, t.rowHover);
  }
  float x = treeIndent(r, rw.depth, m_objectColumns);
  bool filt = !m_filter.empty();
  if (m_guides && rw.depth > 0) {
    // Column of level j: the centre of the expander arrow of the object at depth j - 1.
    const auto col = [&](int depth) { return std::floor(treeIndent(r, depth - 1, m_objectColumns) + 6) + 0.5f; };
    const auto isLast = [](const TreeNode* node) {
      const TreeNode* p = node->parent;
      return p == nullptr || p->kids.empty() || p->kids.back().get() == node;
    };
    const Color guide = t.border.lighten(0.25f);
    const float mid = std::floor(r.y + r.h * 0.5f) + 0.5f;
    // This row's elbow.
    const float cx = col(rw.depth);
    c.line({cx, r.y}, {cx, isLast(n) ? mid : r.bottom()}, guide, 1.0f);
    c.line({cx, mid}, {x + (n->kids.empty() ? 12.0f : -2.0f), mid}, guide, 1.0f);
    // Continuing lines of the ancestors that still have siblings below.
    const TreeNode* a = n->parent;
    for (int d = rw.depth - 1; d >= 1 && a != nullptr; --d, a = a->parent) {
      if (!isLast(a)) c.line({col(d), r.y}, {col(d), r.bottom()}, guide, 1.0f);
    }
  }
  if (!n->kids.empty())
    drawIcon(c, n->expanded || filt ? Icon::TriDown : Icon::TriRight, {x - 1, r.y + (r.h - 14) * 0.5f, 14, 14}, hover ? t.text : t.textDim);
  x += 16;
  Color ic = n->hasTint ? n->tint : t.textDim;
  if (!n->visible) ic = ic.alpha(0.4f);
  const bool showChildren = !n->kids.empty() && (n->expanded || filt);
  const auto* iconImage = showChildren && n->expandedImage ? n->expandedImage : n->image;
  if (iconImage != nullptr && n->imageSize > 0) {
    c.blitBlend(iconImage, n->imageSize, n->imageSize, n->imageSize, {x, std::floor(r.y + (r.h - 16) * 0.5f), 16, 16});
  } else {
    drawIcon(c, n->icon, {x, r.y + (r.h - 16) * 0.5f, 16, 16}, ic);
  }
  x += 22;
  float rightEdge = r.right() - 6;
  if (n->toggles) {
    Rect eye=treeEye(r,m_objectColumns), lock=treeLock(r,m_objectColumns);
    drawIcon(c, n->visible ? Icon::Eye : Icon::EyeOff, eye, n->visible ? t.textDim.alpha(0.8f) : t.textDisabled, 1.2f);
    if (n->locked) drawIcon(c, Icon::Lock, lock, t.warning, 1.2f);
    else if (hover || sel) drawIcon(c, Icon::Unlock, lock, t.textDisabled, 1.2f);
    if (!m_objectColumns) rightEdge = r.right() - 52;
  }
  if (m_objectColumns) {
    const float colX = objectTypeStart(r);
    c.fillRect({r.x+45.f,r.y,1.f,r.h},t.border);
    c.fillRect({colX,r.y,1.f,r.h},t.border);
    if (!n->badge.empty())
      c.textIn(*t.small,{colX+6.f,r.y,std::max(0.f,r.right()-colX-8.f),r.h},n->badge,t.textDim,HAlign::Left,true);
    rightEdge=colX-4.f;
  } else if (!n->badge.empty()) {
    // Fixed-width, left-aligned "type" column so every row's type starts at the same x.
    const float colW = 76;
    float colX = rightEdge - colW;
    if (colX > x + 60) {
      c.textIn(*t.small, {colX, r.y, colW, r.h}, n->badge, t.textDim, HAlign::Left, true);
      rightEdge = colX - 8;
    }
  }
  if (n == m_renaming) return;
  Color fg = !n->visible ? t.textDisabled : (sel ? t.textBright : t.text);
  c.textIn(*t.ui, {x, r.y, std::max(0.f, rightEdge - x), r.h}, n->label, fg);
}

void TreeView::paintOverlay(Canvas& c) {
  if (m_dragging && m_dropId != 0) {
    for (int i = 0; i < rowCount(); i++) {
      if (rows()[size_t(i)].n->id != m_dropId) continue;
      Rect rr = rowRect(i);
      const float x = treeIndent(rr, rows()[size_t(i)].depth, m_objectColumns);
      const Color accent = theme().highlight;
      if (m_dropWhere == DropWhere::Inside) {
        c.strokeRoundRect(rr.deflated(1), 3, accent, 2);
      } else {
        const float y = m_dropWhere == DropWhere::Before ? rr.y : rr.bottom() - 2;
        c.fillRect({x, y, rr.right() - x - 4, 2}, accent);
        c.fillCircle({x, y + 1}, 3, accent);
      }
    }
  }
  if (!m_renaming) return;
  int idx = -1;
  for (int i = 0; i < rowCount(); i++) if (rows()[size_t(i)].n == m_renaming) idx = i;
  if (idx < 0) { endRename(false); return; }
  Rect rr = rowRect(idx);
  float x = treeIndent(rr, rows()[size_t(idx)].depth,m_objectColumns) + 16 + 22 - 5;
  Rect er{x, rr.y + 1, std::max(0.f, (m_objectColumns ? objectTypeStart(rr)-4.f : rr.right()-56.f)-x), rr.h - 2};
  m_edit->measure(er.size());
  m_edit->arrange(er);
  m_edit->paint(c);
}

void TreeView::beginRename(TreeNode* n) {
  m_renaming = n;
  m_edit->setText(n->label);
  m_edit->setVisible(true);
  Application::get().setFocus(m_edit.get());
  m_edit->selectAll();
  invalidate();
}

void TreeView::endRename(bool apply) {
  if (!m_renaming) return;
  TreeNode* n = m_renaming;
  m_renaming = nullptr;
  std::string s = m_edit->text();
  m_edit->setVisible(false);
  if (m_edit->focused()) Application::get().setFocus(this);
  if (apply && !s.empty() && s != n->label) {
    n->label = s;
    if (onRename) onRename(n, s);
  }
  invalidate();
}

// ------------------------------------------------------------------ LogView
LogView::LogView() { setRowHeightFromTheme(-2); }

int LogView::severity(LogLevel l) {
  switch (l) {
  case LogLevel::Command: return 0;
  case LogLevel::Info: case LogLevel::Success: return 1;
  case LogLevel::Warning: return 2;
  case LogLevel::Error: return 3;
  }
  return 1;
}

void LogView::rebuild() {
  m_vis.clear();
  static const int minSeverity[4] = {0, 1, 2, 3};
  int need = minSeverity[std::clamp(m_verbosity, 0, 3)];
  for (int i = 0; i < int(m_entries.size()); i++) {
    const Entry& e = m_entries[size_t(i)];
    if (!m_on[int(e.level)]) continue;
    if (severity(e.level) < need) continue;
    if (!e.category.empty()) { auto it = m_cats.find(e.category); if (it != m_cats.end() && !it->second) continue; }
    if (!m_filter.empty() && lower(e.text + " " + e.category).find(m_filter) == std::string::npos) continue;
    m_vis.push_back(i);
  }
  relayout();
}

void LogView::add(LogLevel lv, std::string text, std::string category) {
  Message message{lv, std::move(text), std::move(category), std::time(nullptr)};
  addBatch(std::span<Message>(&message, 1));
}

void LogView::addBatch(std::span<Message> messages) {
  if (messages.empty()) return;
  const bool stick = atBottom();
  const int selectedEntry = m_sel >= 0 && m_sel < int(m_vis.size()) ? m_vis[size_t(m_sel)] : -1;
  for (Message& message : messages) {
    auto& text = message.text;
    auto& category = message.category;
    if (category.empty() && text.size() > 2 && text[0] == '[') {
      const size_t close = text.find(']');
      if (close != std::string::npos && close < 24) {
        category = text.substr(1, close - 1);
        size_t st = close + 1;
        while (st < text.size() && text[st] == ' ') st++;
        text = text.substr(st);
      }
    }
    if (!category.empty()) m_cats.emplace(category, true);
    char buf[16]{};
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &message.timestamp);
#else
    localtime_r(&message.timestamp, &tmv);
#endif
    std::strftime(buf, sizeof buf, "%H:%M:%S", &tmv);
    m_entries.push_back({message.level, buf, std::move(text), std::move(category)});
    m_counts[int(message.level)]++;
  }
  constexpr size_t maxEntries = 4000;
  const size_t removed = m_entries.size() > maxEntries ? m_entries.size() - maxEntries : 0;
  if (removed > 0) {
    for (size_t i = 0; i < removed; ++i) m_counts[int(m_entries[i].level)]--;
    m_entries.erase(m_entries.begin(), m_entries.begin() + static_cast<std::ptrdiff_t>(removed));
  }
  rebuild();
  m_sel = -1;
  if (selectedEntry >= 0 && static_cast<size_t>(selectedEntry) >= removed) {
    const int entry = selectedEntry - static_cast<int>(removed);
    const auto row = std::lower_bound(m_vis.begin(), m_vis.end(), entry);
    if (row != m_vis.end() && *row == entry) m_sel = static_cast<int>(row - m_vis.begin());
  }
  if (stick) scrollToEnd();
  if (onCountsChanged) onCountsChanged();
}

void LogView::clear() {
  m_entries.clear();
  m_cats.clear();
  for (int& c : m_counts) c = 0;
  m_sel = -1;
  rebuild();
  if (onCountsChanged) onCountsChanged();
}

void LogView::setLevelEnabled(LogLevel lv, bool on) { m_on[int(lv)] = on; rebuild(); }
void LogView::setTextFilter(std::string s) { m_filter = lower(std::move(s)); rebuild(); }
std::vector<std::string> LogView::categories() const {
  std::vector<std::string> v;
  for (auto& kv : m_cats) v.push_back(kv.first);
  return v;
}
void LogView::setCategoryEnabled(const std::string& cat, bool on) { m_cats[cat] = on; rebuild(); }
bool LogView::categoryEnabled(const std::string& cat) const { auto it = m_cats.find(cat); return it == m_cats.end() || it->second; }

std::string LogView::selectedText() const {
  if (m_sel < 0 || m_sel >= int(m_vis.size())) return "";
  const Entry& e = m_entries[size_t(m_vis[size_t(m_sel)])];
  return e.text;
}
std::string LogView::visibleText() const {
  std::string out;
  for (int i : m_vis) {
    const Entry& e = m_entries[size_t(i)];
    out += e.time + "  " + (e.category.empty() ? "" : "[" + e.category + "] ") + e.text + "\n";
  }
  return out;
}

// "dir/File.ext:123" (optionally ":col"): looks for a path-like token followed by :digits.
bool LogView::findSource(const std::string& t, Source& out) {
  static const char* exts[] = {".cpp", ".h", ".hpp", ".c", ".cc", ".cs", ".py", ".glsl", ".hlsl", ".lua", ".prism", ".json"};
  for (size_t i = 0; i < t.size(); i++) {
    if (t[i] != ':' || i + 1 >= t.size() || !std::isdigit(static_cast<unsigned char>(t[i + 1]))) continue;
    size_t b = i;
    while (b > 0 && (std::isalnum(static_cast<unsigned char>(t[b - 1])) || std::strchr("._/\\-", t[b - 1]))) b--;
    std::string path = t.substr(b, i - b);
    bool ok = false;
    for (const char* e : exts) { size_t n = std::strlen(e); if (path.size() > n && lower(path.substr(path.size() - n)) == e) { ok = true; break; } }
    if (!ok) continue;
    size_t e2 = i + 1;
    int line = 0;
    while (e2 < t.size() && std::isdigit(static_cast<unsigned char>(t[e2]))) line = line * 10 + (t[e2++] - '0');
    out = {b, e2, path, line};
    return true;
  }
  return false;
}

bool LogView::sourceAt(int row, Vec2 p, Rect r, Source* out) const {
  const Entry& e = m_entries[size_t(m_vis[size_t(row)])];
  Source s;
  if (!findSource(e.text, s)) return false;
  const Font& f = *theme().mono;
  float x0 = r.x + 28 + std::ceil(f.width(e.time)) + 12;
  if (!e.category.empty()) x0 += std::ceil(f.width("[" + e.category + "]")) + 8;
  float a = x0 + f.width(e.text.substr(0, s.begin)), b = x0 + f.width(e.text.substr(0, s.end));
  if (p.x < a || p.x > b) return false;
  if (out) *out = s;
  return true;
}

Cursor LogView::cursor() const { return m_overSource ? Cursor::Hand : Cursor::Arrow; }

bool LogView::onMouseMove(const MouseEvent& e) {
  bool over = false;
  int row = rowAt(e.pos);
  if (row >= 0 && row < int(m_vis.size())) over = sourceAt(row, e.pos, rowRect(row), nullptr);
  if (over != m_overSource) { m_overSource = over; invalidate(); }
  return VirtualList::onMouseMove(e);
}

void LogView::paintRow(Canvas& c, int row, Rect r, bool hover) {
  const Theme& t = theme();
  const Entry& e = m_entries[size_t(m_vis[size_t(row)])];
  if (row == m_sel) editor_surface::raised(c, r, t, t.rowSelected, editor_surface::enabled() ? 4.f : 0.f);
  else if (hover) c.fillRect(r, t.rowHover);
  else if (row % 2) c.fillRect(r, Color(255, 255, 255, 5));
  Color col = t.text;
  Icon ic = Icon::None;
  switch (e.level) {
  case LogLevel::Info: col = t.text; ic = Icon::Info; break;
  case LogLevel::Warning: col = t.warning; ic = Icon::Warning; break;
  case LogLevel::Error: col = t.error; ic = Icon::Error; break;
  case LogLevel::Command: col = t.highlight; ic = Icon::ChevronRight; break;
  case LogLevel::Success: col = t.success; ic = Icon::Check; break;
  }
  drawIcon(c, ic, {r.x + 8, r.y + (r.h - 12) * 0.5f, 12, 12}, e.level == LogLevel::Info ? t.textDim : col, 1.2f);
  const Font& f = *t.mono;
  float tw = std::ceil(f.width(e.time));
  c.textIn(f, {r.x + 28, r.y, tw + 2, r.h}, e.time, t.textDisabled, HAlign::Left, false);
  float x = r.x + 28 + tw + 12;
  if (!e.category.empty()) {                                      // category tag
    std::string tag = "[" + e.category + "]";
    float cw = std::ceil(f.width(tag));
    c.textIn(f, {x, r.y, cw + 2, r.h}, tag, t.highlight.mix(t.textDim, 0.35f), HAlign::Left, false);
    x += cw + 8;
  }
  Rect tr{x, r.y, r.w - (x - r.x) - 8, r.h};
  // search highlight
  if (!m_filter.empty()) {
    size_t p = lower(e.text).find(m_filter);
    if (p != std::string::npos) {
      float a = x + f.width(e.text.substr(0, p)), b = x + f.width(e.text.substr(0, p + m_filter.size()));
      c.fillRect({a - 1, r.y + 2, b - a + 2, r.h - 4}, t.highlight.alpha(0.30f));
    }
  }
  c.textIn(f, tr, e.text, col, HAlign::Left, false);
  Source s;
  if (findSource(e.text, s)) {                                    // clickable source: underline
    float a = x + f.width(e.text.substr(0, s.begin)), b = x + f.width(e.text.substr(0, s.end));
    c.fillRect({a, r.bottom() - 4, b - a, 1}, t.highlight);
  }
}

bool LogView::onRowDown(int row, const MouseEvent& e, Rect r) {
  if (e.button != MouseButton::Left && e.button != MouseButton::Right) return false;
  m_sel = row;
  invalidate();
  if (e.button == MouseButton::Left) {
    Source s;
    if (sourceAt(row, e.pos, r, &s) && onSourceClick) { onSourceClick(s.path, s.line); return true; }
    return true;
  }
  std::string txt = m_entries[size_t(m_vis[size_t(row)])].text;
  std::vector<MenuItem> cats;
  for (auto& cat : categories()) cats.push_back(MenuItem::Check(cat, categoryEnabled(cat), [this, cat] { setCategoryEnabled(cat, !categoryEnabled(cat)); }));
  if (cats.empty()) cats.push_back(MenuItem::Item("(no categories yet)", [] {}).disabled());
  std::vector<MenuItem> verb;
  const char* vn[4] = {"All messages", "Hide commands", "Warnings and errors", "Errors only"};
  for (int v = 0; v < 4; v++) verb.push_back(MenuItem::Check(vn[v], m_verbosity == v, [this, v] { setVerbosity(v); }));
  showContextMenu({MenuItem::Item("Copy Line", [txt] { Application::get().setClipboard(txt); }, "Ctrl+C", Icon::Copy),
                   MenuItem::Item("Copy All Visible", [this] { Application::get().setClipboard(visibleText()); }, "Ctrl+Shift+C", Icon::Copy),
                   MenuItem::Sep(),
                   MenuItem::Sub("Categories", std::move(cats), Icon::Filter),
                   MenuItem::Sub("Verbosity", std::move(verb), Icon::Layers),
                   MenuItem::Sep(),
                   MenuItem::Item("Clear Log", [this] { clear(); }, "", Icon::Trash)},
                  e.pos);
  return true;
}

bool LogView::onKeyDown(const KeyEvent& e) {
  if ((e.mods & ModCtrl) && e.key == Key::C) {
    if (e.mods & ModShift) { Application::get().setClipboard(visibleText()); return true; }
    if (m_sel >= 0 && m_sel < rowCount()) { Application::get().setClipboard(selectedText()); return true; }
  }
  return VirtualList::onKeyDown(e);
}

// ------------------------------------------------------------------ PropertyGrid
namespace {
Icon inspectorSectionIcon(std::string_view section) {
  const auto slash = section.find(" / ");
  const auto primary = section.substr(0, slash);
  const auto group = slash == std::string_view::npos ? std::string_view{} : section.substr(slash + 3);
  if (group.starts_with("Filter")) return Icon::Filter;
  if (group.starts_with("Shape") || group.starts_with("Fit to Mesh")) return Icon::Cube;
  if (group.starts_with("Surface")) return Icon::Material;
  if (group.starts_with("Preview")) return Icon::Eye;
  if (primary == "Transform") return Icon::Move;
  if (primary == "Object") return Icon::EntityAsset;
  if (primary == "Asset") return Icon::File;
  if (primary == "Project") return Icon::Bundle;
  if (primary == "Runtime") return Icon::Settings;
  if (primary == "IK") return Icon::TwoBoneIK;
  if (primary == "Boot") return Icon::NodeEntry;
  if (primary == "Crash Reporting") return Icon::Warning;
  if (primary == "Entity") return Icon::EntityAsset;
  if (primary == "Graph") return Icon::Blueprint;
  if (primary == "New Blueprint Class") return Icon::BlueprintClass;
  if (primary == "Variables") return Icon::NodeSlider;
  if (primary == "Parameters") return Icon::ParamFloat;
  if (primary == "State Machine") return Icon::StateMachine;
  if (primary == "States" || primary == "State") return Icon::StateGraph;
  if (primary == "Transitions") return Icon::NodeTransition;
  if (primary == "Conditions") return Icon::NodeCompare;
  if (primary == "Blend" || primary == "Blending") return Icon::NodeBlend;
  if (primary == "Curves") return Icon::Curve;
  if (primary == "Events") return Icon::AnimEvent;
  if (primary == "Motion Montage") return Icon::AnimMontage;
  if (primary == "Sections") return Icon::MontageSections;
  if (primary == "Playback") return Icon::Play;
  if (primary == "Particle System") return Icon::VfxGraph;
  if (primary.starts_with("Emitter: ")) return Icon::NodeEmitter;
  if (primary.starts_with("Shader")) return Icon::Shader;
  if (primary == "Preview Log") return Icon::OutputLog;
  if (primary == "Preview Position") return Icon::Move;
  if (primary == "Preview Sky") return Icon::Environment;
  if (primary == "Preview Sun") return Icon::DirectionalLight;
  if (primary == "Render profiling") return Icon::Profiler;
  if (primary == "Process") return Icon::NodeTick;
  if (primary == "Thread Group") return Icon::NodeBranch;
  if (primary == "Physics Interpolation") return Icon::Curve;
  if (primary == "Auto Translate") return Icon::Globe;
  if (primary == "Editor Description") return Icon::OutputLog;
  if (primary.starts_with("Collider") || primary.starts_with("Collision")) return Icon::Collider;
  if (primary.starts_with("Camera")) return Icon::Camera;
  if (primary.find("Light") != std::string_view::npos) return Icon::Light;
  if (primary.starts_with("Material")) return Icon::Material;
  if (primary.starts_with("BoxMesh")) return Icon::Cube;
  if (primary.starts_with("SphereMesh")) return Icon::Sphere;
  if (primary.starts_with("PlaneMesh")) return Icon::Plane;
  if (primary.starts_with("CylinderMesh")) return Icon::Cylinder;
  if (primary.find("Mesh") != std::string_view::npos) return Icon::MeshInstance;
  if (primary.starts_with("Render") || primary.starts_with("Surface")) return Icon::Shaded;
  if (primary.starts_with("Rigid")) return Icon::Rigid3D;
  if (primary.starts_with("Skeleton") || primary.starts_with("Ragdoll")) return Icon::Skeleton;
  if (primary.starts_with("Prefab")) return Icon::Prefab;
  if (primary.starts_with("Visibility")) return Icon::Eye;
  if (primary.starts_with("Script")) return Icon::Script;
  if (primary.starts_with("Animation")) return Icon::AnimClip;
  // Do not pretend unknown sections share a meaning by repeating a generic icon.
  return Icon::None;
}

bool wideInspectorField(const Widget* field, float available) {
  return available < 200.f && dynamic_cast<const Vec3Field*>(field) != nullptr;
}
} // namespace
int PropertyGrid::addCategory(std::string name, bool expanded) {
  int parent = -1;
  if (matte()) {
    const auto split = name.rfind(" / ");
    if (split != std::string::npos && split > 0 && split + 3 < name.size()) {
      const std::string path = name.substr(0, split);
      for (int i = 0; i < int(m_cats.size()); ++i)
        if (m_cats[size_t(i)].name == path) { parent = i; break; }
      if (parent < 0) {
        parent = addCategory(path, expanded);
        m_cats[size_t(parent)].synthetic = true;
      }
    }
    for (int i = 0; i < int(m_cats.size()); ++i) {
      auto& candidate = m_cats[size_t(i)];
      if (candidate.synthetic && candidate.name == name) {
        candidate.synthetic = false;
        candidate.initialExpanded = expanded;
        updatePresentation();
        return i;
      }
    }
  }
  Cat cat;
  cat.name = std::move(name);
  cat.initialExpanded = cat.expanded = expanded;
  cat.parent = parent;
  cat.depth = parent >= 0 ? m_cats[size_t(parent)].depth + 1 : 0;
  if (auto it = m_fold.find(stateKey(cat)); it != m_fold.end()) cat.expanded = it->second;
  m_cats.push_back(std::move(cat));
  updatePresentation();
  relayout();
  return int(m_cats.size()) - 1;
}

void PropertyGrid::addRow(int cat, std::string label, Ref<Widget> editor, std::string tip) {
  Row r;
  r.label = std::move(label);
  r.tip = std::move(tip);
  r.editor = editor;
  m_cats[size_t(cat)].rows.push_back(std::move(r));
  addChild(std::move(editor));
  applyVisibility();
}

void PropertyGrid::addRow(int cat, std::string label, Ref<Widget> editor, std::string tip, Ref<Widget> labelExtra) {
  addRow(cat, std::move(label), std::move(editor), std::move(tip));
  if (labelExtra) {
    m_cats[size_t(cat)].rows.back().extra = labelExtra;
    addChild(std::move(labelExtra));
    applyVisibility();
  }
}

void PropertyGrid::addStackedRow(int cat, std::string label, Ref<Widget> editor, std::string tip, Ref<Widget> labelExtra) {
  addRow(cat, std::move(label), std::move(editor), std::move(tip), std::move(labelExtra));
  m_cats[size_t(cat)].rows.back().forceStack = true;
  relayout();
}

void PropertyGrid::clear() {
  m_cats.clear();
  clearChildren();
}

bool PropertyGrid::matte() const {
  return editor_surface::enabled() && theme().gloss <= 0.f;
}
float PropertyGrid::indent(const Cat& cat) const {
  return matte() ? std::min(float(cat.depth) * 14.f, std::max(0.f, m_rect.w - 100.f)) : 0.f;
}
std::string PropertyGrid::stateKey(const Cat& cat) const { return m_scope + '\n' + cat.name; }
void PropertyGrid::remember(const Cat& cat) {
  if (m_fold.size() >= 4096 && !m_fold.contains(stateKey(cat))) m_fold.erase(m_fold.begin());
  m_fold[stateKey(cat)] = cat.expanded;
}
void PropertyGrid::setExpansionScope(std::string scope) {
  if (scope == m_scope) return;
  m_scope = std::move(scope);
  for (auto& cat : m_cats) {
    auto at = m_fold.find(stateKey(cat));
    cat.expanded = at == m_fold.end() ? cat.initialExpanded : at->second;
  }
  updatePresentation();
  relayout();
}
void PropertyGrid::setFilter(std::string query) {
  query = lower(std::move(query));
  if (m_query == query) return;
  m_query = std::move(query);
  updatePresentation();
  relayout();
  invalidate();
}
bool PropertyGrid::categoryExpanded(int i) const {
  return i >= 0 && size_t(i) < m_cats.size() && m_cats[size_t(i)].expanded;
}
void PropertyGrid::setAllExpanded(bool expanded) {
  for (auto& cat : m_cats) { cat.expanded = expanded; remember(cat); }
  updatePresentation(); relayout();
}
void PropertyGrid::resetExpansion() {
  for (auto& cat : m_cats) { cat.expanded = cat.initialExpanded; remember(cat); }
  updatePresentation(); relayout();
}
void PropertyGrid::applyVisibility() { updatePresentation(); }
void PropertyGrid::updatePresentation() {
  const bool filtering = !m_query.empty();
  auto rowMatches = [&](const Cat& cat, const Row& row) {
    return !filtering || lower(cat.name + " " + row.label + " " + row.tip).find(m_query) != std::string::npos;
  };
  for (auto& cat : m_cats) {
    cat.shown = !filtering || lower(cat.name).find(m_query) != std::string::npos ||
                std::any_of(cat.rows.begin(), cat.rows.end(), [&](const Row& row) { return rowMatches(cat,row); });
    cat.open = filtering || cat.expanded;
  }
  // Parent categories precede descendants. Bubble visibility up before applying fold state.
  if (filtering)
    for (size_t i = m_cats.size(); i-- > 0;)
      if (m_cats[i].shown && m_cats[i].parent >= 0) m_cats[size_t(m_cats[i].parent)].shown = true;
  for (auto& cat : m_cats) {
    if (cat.parent >= 0) {
      const auto& parent = m_cats[size_t(cat.parent)];
      cat.shown = cat.shown && parent.shown && parent.open;
    }
    for (auto& row : cat.rows) {
      const bool visible = cat.shown && cat.open && rowMatches(cat,row);
      row.editor->setVisible(visible);
      if (row.extra) row.extra->setVisible(visible);
    }
  }
}

Vec2 PropertyGrid::measure(Vec2 avail) {
  float w = avail.x, lw = labelW(w), h = 0;
  const bool stack = stacked(w);
  for (auto& c : m_cats) {
    if (!c.shown) continue;
    h += matte() ? 28.f : m_sectionCards ? 37.f : editor_surface::enabled() ? 31.f : 26.f;
    if (!c.open) continue;
    for (auto& r : c.rows) {
      if (!r.editor->visible()) continue;
      const bool rowStack = r.forceStack || stack || (m_sectionCards && wideInspectorField(r.editor.get(), w - lw - 16.f));
      Vec2 d = r.editor->measure({std::max(0.f, w - (rowStack ? 16.f : lw + 16.f)), 1e4f});
      const float fieldHeight=std::max(26.f,d.y+4.f);
      r.labelH=rowStack?kStackLabelH:0.f;
      if(r.extra) {
        const Vec2 extra=r.extra->measure({rowStack?w:lw,rowStack?kStackLabelH:fieldHeight});
        if(rowStack && r.forceStack) r.labelH=std::max(r.labelH,extra.y+4.f);
      }
      r.h=fieldHeight+r.labelH;
      h += r.h;
    }
  }
  return m_desired = constrain({w, h});
}

void PropertyGrid::arrange(Rect r) {
  m_rect = r;
  const bool stack = stacked(r.w);
  float lw = stack ? r.w : labelW(r.w), y = r.y;
  for (auto& c : m_cats) {
    c.header = {};
    for(auto& row:c.rows) row.rect = {};
    if (!c.shown) { c.header = {}; continue; }
    if (matte()) y += 2.f;
    else if (m_sectionCards) y += 7.f;
    else if (editor_surface::enabled()) y += 5.f;
    const float headerH = matte() ? 26.f : m_sectionCards ? 30.f : 26.f;
    const float inset = indent(c);
    c.header = {r.x + inset, y, std::max(0.f, r.w - inset), headerH};
    y += headerH;
    if (!c.open) continue;
    for (auto& row : c.rows) {
      if (!row.editor->visible()) { row.rect = {}; continue; }
      row.rect = {r.x + inset, y, std::max(0.f, r.w-inset), row.h};
      const bool rowStack = row.forceStack || stack || (m_sectionCards && wideInspectorField(row.editor.get(), r.w - lw - 16.f));
      const float labelW = rowStack ? r.w : lw;
      float ex = r.x + (rowStack ? (m_sectionCards ? 10.f : 6.f) + inset : lw + 6.f), ew = r.right() - ex - 10;
      const float labelH = rowStack ? row.labelH : row.h;
      const float fieldH = rowStack ? row.h - labelH : row.h;
      const float fieldY = rowStack ? y + labelH : y;
      Vec2 d = row.editor->desired();
      float eh = std::min(fieldH - 4, std::max(22.f, d.y));
      row.editor->arrange({ex, fieldY + std::floor((fieldH - eh) * 0.5f), std::max(10.f, ew), eh});
      if (row.extra) {
        // At the label column's right edge, against the divider before the value.
        const Vec2 xd = row.extra->desired();
        const float xw = std::min(xd.x, std::max(0.f, labelW - 30));
        const float xx = r.x + labelW - 4 - xw;
        const float xh = std::min(labelH - 4, std::max(18.f, xd.y));
        row.extra->arrange({xx, y + std::floor((labelH - xh) * 0.5f), xw, xh});
      }
      y += row.h;
    }
  }
}

void PropertyGrid::paint(Canvas& c) {
  const Theme& t = theme();
  const bool stack = stacked(m_rect.w);
  float lw = stack ? m_rect.w : labelW(m_rect.w);
  const bool cards = m_sectionCards || editor_surface::enabled();
  for (auto& cat : m_cats) {
    if (!cat.shown) continue;
    const bool expanded = cat.open;
    if (matte()) {
      const float d = indent(cat);
      const Rect h = cat.header;
      for (int level = 0; level < cat.depth && float(level)*14.f < d; ++level) {
        const float x = m_rect.x + float(level)*14.f;
        c.fillRect({x,h.y,12.f,h.h},t.panel.mix(t.header,.12f));
        c.fillRect({x,h.y,1.f,h.h},t.borderSoft);
        c.fillRect({x+12.f,h.y,1.f,h.h},t.border);
      }
      c.fillRect(h,t.header);
      c.hline(h.x,h.right(),h.y,t.borderSoft);
      c.hline(h.x,h.right(),h.bottom()-1.f,t.border);
      drawIcon(c,cat.open ? Icon::TriDown : Icon::TriRight,{h.x+3.f,h.center().y-7.f,14.f,14.f},t.textDim);
      const auto split=cat.name.rfind(" / ");
      const std::string label=split==std::string::npos?cat.name:cat.name.substr(split+3);
      c.textIn(*t.semibold,{h.x+22.f,h.y,std::max(0.f,h.w-28.f),h.h},label,t.textBright,HAlign::Left,true);
    } else if (cards) {
      Rect card = cat.header;
      if (expanded) for (const auto& row:cat.rows)
        if(row.editor->visible()) card.h=std::max(card.h,row.rect.bottom()-card.y);
      const bool nested = cat.name.find(" / ") != std::string::npos;
      const bool open = expanded && !cat.rows.empty();
      const bool hot = Application::exists() && m_hovered &&
                       cat.header.contains(Application::get().mousePos());
      const bool dark = t.panel.luminance() < 0.5f;
      const Color body = dark ? t.panel.mix(t.header, 0.36f) : t.panel.mix(t.card, 0.62f);
      const Color head = open ? t.header.mix(body, nested ? 0.32f : 0.08f)
                              : t.panel.mix(t.header, nested ? 0.32f : 0.52f);
      const Color top = open ? head.mix(dark ? t.textDim : t.card, nested ? 0.10f : 0.16f)
                             : head.mix(dark ? t.textDim : t.card, 0.035f);
      const Color bottom = head.mix(t.panel, open ? 0.50f : 0.34f);
      const Color edge = hot ? t.borderSoft.mix(t.borderStrong, 0.46f) : t.borderSoft;
      c.fillRoundRect({card.x, card.y + (open ? 2.f : 1.f), card.w, card.h},
                      6.f, t.border.mix(t.panel, 0.25f));
      c.fillRoundRect(card, 6.f, body);
      c.fillRoundRect(cat.header, 6.f, head);
      if (open)
        c.fillRect({cat.header.x, cat.header.bottom() - 6.f, cat.header.w, 6.f}, bottom);
      const Rect sheen = cat.header.deflated(Margin(3.f, 2.f, 3.f, 2.f));
      if (!sheen.empty()) c.gradientV(sheen, top, bottom);
      c.strokeRoundRect(card, 6.f, edge);
      if (open)
        c.hline(cat.header.x + 2.f, cat.header.right() - 2.f, cat.header.bottom() - 1.f,
                t.border.mix(body, 0.30f));
      const auto centerY = cat.header.center().y;
      drawIcon(c, inspectorSectionIcon(cat.name), {cat.header.x + 9.f, centerY - 8.f, 16.f, 16.f},
               t.textDim);
      if (cat.header.w >= 58.f) {
        drawIcon(c, expanded ? Icon::ChevronDown : Icon::ChevronRight,
                 {cat.header.right() - 23.f, centerY - 7.f, 14.f, 14.f}, t.textDim);
        c.textIn(*t.semibold, {cat.header.x + 33.f, cat.header.y,
                             std::max(0.f, cat.header.w - 61.f), cat.header.h},
                 cat.name, expanded ? t.textBright : t.text);
      }
    } else {
      c.fillRect(cat.header, t.header);
      c.fillRect({cat.header.x, cat.header.bottom() - 1, cat.header.w, 1}, t.border);
      drawIcon(c, expanded ? Icon::TriDown : Icon::TriRight, {cat.header.x + 6, cat.header.y + 6, 14, 14}, t.textDim);
      const Icon sectionIcon = inspectorSectionIcon(cat.name);
      const bool showIcon = sectionIcon != Icon::None && cat.header.w >= 80.f;
      if (showIcon)
        drawIcon(c, sectionIcon, {cat.header.x + 23.f, cat.header.center().y - 7.f, 14.f, 14.f}, t.textDim);
      const float inset = showIcon ? 43.f : 24.f;
      c.textIn(*t.semibold, {cat.header.x + inset, cat.header.y,
                           std::max(0.f, cat.header.w - inset - 6.f), cat.header.h}, cat.name, t.text);
    }
    if (!cat.open) continue;
    for (auto& r : cat.rows) {
      if (!r.editor->visible()) continue;
      if (matte()) {
        const float d=indent(cat);
        for (int level=0;level<cat.depth && float(level)*14.f<d;++level) {
          const float x=m_rect.x+float(level)*14.f;
          c.fillRect({x,r.rect.y,12.f,r.rect.h},t.panel.mix(t.header,.12f));
          c.fillRect({x,r.rect.y,1.f,r.rect.h},t.borderSoft);
          c.fillRect({x+12.f,r.rect.y,1.f,r.rect.h},t.border);
        }
        c.fillRect(r.rect,t.panel.mix(t.header,.08f));
        c.hline(r.rect.x,r.rect.right(),r.rect.bottom()-1.f,t.border);
      } else if (!cards || &r != &cat.rows.back()) {
        const float inset = cards ? 9.f : 0.f;
        c.fillRect({r.rect.x + inset, r.rect.bottom() - 1, std::max(0.f, r.rect.w - 2.f * inset), 1},
                   cards ? t.borderSoft : Color(255, 255, 255, 7));
      }
      const float extraW = r.extra && r.extra->visible() ? r.extra->rect().w + 8 : 0.f;
      const bool rowStack = r.forceStack || stack || (m_sectionCards && wideInspectorField(r.editor.get(), m_rect.w - lw - 16.f));
      const float labelInset = matte() ? 16.f : m_sectionCards ? 12.f : 24.f;
      const float labelWidth = rowStack ? r.rect.w : lw - (r.rect.x-m_rect.x);
      c.textIn(*t.ui, {r.rect.x + labelInset, r.rect.y, std::max(10.f, labelWidth - labelInset - 6.f - extraW), rowStack ? r.labelH : r.rect.h}, r.label, t.textDim, HAlign::Left, true);
      // The split between the property name and editor remains visible at rest in the
      // editor's matte grid. It is a single crisp pixel, not an extra panel border.
      // Full-width/stacked rows have no vertical split to draw or grab.
      if (!rowStack && m_rect.x + lw >= r.rect.x && (editor_surface::enabled() || !m_sectionCards || m_dragDiv))
        c.fillRect({m_rect.x + lw, r.rect.y, 1.f, r.rect.h},
                   editor_surface::enabled() ? (m_dragDiv ? t.borderStrong : t.borderSoft)
                                             : cards ? inspector_surface::selectedEdge(t) : Color(255, 255, 255, m_dragDiv ? 40 : 10));
    }
  }
  paintChildren(c);
}

bool PropertyGrid::dividerAt(Vec2 point) const {
  if (stacked(m_rect.w) || std::fabs(point.x - (m_rect.x + labelW(m_rect.w))) >= 4.f) return false;
  for (const auto& cat : m_cats) if (cat.shown && cat.open)
    for (const auto& row : cat.rows) if (row.editor->visible() && row.rect.contains(point))
      return !row.forceStack && !(m_sectionCards && wideInspectorField(row.editor.get(), m_rect.w - labelW(m_rect.w) - 16.f));
  return false;
}

Cursor PropertyGrid::cursor() const {
  if (m_dragDiv || dividerAt(Application::get().mousePos())) return Cursor::SizeWE;
  return Cursor::Arrow;
}

const std::string& PropertyGrid::tooltipAt(Vec2 p) const {
  static const std::string none;
  float lw = labelW(m_rect.w);
  for (auto& c : m_cats)
    if (c.shown && c.open)
      for (auto& r : c.rows)
        if (r.editor->visible() && r.rect.contains(p)) {
          const bool rowStack = r.forceStack || stacked(m_rect.w) ||
              (m_sectionCards && wideInspectorField(r.editor.get(), m_rect.w - lw - 16.f));
          if (rowStack ? p.y < r.rect.y + r.labelH : p.x < m_rect.x + lw) return r.tip;
        }
  return none;
}

bool PropertyGrid::onMouseDown(const MouseEvent& e) {
  if (e.button != MouseButton::Left) return false;
  for (auto& c : m_cats) {
    if (c.shown && c.header.contains(e.pos)) {
      if (!m_query.empty()) return true;
      c.expanded = !c.expanded;
      remember(c);
      applyVisibility();
      relayout();
      return true;
    }
  }
  if (dividerAt(e.pos)) { m_dragDiv = true; return true; }
  return false;
}

bool PropertyGrid::onMouseMove(const MouseEvent& e) {
  if (!m_dragDiv || stacked(m_rect.w)) return false;
  m_ratio = std::clamp((e.pos.x - m_rect.x) / std::max(1.f, m_rect.w), 0.2f, 0.7f);
  relayout();
  return true;
}

// ------------------------------------------------------------------ Colour picker
namespace {

std::string hexOf(Color c) {
  char b[16];
  snprintf(b, sizeof b, "#%02X%02X%02X", c.r, c.g, c.b);
  return b;
}

} // namespace

void ColorField::paint(Canvas& c) {
  const Theme& t = theme();
  bool en = enabled();
  c.fillRoundRect(m_rect, 3, t.control);
  c.strokeRoundRect(m_rect, 3, m_open ? t.highlight : (m_hovered && en ? t.borderStrong : t.borderSoft));
  Rect sw{m_rect.x + 4, m_rect.y + 4, std::max(18.f, m_rect.h - 8) + 14, m_rect.h - 8};
  c.fillRoundRect(sw, 2, m_color);
  c.strokeRoundRect(sw, 2, Color(0, 0, 0, 110));
  c.textIn(*t.mono, {sw.right() + 8, m_rect.y, m_rect.right() - sw.right() - 12, m_rect.h}, hexOf(m_color), en ? t.text : t.textDisabled);
}

bool ColorField::onMouseDown(const MouseEvent& e) {
  if (e.button != MouseButton::Left || !enabled()) return false;
  if (m_open) return true;
  const std::weak_ptr<Widget> weak = weak_from_this();
  Color initial = m_color;
  if (m_rgbOnly) initial.a = 255;
  m_open = true;
  invalidate();
  showColorPickerWindow(
    initial,
    [weak, initial](Color col) {
      if (auto owner = weak.lock()) {
        auto& field = static_cast<ColorField&>(*owner);
        field.m_open = false;
        if (field.onColorPreview) field.onColorPreview(std::nullopt);
        field.setColor(col, true);
        if ((!field.m_rgbOnly || col != initial) && field.onCommit) field.onCommit();
      }
    },
    [weak] {
      if (auto owner = weak.lock()) {
        auto& field = static_cast<ColorField&>(*owner);
        field.m_open = false;
        if (field.onColorPreview) field.onColorPreview(std::nullopt);
        field.invalidate();
      }
    },
    [weak, initial](Color col) {
      if (auto owner = weak.lock()) {
        auto& field = static_cast<ColorField&>(*owner);
        field.setColor(col, true);
        if (field.onColorPreview) {
          field.onColorPreview(col == initial ? std::nullopt : std::make_optional(col));
        }
      }
    },
    m_rgbOnly ? ColorPickerChannels::RgbOnly : ColorPickerChannels::All);
  return true;
}

// ------------------------------------------------------------------ Dialog
namespace {

/// A dialog's title bar: dragging it moves the dialog (its buttons, like the close X, still take
/// their own clicks).
class DialogTitleDrag : public Border {
public:
  std::weak_ptr<Widget> dialog;
  bool onMouseDown(const MouseEvent& e) override {
    const auto d = dialog.lock();
    if (e.button != MouseButton::Left || !d) return false;
    m_grab = e.pos - Vec2(d->rect().x, d->rect().y);
    m_drag = true;
    return true;
  }
  bool onMouseMove(const MouseEvent& e) override {
    if (!m_drag) return false;
    if (const auto d = dialog.lock()) Application::get().movePopup(d.get(), e.pos - m_grab);
    return true;
  }
  bool onMouseUp(const MouseEvent&) override {
    const bool was = m_drag;
    m_drag = false;
    return was;
  }
  Cursor cursor() const override { return Cursor::SizeAll; }
  // The whole bar takes the press (a Border without a background would let it fall through).
  bool hitSelf() const override { return true; }
private:
  Vec2 m_grab;
  bool m_drag = false;
};

/// A dialog's body: a ScrollView that asks for its content's height (up to maxH). A plain
/// ScrollView measures as 0 high, which left every dialog body empty, only the buttons showing.
class DialogBodyScroll : public ScrollView {
public:
  float maxH = 0;
  Vec2 measure(Vec2 avail) override {
    const Vec2 c = content() ? content()->measure({avail.x, 1e6f}) : Vec2{};
    return m_desired = constrain({c.x, std::min(c.y, maxH)});
  }
};

} // namespace

void showDialog(const std::string& title, Ref<Widget> content, std::vector<DialogButton> buttons, float width) {
  const Theme& t = theme();
  const bool compact = Application::exists() && Application::get().platform().singleSurface();
  const Vec2 ws = Application::exists() ? Application::get().windowSize() : Vec2{1280.f, 720.f};
  const float effectiveW = ws.x > 0.f ? std::min(width, std::max(240.f, ws.x - 16.f)) : width;
  const float barH = compact ? 30.f : 36.f;
  const float footPadY = compact ? 7.f : 9.f;
  const float footH = t.controlH + footPadY * 2.f + 2.f;
  const float maxDialogH = ws.y > 0.f ? std::max(140.f, ws.y - 16.f) : 640.f;
  const float maxBodyH = std::max(64.f, maxDialogH - barH - footH);

  auto root = make<ResizablePopupFrame>();
  root->resizable = true;
  root->minSize = {std::min(effectiveW, 240.f), 140.f};
  root->setBackground(ThemeColor(&Theme::panel));
  root->setBorder(ThemeColor(&Theme::borderStrong));
  root->setRadius(6);
  root->setFixedWidth(effectiveW);
  root->setMaxSize(effectiveW, maxDialogH);
  std::weak_ptr<Widget> wr = root;
  auto close = [wr] { if (auto r = wr.lock()) Application::get().closePopup(r.get()); };

  auto col = vbox();
  auto bar = make<DialogTitleDrag>();
  bar->dialog = root;
  bar->setBackground(ThemeColor(&Theme::header));
  bar->setBorder(ThemeColor(&Theme::borderSoft), Margin(0, 0, 0, 1));
  bar->setPadding(Margin(compact ? 12.f : 16.f, 0, 10.f, 0));
  bar->setFixedHeight(barH);
  auto row = hbox();
  auto lbl = make<Label>(title, FontRole::Semibold);
  row->add(lbl, {.fill = 1, .v = VAlign::Center});
  auto x = make<Button>("", Icon::Close, ButtonStyle::Toolbar);
  x->onClick = close;
  row->add(x, {.v = VAlign::Center});
  bar->setChild(row);
  col->add(bar);

  auto body = make<Border>();
  body->setPadding(compact ? Margin(12.f, 10.f) : Margin(16.f, 14.f));
  body->setChild(std::move(content));
  auto scroll = make<DialogBodyScroll>();
  scroll->maxH = maxBodyH;
  scroll->setContent(body);
  col->add(scroll, {.fill = 1.f});

  auto foot = make<Border>();
  foot->setBorder(&Theme::borderSoft, Margin(0, 1, 0, 0));
  foot->setPadding(Margin(compact ? 12.f : 14.f, footPadY, compact ? 14.f : 16.f, footPadY + 2.f));
  auto frow = hbox(8);
  frow->add(make<Spacer>(), {.fill = 1});
  for (auto& b : buttons) {
    auto btn = make<Button>(b.label, Icon::None, b.primary ? ButtonStyle::Primary : ButtonStyle::Default);
    auto act = b.action;
    // The action runs first, while the dialog is still open: it reads what was typed into the
    // dialog's fields (closing first dropped them, so OK did nothing and only Enter worked). The
    // dialog is held alive to the end, since closing it frees this very button.
    btn->onClick = [wr, act] {
      const Ref<Widget> keep = wr.lock();
      if (act) act();
      if (keep) Application::get().closePopup(keep.get());
    };
    btn->setMinSize(compact ? 64.f : 76.f, 0);
    frow->add(btn);
  }
  foot->setChild(frow);
  col->add(foot);
  root->setChild(col);

  PopupOptions o;
  o.placement = PopupPlacement::Center;
  o.modal = true;
  o.dismissOnOutside = false;
  Application::get().showPopup(root, o);
}

} // namespace prism
