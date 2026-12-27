// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

namespace AE::Editor {
inline constexpr float kEditorResizeBorder = 8.F;
inline constexpr float kEditorResizeCorner = 18.F;
inline constexpr int kEditorMinWindowWidth = 420;
inline constexpr int kEditorMinWindowHeight = 300;
enum EditorResizeEdge : int { ResizeLeft=1, ResizeRight=2, ResizeTop=4, ResizeBottom=8 };
struct EditorWindowBounds final { int x{}, y{}, width{}, height{}; };
[[nodiscard]] bool CanResizeEditorWindow(bool decorated, bool resizable, bool maximized,
                                         bool fullscreen, bool minimized, bool captured) noexcept;
[[nodiscard]] int EditorResizeHit(float x, float y, float width, float height) noexcept;
[[nodiscard]] EditorWindowBounds FitEditorWindow(EditorWindowBounds requested, EditorWindowBounds workArea) noexcept;
[[nodiscard]] EditorWindowBounds ResizeEditorWindow(EditorWindowBounds start, int edges,
                                                     int dx, int dy) noexcept;
}
