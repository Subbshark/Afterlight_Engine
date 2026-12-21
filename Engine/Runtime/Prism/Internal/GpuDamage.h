// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "prism/GpuBatch.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>

namespace prism::detail {

// A pad or selection rectangle often changes only the last few quads. Keep
// the matching prefix and suffix resident in the VBO and issue at most one
// update. Compare blocks to avoid a call per vertex for long static panels.
struct VertexUpload {
  size_t first, count;
};

[[nodiscard]] inline VertexUpload changedVertices(std::span<const GpuVertex> old,
                                                   std::span<const GpuVertex> next) noexcept {
  constexpr size_t block = 32;
  const auto same = [&](size_t start, size_t count) {
    return std::memcmp(old.data() + start, next.data() + start, count * sizeof(GpuVertex)) == 0;
  };
  const size_t common = std::min(old.size(), next.size());
  size_t first = 0, end = next.size();
  while (first < common) {
    const size_t count = std::min(block, common - first);
    if (!same(first, count)) break;
    first += count;
  }
  while (end <= common && end > first) {
    const size_t count = std::min(block, end - first);
    if (!same(end - count, count)) break;
    end -= count;
  }
  // Refine just the two edge blocks. Moving a single quad should not
  // upload another 28 vertices from a neighbouring toolbar.
  while (first < common && first < end && same(first, 1)) ++first;
  while (end <= common && end > first && same(end - 1, 1)) --end;
  return {first, end - first};
}

// A retained UI texture can replay the current frame only where triangles changed.
// Work in physical pixels after snapping, glyph layout and tessellation. Replaying
// from the clear, in paint order, also restores pixels under translucent overlays.
struct DamageRect {
  int x0, y0, x1, y1;

  bool operator==(const DamageRect&) const noexcept = default;
  [[nodiscard]] bool empty() const noexcept { return x0 >= x1 || y0 >= y1; }
  [[nodiscard]] int64_t area() const noexcept { return int64_t(x1 - x0) * (y1 - y0); }
  [[nodiscard]] DamageRect clipped(const GpuBatch& b) const noexcept {
    return {std::max(x0, b.sx), std::max(y0, b.sy), std::min(x1, b.sx + b.sw), std::min(y1, b.sy + b.sh)};
  }
};

struct GpuDamage {
  // The two thumb pads and the navigation gizmo can be far apart. Keep the
  // number of passes over the batch list bounded.
  std::array<DamageRect, 4> rects{};
  size_t count = 0;
  bool full = false;

  [[nodiscard]] static GpuDamage fullFrame(const GpuFrame& f) noexcept {
    GpuDamage result;
    result.rects[0] = {0, 0, f.width, f.height};
    result.count = 1;
    result.full = true;
    return result;
  }

  [[nodiscard]] bool add(DamageRect r) noexcept {
    if (r.empty()) return true;
    for (size_t i = 0; i < count;) {
      const auto& a = rects[i];
      if (r.x1 < a.x0 || r.y1 < a.y0 || a.x1 < r.x0 || a.y1 < r.y0) {
        ++i;
        continue;
      }
      const DamageRect combined{std::min(r.x0, a.x0), std::min(r.y0, a.y0),
                                std::max(r.x1, a.x1), std::max(r.y1, a.y1)};
      // A divider and footer form an L. Keep them separate when the bounding
      // box would repaint a large untouched viewport. Each replay starts with
      // a scissored clear, so the intersection is never blended twice.
      if (count < rects.size() && combined.area() > 2 * (r.area() + a.area())) {
        ++i;
        continue;
      }
      r = combined;
      rects[i] = rects[--count];
      i = 0;
    }
    if (count == rects.size()) return false;
    rects[count++] = r;
    return true;
  }
};

// Both inputs come from buildGpuFrame. The caller invalidates history on a new
// backing texture or atlas, and marks image slots whose pixels were replaced.
[[nodiscard]] inline GpuDamage frameDamage(const GpuFrame& old, const GpuFrame& next,
                                           std::span<const uint8_t> uploadedImages = {}) noexcept {
  if (next.batches.empty() || next.batches.front().kind != GpuBatch::Kind::Clear ||
      old.width != next.width || old.height != next.height || old.batches.size() != next.batches.size()) {
    return GpuDamage::fullFrame(next);
  }
  GpuDamage damage;
  for (size_t k = 0; k < next.batches.size(); ++k) {
    const auto& a = old.batches[k];
    const auto& b = next.batches[k];
    if (a.kind != b.kind || a.clearColor != b.clearColor) return GpuDamage::fullFrame(next);
    if (b.kind == GpuBatch::Kind::Clear) continue;
    const bool imageChanged = b.image >= 0 && size_t(b.image) < uploadedImages.size() && uploadedImages[size_t(b.image)];
    const bool sameState = !imageChanged && a.replace == b.replace && a.image == b.image && a.texture == b.texture;
    const bool sameClip = a.sx == b.sx && a.sy == b.sy && a.sw == b.sw && a.sh == b.sh;
    // A single replace-mode solid quad is a pre-clipped, pixel-aligned
    // fillRaw cutout. Its overlap stays identical when a divider moves.
    if (sameState && b.replace && b.image < 0 && a.indexCount == 6 && b.indexCount == 6) {
      const auto& tl = old.vertices[old.indices[a.firstIndex]];
      const auto& br = old.vertices[old.indices[a.firstIndex + 2]];
      const auto& nextTL = next.vertices[next.indices[b.firstIndex]];
      const auto& nextBR = next.vertices[next.indices[b.firstIndex + 2]];
      if (tl.color == nextTL.color) {
        const auto strip = [&](float x, float y, float u, float v) {
          return damage.add({int(std::min(x,u)), int(std::min(y,v)), int(std::max(x,u)), int(std::max(y,v))});
        };
        if (tl.y == nextTL.y && br.y == nextBR.y) {
          if (!strip(tl.x, tl.y, nextTL.x, br.y) || !strip(br.x, tl.y, nextBR.x, br.y))
            return GpuDamage::fullFrame(next);
          continue;
        }
        if (tl.x == nextTL.x && br.x == nextBR.x) {
          if (!strip(tl.x, tl.y, br.x, nextTL.y) || !strip(tl.x, br.y, br.x, nextBR.y))
            return GpuDamage::fullFrame(next);
          continue;
        }
      }
    }
    // Compare within each batch. Adding or removing glyphs in one label shifts
    // all subsequent offsets, but need not invalidate other panels.
    for (size_t i = 0; i < std::max(a.indexCount, b.indexCount); i += 3) {
      bool changed = !sameState || i >= a.indexCount || i >= b.indexCount;
      for (size_t j = 0; !changed && j < 3; ++j) {
        const auto& before = old.vertices[old.indices[a.firstIndex + i + j]];
        const auto& after = next.vertices[next.indices[b.firstIndex + i + j]];
        changed = std::memcmp(&before, &after, sizeof(GpuVertex)) != 0;
      }
      if (!changed && sameClip) continue;
      // A single corner, colour or UV change can affect the entire triangle.
      // Include both footprints to restore the background when an overlay moves.
      for (const auto* frame : {&old, &next}) {
        const auto& batch = frame->batches[k];
        if (i >= batch.indexCount) continue;
        DamageRect r{next.width, next.height, 0, 0};
        for (size_t j = 0; j < 3; ++j) {
          const auto& v = frame->vertices[frame->indices[batch.firstIndex + i + j]];
          if (!std::isfinite(v.x) || !std::isfinite(v.y)) return GpuDamage::fullFrame(next);
          const int x = int(std::clamp(v.x, 0.f, float(next.width)));
          const int y = int(std::clamp(v.y, 0.f, float(next.height)));
          r = {std::min(r.x0, x - 1), std::min(r.y0, y - 1), std::max(r.x1, x + 2), std::max(r.y1, y + 2)};
        }
        if (!changed && r.clipped(a) == r.clipped(b)) break;
        if (!damage.add(r.clipped(batch))) return GpuDamage::fullFrame(next);
      }
    }
  }
  return damage;
}

} // namespace prism::detail
