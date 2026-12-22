// Copyright (c) 2026 Westward Studio. All Rights Reserved.
// PRISM - Profiler implementation.
#include "prism/Profiler.h"
#include "prism/EditorSurface.h"
#include "prism/Theme.h"
#include "prism/Canvas.h"
#include "prism/Icons.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace prism {

namespace {
constexpr float kBarH = 30, kCardsH = 50, kGraphH = 92, kTrackLabelW = 78, kRow = 17;
std::string fmt(const char* f, double a, double b = 0) { char s[64]; snprintf(s, sizeof s, f, a, b); return s; }
}

Profiler::Profiler() { m_frames.reserve(kHistory); }

void Profiler::pushFrame(ProfileFrame f, bool repaint) {
  if (m_paused) return;
  if (m_frames.size() >= kHistory) {
    m_frames.erase(m_frames.begin());
    if (m_selected > 0) m_selected--;
    else if (m_selected == 0) m_selected = -1;
  }
  m_frames.push_back(std::move(f));
  if (repaint) invalidate();
}
void Profiler::clear() { m_frames.clear(); m_selected = -1; invalidate(); }
void Profiler::setPaused(bool p) { m_paused = p; invalidate(); }
void Profiler::selectFrame(int i) {
  m_selected = (i < 0 || i >= int(m_frames.size())) ? -1 : i;
  invalidate();
}
const ProfileFrame* Profiler::shownFrame() const {
  if (m_frames.empty()) return nullptr;
  return m_selected >= 0 ? &m_frames[m_selected] : &m_frames.back();
}

Vec2 Profiler::measure(Vec2 avail) { return m_desired = constrain(Vec2(avail.x, avail.y)); }

Profiler::Layout Profiler::layout() const {
  Layout l{};
  const Rect r = m_rect;
  const bool narrow = r.w < 380.0f;
  const bool compact = r.h < 430.0f || narrow;
  const float chipH = std::max(22.0f, theme().density == Density::Touch ? theme().minTarget : 22.0f);
  const float stride = chipH + 8.0f;
  l.bar = {r.x, r.y, r.w, narrow ? 2.0f * stride : std::max(kBarH, stride)};
  const float safeWidth = std::max(0.0f, r.w - 16.0f);
  const float firstWidth = narrow ? std::min(100.0f, std::max(0.0f, (safeWidth - 6.0f) * 0.64f)) : 100.0f;
  l.record = {r.x + 8, r.y + 4, firstWidth, chipH};
  l.clear = {l.record.right() + 6, r.y + 4,
             std::clamp(r.right() - 8.0f - l.record.right() - 6.0f, 0.0f, 56.0f), chipH};
  const float budgetY = r.y + 4 + (narrow ? stride : 0.0f);
  const float chipW = std::clamp((safeWidth - 6.0f) / 2.0f, 0.0f, 56.0f);
  l.fps30 = {r.right() - 8.0f - chipW, budgetY, chipW, chipH};
  l.fps60 = {l.fps30.x - 6.0f - chipW, budgetY, chipW, chipH};
  if (!narrow || safeWidth >= 188.0f) {
    l.budgetLabel = {l.fps60.x - 68.0f, budgetY, 62.0f, chipH};
  }

  const int cols = std::clamp(static_cast<int>(safeWidth / (narrow ? 83.0f : 88.0f)), 1, 5);
  const int rows = (5 + cols - 1) / cols;
  const float remainder = std::max(0.0f, r.bottom() - l.bar.bottom());
  const float cardH = narrow ? 22.0f : compact ? 36.0f : kCardsH;
  // Keep a usable chart when the divider is dragged to a very short height.
  const bool showCards = safeWidth >= 64.0f && remainder >= cardH * float(rows) + 30.0f;
  const float cardsH = showCards ? cardH * float(rows) : 0.0f;
  if (showCards) {
    const float cw = safeWidth / float(cols);
    for (int i = 0; i < 5; ++i) {
      l.cards[size_t(i)] = {r.x + 8.0f + float(i % cols) * cw,
                           l.bar.bottom() + float(i / cols) * cardH + 2.0f, cw - 4.0f, cardH - 4.0f};
    }
  }
  l.graph = {r.x, l.bar.bottom() + cardsH, r.w, std::min(remainder - cardsH, compact ? 56.0f : kGraphH)};
  const float rest = std::max(0.0f, r.bottom() - l.graph.bottom());
  const float tbl = compact ? 0.0f : std::min(rest * 0.38f, 7 * kRow + 22);
  l.timeline = {r.x, l.graph.bottom(), r.w, rest - tbl};
  l.table = {r.x, l.timeline.bottom(), r.w, tbl};
  return l;
}

Profiler::Control Profiler::controlAt(const Layout& l, Vec2 p) {
  if (l.record.w > 0.0f && l.record.contains(p)) return Control::Record;
  if (l.clear.w > 0.0f && l.clear.contains(p)) return Control::Clear;
  if (l.fps60.w > 0.0f && l.fps60.contains(p)) return Control::Budget60;
  if (l.fps30.w > 0.0f && l.fps30.contains(p)) return Control::Budget30;
  return Control::None;
}

Rect Profiler::graphPlot(const Layout& l) {
  return {l.graph.x + 7, l.graph.y + 7, std::max(0.0f, l.graph.w - 14), std::max(0.0f, l.graph.h - 14)};
}
Rect Profiler::timelinePlot(Rect r) {
  const float labelWidth = std::min(kTrackLabelW, r.w * 0.39f);
  return {r.x + labelWidth, r.y + 18, std::max(0.0f, r.w - labelWidth - 6), std::max(0.0f, r.h - 20)};
}

Color Profiler::scopeColor(const std::string& n) {
  uint32_t h = 2166136261u;
  for (unsigned char ch : n) h = (h ^ ch) * 16777619u;
  static const Color pal[] = {Color(70, 132, 224), Color(52, 168, 150), Color(198, 120, 58), Color(150, 98, 206),
                              Color(196, 80, 110), Color(98, 158, 70), Color(60, 150, 196), Color(190, 160, 56)};
  return pal[h % 8];
}

int Profiler::frameAt(Vec2 p) const {
  Layout l = layout();
  const Rect plot = graphPlot(l);
  if (m_frames.empty() || plot.w <= 0.0f || plot.h <= 0.0f || !l.graph.contains(p)) return -1;
  const float bw = plot.w / float(kHistory);
  const float first = plot.right() - bw * float(m_frames.size());
  int idx = int((std::clamp(p.x, first, plot.right()) - first) / bw);
  return std::clamp(idx, 0, int(m_frames.size()) - 1);
}

void Profiler::paint(Canvas& c) {
  const Theme& t = theme();
  Layout l = layout();
  editor_surface::panel(c, m_rect, t);
  c.pushClip(m_rect);

  // ---- toolbar
  editor_surface::band(c, l.bar, t, t.header);
  c.hline(l.bar.x, l.bar.right(), std::min(l.bar.bottom(), m_rect.bottom()) - 1, t.border);
  auto chip = [&](Rect r, const char* label, bool on, bool hot, Color tint) {
    if (r.w < 10.0f) return;
    Vec2 q[4] = {Vec2(r.x + 5, r.y), Vec2(r.right(), r.y), Vec2(r.right() - 5, r.bottom()), Vec2(r.x, r.bottom())};
    c.fillPolygon(std::span<const Vec2>(q, 4), on ? tint.alpha(0.28f) : (hot ? t.controlHover : t.control), false);
    if (on) c.fillRect({r.x + 3, r.bottom() - 2, r.w - 8, 2}, tint);
    c.textIn(*t.semibold, r, label, on ? t.textBright : t.text, HAlign::Center);
  };
  const Rect rr = l.record;
  const bool showDot = !m_paused && rr.w >= 85.0f;
  chip(rr, showDot ? "" : (m_paused ? "Paused" : (rr.w >= 85.0f ? "Recording" : "Live")),
       true, m_hot == Control::Record, m_paused ? t.warning : Color(210, 70, 70));
  if (showDot) {
    c.fillCircle(Vec2(rr.x + 14, rr.center().y), 3.2f, Color(240, 90, 90));
    c.textIn(*t.semibold, Rect{rr.x + 22, rr.y, rr.w - 24, rr.h}, "Recording", t.textBright, HAlign::Center);
  }
  chip(l.clear, "Clear", false, m_hot == Control::Clear, t.highlight);
  if (l.budgetLabel.w > 0.0f) c.textIn(*t.ui, l.budgetLabel, "Budget", t.textDim, HAlign::Right);
  chip(l.fps60, "60 fps", std::fabs(m_targetMs - 16.667f) < 0.1f, m_hot == Control::Budget60, t.highlight);
  chip(l.fps30, "30 fps", std::fabs(m_targetMs - 33.333f) < 0.1f, m_hot == Control::Budget30, t.highlight);

  const ProfileFrame* f = shownFrame();
  if (!f) {
    c.textIn(*t.ui, Rect{m_rect.x, l.bar.bottom(), m_rect.w, std::max(0.0f, m_rect.bottom() - l.bar.bottom())},
             "No frames captured yet", t.textDim, HAlign::Center);
    c.popClip();
    return;
  }

  // ---- stat cards
  float cpu = f->cpuMs;
  float avg = 0; int n = std::min<int>(30, int(m_frames.size()));
  for (int i = 0; i < n; i++) avg += m_frames[m_frames.size() - 1 - i].cpuMs;
  avg /= float(std::max(1, n));
  struct Card { const char* k; std::string v; Color col; };
  Color okc = cpu <= m_targetMs ? t.success : (cpu <= m_targetMs * 1.5f ? t.warning : t.error);
  Card cards[5] = {
    {f->hasFrameRate ? "FPS (avg 30)" : "Avg CPU (30)",
     f->hasFrameRate ? fmt("%.0f", 1000.0 / std::max(0.01f, avg)) : fmt("%.2f ms", avg), t.textBright},
    {f->cpuMsIsFrameInterval ? "Frame interval" : "CPU frame", fmt("%.2f ms", cpu), okc},
    {"GPU frame", f->gpuMs < 0.0f ? "—" : fmt("%.2f ms", f->gpuMs),
     f->gpuMs < 0.0f ? t.textDim : (f->gpuMs <= m_targetMs ? t.success : t.warning)},
    {"Draw calls", f->drawCalls < 0 ? "—" : fmt("%.0f", f->drawCalls), f->drawCalls < 0 ? t.textDim : t.textBright},
    {"Triangles", f->triangles < 0 ? "—" :
     (f->triangles >= 1000000 ? fmt("%.2f M", f->triangles / 1e6) : fmt("%.1f K", f->triangles / 1e3)),
     f->triangles < 0 ? t.textDim : t.textBright}};
  constexpr const char* shortKeys[5] = {"Avg", "CPU", "GPU", "Draws", "Tris"};
  for (size_t i = 0; i < l.cards.size(); ++i) {
    const Rect r = l.cards[i];
    if (r.w <= 0.0f || r.h <= 0.0f) continue;
    editor_surface::recess(c, r, t, 4.f);
    c.fillRect({r.x, r.y + 3, 3, r.h - 6}, cards[i].col);
    if (r.h > 40.0f) {
      c.textIn(*t.ui, {r.x + 10, r.y + 3, r.w - 14, 14}, cards[i].k, t.textDim);
      c.textIn(*t.semibold, {r.x + 10, r.y + 17, r.w - 14, r.h - 19}, cards[i].v, cards[i].col);
    } else {
      const char* key = cards[i].k;
      if (r.w < 150.0f) {
        key = i == 0 && f->hasFrameRate ? "FPS" :
              i == 1 && f->cpuMsIsFrameInterval ? "Frame" : shortKeys[i];
      }
      const float keyW = std::min(std::ceil(t.small->width(key)) + 4.0f, r.w * 0.46f);
      c.textIn(*t.small, {r.x + 6, r.y, keyW, r.h}, key, t.textDim);
      c.textIn(*t.small, {r.x + 6 + keyW, r.y, std::max(0.0f, r.w - keyW - 10), r.h},
               cards[i].v, cards[i].col, HAlign::Right);
    }
  }

  // ---- frame history graph
  const Rect plot = graphPlot(l);
  if (plot.w <= 0.0f || plot.h <= 0.0f) { c.popClip(); return; }
  const Rect g = l.graph.inflated(-1.0f);
  editor_surface::recess(c, g, t);
  float top = std::max(m_targetMs * 2.0f, 8.0f);
  for (auto& fr : m_frames) top = std::max(top, fr.cpuMs * 1.1f);
  auto yOf = [&](float ms) { return plot.bottom() - plot.h * std::min(1.0f, ms / top); };
  float bw = plot.w / float(kHistory);
  float x0 = plot.right() - bw * float(m_frames.size());
  for (size_t i = 0; i < m_frames.size(); i++) {
    const ProfileFrame& fr = m_frames[i];
    Color bc = fr.cpuMs <= m_targetMs ? t.success : (fr.cpuMs <= m_targetMs * 1.5f ? t.warning : t.error);
    float y = yOf(fr.cpuMs);
    bool sel = int(i) == (m_selected >= 0 ? m_selected : int(m_frames.size()) - 1);
    c.fillRect({x0 + bw * float(i), y, std::max(1.0f, bw - 0.6f), plot.bottom() - y}, bc.alpha(sel ? 1.0f : 0.62f));
    if (fr.gpuMs >= 0.0f) {
      float gy = yOf(fr.gpuMs);
      c.fillRect({x0 + bw * float(i), gy, std::max(1.0f, bw - 0.6f), 1.5f}, t.info);
    }
    if (sel) c.strokeRect({x0 + bw * float(i) - 1, plot.y, std::max(3.0f, bw + 1.4f), plot.h}, t.textBright);
  }
  float ty = yOf(m_targetMs);
  for (float x = plot.x; x < plot.right(); x += 8) c.hline(x, std::min(plot.right(), x + 4), ty, t.warning);
  c.textIn(*t.ui, Rect{plot.x + 4, ty - 14, 120, 12}, fmt("budget %.1f ms", m_targetMs), t.warning);
  if (plot.w >= 305.0f) {
    const char* legend = f->cpuMsIsFrameInterval
        ? (f->gpuMs < 0.0f ? "Frame interval    GPU unavailable" : "Frame interval    GPU ticks")
        : (f->gpuMs < 0.0f ? "CPU bars    GPU unavailable" : "CPU bars    GPU ticks");
    c.textIn(*t.ui, Rect{plot.right() - 195, plot.y, 191, 12}, legend, t.textDim, HAlign::Right);
  }
  c.hline(g.x, g.right(), g.bottom(), t.border);

  if (l.timeline.h > 20.0f) paintTimeline(c, l.timeline, *f);
  if (l.table.h > 40) paintTable(c, l.table, *f);
  c.popClip();
}

void Profiler::paintTimeline(Canvas& c, Rect r, const ProfileFrame& f) {
  const Theme& t = theme();
  c.fillRect(r, t.window);
  c.pushClip(r);
  float total = std::max(f.cpuMs, std::max(0.0f, f.gpuMs));
  for (auto& s : f.scopes) total = std::max(total, s.startMs + s.durMs);
  total = std::max(total, 1.0f);
  const Rect area = timelinePlot(r);
  const float laneLabelW = std::max(0.0f, area.x - r.x - 12.0f);
  float span = total / m_zoom;
  float t0 = std::clamp(m_pan, 0.0f, total - span);
  auto xOf = [&](float ms) { return area.x + (ms - t0) / span * area.w; };

  // ruler
  editor_surface::band(c, {r.x, r.y, r.w, 17}, t, t.header);
  const float ticks = std::clamp(std::floor(area.w / 50.0f), 1.0f, 12.0f);
  float step = 1.0f;
  while (span / step > ticks) step *= (step < 2 ? 2.0f : (step < 5 ? 2.5f : 2.0f));
  for (float ms = std::ceil(t0 / step) * step; ms <= t0 + span; ms += step) {
    float x = xOf(ms);
    c.vline(x, r.y + 12, r.bottom(), t.borderSoft);
    c.textIn(*t.ui, Rect{x + 3, r.y, std::clamp(area.right() - x - 1.0f, 0.0f, 48.0f), 14}, fmt("%.1f", ms), t.textDim);
  }
  // budget line
  if (m_targetMs >= t0 && m_targetMs <= t0 + span) {
    float x = xOf(m_targetMs);
    for (float y = r.y + 17; y < r.bottom(); y += 6) c.vline(x, y, std::min(r.bottom(), y + 3), t.warning);
  }
  const char* names[3] = {"CPU Main", "Render", f.gpuMs < 0.0f ? "GPU (unavailable)" : "GPU"};
  int maxDepth[3] = {0, 0, 0};
  for (auto& s : f.scopes) maxDepth[std::clamp(s.track, 0, 2)] = std::max(maxDepth[std::clamp(s.track, 0, 2)], s.depth);
  float y = area.y;
  m_hoverScope.clear();
  for (int tr = 0; tr < 3; tr++) {
    float h = float(maxDepth[tr] + 1) * kRow + 6;
    Rect lane{r.x, y, r.w, h};
    if (tr % 2 == 0) c.fillRect(lane, Color(255, 255, 255, 5));
    c.fillRect({r.x, y, 3, h}, tr == 2 ? t.info : t.accent);
    c.textIn(*t.semibold, Rect{r.x + 9, y, laneLabelW, h}, names[tr], t.textDim);
    for (auto& s : f.scopes) {
      if (std::clamp(s.track, 0, 2) != tr) continue;
      float x1 = xOf(s.startMs), x2 = xOf(s.startMs + s.durMs);
      if (x2 < area.x || x1 > area.right()) continue;
      Rect b{std::max(x1, area.x), y + 3 + float(s.depth) * kRow, std::max(1.5f, std::min(x2, area.right()) - std::max(x1, area.x)), kRow - 2};
      bool hot = b.contains(m_mouse);
      if (hot) m_hoverScope = s.name;
      Color col = scopeColor(s.name);
      c.gradientV(b, hot ? col.lighten(0.25f) : col, hot ? col : col.darken(0.22f));
      c.strokeRect(b, col.darken(0.45f));
      if (b.w > 34) {
        c.pushClip(b);
        c.textIn(*t.ui, Rect{b.x + 4, b.y, b.w - 6, b.h}, s.name + "  " + fmt("%.2f", s.durMs), Color(255, 255, 255, 235));
        c.popClip();
      }
    }
    y += h;
  }
  c.popClip();
  c.hline(r.x, r.right(), r.bottom() - 1, t.border);
}

void Profiler::paintTable(Canvas& c, Rect r, const ProfileFrame& f) {
  const Theme& t = theme();
  c.fillRect(r, t.panel);
  c.pushClip(r);
  struct Row { std::string name; float total = 0, self = 0; int calls = 0; };
  std::map<std::string, Row> m;
  for (auto& s : f.scopes) {
    Row& row = m[s.name]; row.name = s.name; row.total += s.durMs; row.calls++;
    float childSum = 0;
    for (auto& k : f.scopes) if (k.track == s.track && k.depth == s.depth + 1 && k.startMs >= s.startMs && k.startMs + k.durMs <= s.startMs + s.durMs + 1e-4f) childSum += k.durMs;
    row.self += std::max(0.0f, s.durMs - childSum);
  }
  std::vector<Row> rows; for (auto& kv : m) rows.push_back(kv.second);
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.self > b.self; });
  float total = std::max(0.01f, f.cpuMs + std::max(0.0f, f.gpuMs));
  editor_surface::band(c, {r.x, r.y, r.w, 20}, t, t.header);
  float cx[5] = {r.x + 10, r.x + r.w * 0.46f, r.x + r.w * 0.58f, r.x + r.w * 0.70f, r.x + r.w * 0.80f};
  const char* hd[5] = {"Scope (hot first)", "Self ms", "Total ms", "Calls", "Share"};
  for (int i = 0; i < 5; i++) c.textIn(*t.semibold, Rect{cx[i], r.y, 120, 20}, hd[i], t.textDim);
  float y = r.y + 21;
  for (size_t i = 0; i < rows.size() && y + kRow <= r.bottom(); i++, y += kRow) {
    const Row& w = rows[i];
    if (i % 2) c.fillRect({r.x, y, r.w, kRow}, Color(255, 255, 255, 6));
    c.fillRect({r.x + 4, y + 5, 7, 7}, scopeColor(w.name));
    c.textIn(*t.ui, Rect{cx[0] + 8, y, cx[1] - cx[0] - 12, kRow}, w.name, w.name == m_hoverScope ? t.textBright : t.text);
    c.textIn(*t.ui, Rect{cx[1], y, 70, kRow}, fmt("%.2f", w.self), t.text);
    c.textIn(*t.ui, Rect{cx[2], y, 70, kRow}, fmt("%.2f", w.total), t.textDim);
    c.textIn(*t.ui, Rect{cx[3], y, 50, kRow}, fmt("%.0f", w.calls), t.textDim);
    float share = std::min(1.0f, w.self / total);
    Rect bar{cx[4], y + 5, r.right() - cx[4] - 12, 7};
    c.fillRect(bar, t.field);
    c.fillRect({bar.x, bar.y, bar.w * std::min(1.0f, share * 3.0f), bar.h}, scopeColor(w.name));
  }
  c.popClip();
}

bool Profiler::onMouseDown(const MouseEvent& e) {
  m_mouse = e.pos;
  if (!m_rect.contains(e.pos)) return false;
  const Layout l = layout();
  if (e.button == MouseButton::Left) {
    switch (controlAt(l, e.pos)) {
      case Control::Record: setPaused(!m_paused); return true;
      case Control::Clear: clear(); return true;
      case Control::Budget60: setTargetMs(16.667f); return true;
      case Control::Budget30: setTargetMs(33.333f); return true;
      case Control::None: break;
    }
    int fi = frameAt(e.pos);
    if (fi >= 0) { m_scrub = true; if (e.clicks >= 2) selectFrame(-1); else { selectFrame(fi); m_paused = true; } return true; }
  }
  if (l.timeline.h > 20.0f && l.timeline.contains(e.pos) && (e.button == MouseButton::Middle || e.button == MouseButton::Left)) {
    m_panning = true; m_panGrabX = e.pos.x; m_panStart = m_pan; return true;
  }
  return false;
}
bool Profiler::onMouseMove(const MouseEvent& e) {
  m_mouse = e.pos;
  const Layout l = layout();
  const Control h = controlAt(l, e.pos);
  if (h != m_hot) m_hot = h;
  if (m_scrub) { int fi = frameAt(e.pos); if (fi >= 0) selectFrame(fi); }
  if (m_panning) {
    const ProfileFrame* f = shownFrame();
    if (f) {
      float total = std::max({f->cpuMs, f->gpuMs, 1.0f});
      for (auto& s : f->scopes) total = std::max(total, s.startMs + s.durMs);
      float msPerPx = (total / m_zoom) / std::max(1.0f, timelinePlot(l.timeline).w);
      m_pan = std::clamp(m_panStart - (e.pos.x - m_panGrabX) * msPerPx, 0.0f, total - total / m_zoom);
    }
  }
  invalidate();
  return m_scrub || m_panning;
}
bool Profiler::onMouseUp(const MouseEvent&) { m_scrub = m_panning = false; return false; }
bool Profiler::onMouseWheel(const MouseEvent& e) {
  const Layout l = layout();
  if (l.timeline.h <= 20.0f || !l.timeline.contains(e.pos)) return false;
  float old = m_zoom;
  m_zoom = std::clamp(m_zoom * (e.wheel.y > 0 ? 1.25f : 0.8f), 1.0f, 24.0f);
  if (m_zoom == 1.0f) m_pan = 0;
  else if (old != m_zoom) {
    const ProfileFrame* f = shownFrame();
    float total = f ? std::max({f->cpuMs, f->gpuMs, 1.0f}) : 1.0f;
    const Rect plot = timelinePlot(l.timeline);
    float fx = std::clamp((e.pos.x - plot.x) / std::max(1.0f, plot.w), 0.0f, 1.0f);
    float anchor = m_pan + fx * total / old;
    m_pan = std::clamp(anchor - fx * total / m_zoom, 0.0f, total - total / m_zoom);
  }
  invalidate();
  return true;
}
void Profiler::onMouseLeave() { m_hot = Control::None; m_hoverScope.clear(); m_mouse = {-1, -1}; invalidate(); }

const std::string& Profiler::tooltipAt(Vec2 p) const {
  m_tip.clear();
  int fi = frameAt(p);
  if (fi >= 0) {
    const ProfileFrame& f = m_frames[fi];
    m_tip = "Frame " + std::to_string(fi) + "  CPU " + fmt("%.2f ms", f.cpuMs) +
            "  GPU " + (f.gpuMs < 0.0f ? std::string("unavailable") : fmt("%.2f ms", f.gpuMs)) +
            "  (click to inspect, double-click to follow live)";
  }
  return m_tip;
}

} // namespace prism
