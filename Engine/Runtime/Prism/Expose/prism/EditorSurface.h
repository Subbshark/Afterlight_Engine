// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "Canvas.h"
#include "Theme.h"

namespace prism::editor_surface {

// The editor host opts in at startup. Standalone Prism clients keep their own appearance.
void setEnabled(bool enabled);
[[nodiscard]] bool enabled();

inline Color backdrop(const Theme& t) { return t.gloss <= 0.f ? t.panel : t.panel.mix(t.window, 0.46f); }

inline void band(Canvas& c, Rect r, const Theme& t, Color base) {
  if (r.empty()) return;
  if (!enabled()) { c.fillRect(r, base); return; }
  if (t.gloss <= 0.f) {
    c.fillRect(r, base);
    if (r.h >= 4.f) c.fillRect({r.x, r.bottom() - 1.f, r.w, 1.f}, t.border);
    return;
  }
  const Color top = base.mix(t.textDim, 0.085f);
  const Color bottom = base.mix(t.window, 0.38f);
  c.gradientV(r, top, bottom);
  if (r.h >= 4.f)
    c.fillRect({r.x, r.bottom() - 1.f, r.w, 1.f}, t.border.mix(bottom, 0.40f));
}

inline void panel(Canvas& c, Rect r, const Theme& t, float radius = 0.f) {
  if (r.empty()) return;
  const Color base = enabled() ? backdrop(t) : t.panel;
  if (radius > 0.f) c.fillRoundRect(r, radius, base);
  else c.fillRect(r, base);
  if (!enabled() || t.gloss <= 0.f || r.w < 12.f || r.h < 20.f) return;
  const float inset = radius > 0.f ? radius + 1.f : 1.f;
  const Rect wash{r.x + inset, r.y + 1.f, r.w - 2.f * inset, std::min(54.f, r.h * 0.45f)};
  if (!wash.empty()) c.gradientV(wash, base.mix(t.header, 0.38f), base);
  c.hline(r.x + inset, r.right() - inset, r.bottom() - 1.f, base.mix(t.border, 0.35f));
}

inline void recess(Canvas& c, Rect r, const Theme& t, float radius = 0.f) {
  if (r.empty()) return;
  const Color base = enabled() ? t.field.mix(t.window, 0.22f) : t.field;
  if (radius > 0.f) c.fillRoundRect(r, radius, base);
  else c.fillRect(r, base);
  if (!enabled() || t.gloss <= 0.f) return;
  const Rect inset = r.deflated(Margin(radius > 0.f ? radius : 1.f, 1.f));
  if (!inset.empty()) c.gradientV(inset, base.mix(t.window, 0.42f), base.mix(t.panel, 0.22f));
}

inline void raised(Canvas& c, Rect r, const Theme& t, Color base, float radius = 4.f) {
  if (r.empty()) return;
  c.fillRoundRect(r, radius, base);
  if (!enabled()) return;
  const Rect inset = r.deflated(Margin(3.f, 2.f));
  if (t.gloss > 0.f && !inset.empty())
    c.gradientV(inset, base.mix(t.textDim, 0.075f), base.mix(t.window, 0.25f));
  c.strokeRoundRect(r, radius, t.borderSoft);
}

} // namespace prism::editor_surface
