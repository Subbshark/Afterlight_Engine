// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "prism/Views.h"
#include "prism/EditorSurface.h"

namespace prism::inspector_surface {

inline bool appliesTo(const Widget& field) {
  if (editor_surface::enabled()) return true;
  const auto* grid = field.findAncestor<PropertyGrid>();
  return grid != nullptr && grid->sectionCards();
}

inline Color selectedEdge(const Theme& t) {
  return t.borderStrong.mix(t.textDim, 0.42f);
}

// One dark surface for the well; only its rim changes as focus moves.
inline void well(Canvas& c, Rect r, bool enabled, bool hovered, bool active) {
  if (r.empty()) return;
  const auto& t = theme();
  const bool dark = t.panel.luminance() < 0.5f;
  if (editor_surface::enabled() && t.gloss <= 0.f) {
    c.fillRoundRect(r, 2.f, enabled ? t.field : t.field.mix(t.panel, .4f));
    c.strokeRoundRect(r, 2.f, active ? t.highlight : hovered ? t.borderStrong : t.borderSoft);
    return;
  }
  const Color base = dark ? t.field.mix(t.window, 0.18f) : t.field.mix(t.panel, 0.40f);
  const Color surface = enabled ? base : base.mix(t.panel, 0.36f);
  const Color rim = !enabled ? t.borderSoft : active ? selectedEdge(t) :
                    hovered ? t.borderSoft.mix(t.borderStrong, 0.60f) : t.borderSoft;
  c.fillRoundRect(r, 4.f, surface);
  const Rect inset = r.deflated(Margin(2.f));
  if (!inset.empty()) {
    const Color upper = dark ? surface.mix(t.window, 0.55f) : surface.mix(t.control, 0.34f);
    const Color lower = dark ? surface.mix(t.panel, 0.28f) : surface;
    c.gradientV(inset, upper, lower);
    c.hline(r.x + 4.f, r.right() - 4.f, r.y + 1.f, t.border.mix(surface, 0.24f));
    c.hline(r.x + 4.f, r.right() - 4.f, r.bottom() - 2.f, surface.mix(rim, 0.48f));
  }
  c.strokeRoundRect(r, 4.f, rim);
}

} // namespace prism::inspector_surface
